---
type: Architecture
title: Oracle OCI Subsystem Architecture
description: Runtime topology, handle ownership hierarchy, connection caching, and lazy Instant Client loading for the DuckDB Oracle extension.
x-scope: architecture
x-domain: oracle
status: stable
tags: [oracle, oci, architecture, handles, connection-pooling]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T05:22:00Z
    commit: 293c117
sources:
  - id: oci-api
    resource: repo:src/oracle_oci_api.cpp::EnsureOCILoaded
    title: Lazy runtime dlopen/LoadLibraryA resolver for 23 OCI C ABI functions
  - id: conn-mgr
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionManager::Acquire
    title: Singleton connection pool, session health checks, and handle lifecycle
  - id: conn-ctx
    resource: repo:src/oracle_connection_manager.cpp::OracleContext::~OracleContext
    title: Hierarchical OCI handle teardown and co-owned OCIEnv lifetime
---

# Oracle OCI Subsystem Architecture

<!-- truth: start -->
- `OracleContext` (`src/oracle_connection_manager.cpp`) co-owns `std::shared_ptr<OCIEnv> env_owner` as its first member and frees `authp`, `svchp`, `srvhp`, and `errhp` before `env_owner.reset()` so child handles never outlive `OCIEnv`[^conn-ctx].
- `OracleConnectionManager` (`src/oracle_connection_manager.cpp`) pools connections keyed by normalized `connection_string` and `wallet_path` (`OraclePoolKey`), rolls back uncommitted transactions (`OCITransRollback`), checks zero-RTT `OCI_ATTR_SERVER_STATUS == OCI_SERVER_NORMAL` on return and checkout, runs `OCIPing` only after 30 seconds idle (`last_used`), and syncs `OCI_ATTR_CALL_TIMEOUT` (including `0`) and `OCI_ATTR_STMTCACHESIZE` against `ctx->applied_*` on checkout[^conn-mgr].
- `src/oracle_oci_api.cpp` resolves all 23 OCI C ABI functions lazily via `EnsureOCILoaded` (`dlopen`/`dlsym` or `LoadLibraryA`/`GetProcAddress`) when `OracleConnectionManager::GetOrCreateEnv()` is first invoked; `OCIEnv` uses `OCIEnvNlsCreate(..., OCI_THREADED | OCI_OBJECT, ..., 873, 873)` (`AL32UTF8`), sessions enable `OCI_STMT_CACHE`, and statements use `PrepareOCIStatement` (`OCIStmtPrepare2` + `OCIStmtRelease`); zero Oracle libraries are linked at build or `LOAD` time[^oci-api].
- Seam Classification:
  - `OracleConnectionResolver` / `OracleSettings`: In-process pure parsing and setting precedence (`test/unit_tests/`).
  - `OracleConnectionManager` / `OracleContext`: Remote-owned boundary requiring containerized Oracle 23ai (`make integration`) or offline error-path verification (`test/unit_tests/`).
<!-- truth: end -->

The Oracle Call Interface (OCI) subsystem provides low-level, high-throughput communication between DuckDB and Oracle Database instances using in-tree C ABI declarations (`src/include/oracle_oci_api.hpp`) and on-demand dynamic loading of Oracle Instant Client (`src/oracle_oci_api.cpp`)[^oci-api].

```
+-----------------------------------------------------------------------------------+
| DuckDB Engine (ClientContext / Pipeline / StorageExtension)                       |
+-----------------------------------------------------------------------------------+
       |                                       |
       v                                       v
+-------------------------------+      +--------------------------------------------+
| OracleCatalogState            |      | TableFunction / PhysicalOracleInsert       |
+-------------------------------+      +--------------------------------------------+
       |                                       |
       +-------------------+-------------------+
                           |
                           v
       +---------------------------------------------------------+
       | OracleConnectionManager (Singleton Connection Pool)     |
       | - Key: OraclePoolKey (connection_string + wallet_path)  |
       | - Pool: vector<shared_ptr<OracleContext>> idle          |
       +---------------------------------------------------------+
                           |
                           v
       +---------------------------------------------------------+
       | OracleContext (Handle Tree)                             |
       |                                                         |
       |  std::shared_ptr<OCIEnv>                                |
       |    (OCIEnvNlsCreate: AL32UTF8 / AL32UTF8, 873 / 873)    |
       |    +---> OCIError (Thread-local error diagnostic)       |
       |    +---> OCISvcCtx (Service Context + OCI_STMT_CACHE)   |
       |            +---> OCIServer (Physical connection)        |
       |            +---> OCISession (Authenticated user)        |
       |                                                         |
       |  Per-Execution Statement Handles:                       |
       |    +---> OCIStmt (PrepareOCIStatement / OCIStmtRelease) |
       +---------------------------------------------------------+
                           |
                           v  (OCI Array Fetch / Array Bind via TCP)
       +---------------------------------------------------------+
       | Oracle Database Instance (11g / 19c / 21c / 23ai)       |
       +---------------------------------------------------------+
```

## Handle Ownership & Lifetime Hierarchy

OCI enforces parent-child relationships between handles. Freeing a parent handle invalidates or corrupts child handles if not orchestrated in reverse allocation order[^conn-ctx]:

1. **Environment Handle (`std::shared_ptr<OCIEnv>`)**:
   - Root handle allocated via `OCIEnvNlsCreate(..., OCI_THREADED | OCI_OBJECT, ..., 873, 873)` (`OCI_CHARSET_AL32UTF8` for both `charset` and `ncharset`, omitting `OCI_NCHAR_LITERAL_REPLACE_ON` so client-side SQL pre-scanning does not corrupt 4-byte supplementary UTF-8 characters inside `N'...'`)[^conn-mgr].
   - Shared across threads; all subordinate handles inherit memory allocation, concurrency, and `AL32UTF8` character set settings from this environment.
   - Co-owned via `std::shared_ptr<OCIEnv> env_owner` as the first member of `OracleContext` and inside `OracleConnectionManager` so that active or checked-out connections and child statement handles never outlive `OCIEnv` during static destruction, and `OracleContext::~OracleContext` frees `authp`, `svchp`, `srvhp`, and `errhp` before `env_owner.reset()`[^conn-ctx].

2. **Error Handle (`OCIError`)**:
   - Child of `OCIEnv` with handle type `OCI_HTYPE_ERROR`.
   - Used to retrieve error text, error codes, and server diagnostic records via `OCIErrorGet`.

3. **Server Handle (`OCIServer`)**:
   - Represents the physical transport connection to the database listener.
   - Attached using `OCIServerAttach` with an Oracle Net connect descriptor, TNS alias, or Easy Connect string (`host:port/service_name`)[^conn-mgr].

4. **Session Handle (`OCISession`)**:
   - Authenticated via `OCISessionBegin` with `OCI_STMT_CACHE` using `OCI_CRED_RDBMS` (with `OCI_ATTR_USERNAME` and `OCI_ATTR_PASSWORD`, scrubbing the plaintext password buffer immediately afterward) or `OCI_CRED_EXT` for External Password Store (SEPS `/@connect_identifier`) wallets[^conn-mgr].
   - Configures `OCI_ATTR_STMTCACHESIZE` and `OCI_ATTR_CALL_TIMEOUT` (including `0`) on the connection, then initializes session state with `ALTER SESSION SET TIME_ZONE = '+00:00' NLS_DATE_FORMAT = 'YYYY-MM-DD HH24:MI:SS' NLS_TIMESTAMP_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FF' NLS_TIMESTAMP_TZ_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FFTZH:TZM' NLS_NUMERIC_CHARACTERS = '.,' NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` (no space before `TZH:TZM`), prepared with `OCI_STRLS_CACHE_DELETE` so the one-off statement does not remain in the statement cache[^conn-mgr].
   - For Oracle Autonomous Database (ADB) or mutual TLS (mTLS), `ScopedTnsAdmin` sets `TNS_ADMIN` only when `wallet_path` is non-empty and differs from the active `TNS_ADMIN`, and releases the guard immediately after `OCISessionBegin`[^conn-mgr].

5. **Service Context Handle (`OCISvcCtx`)**:
   - Operational composite handle containing references to both the active `OCIServer` and `OCISession`.
   - All statement execution, transactions, and commits are dispatched through the service context.

6. **Statement Handle (`OCIStmt`)**:
   - Prepared via `PrepareOCIStatement` (`OCIStmtPrepare2`) and released via `OCIStmtRelease` (wrapped in `OCIStmtPtr` / `OCIStmtReleaseDeleter`, never `OCIHandleFree`) before connection handles are destroyed. One-off `ALTER SESSION` initialization statements and `oracle_execute` DDL pass `OCI_STRLS_CACHE_DELETE` to evict them from the statement cache on release.

## Connection Pooling & Session Caching

`OracleConnectionManager` (`src/oracle_connection_manager.cpp`) maintains a connection cache[^conn-mgr]:

- **Cache Key**: `OraclePoolKey` hashes the normalized `connection_string` and `wallet_path` only (not runtime settings, preventing pool fragmentation when settings change).
- **Session Reuse & Health Checks**: When enabled (`oracle_connection_cache = true`), `OracleConnectionHandle::~OracleConnectionHandle` rolls back any uncommitted transaction (`OCITransRollback`), checks zero-RTT `OCI_ATTR_SERVER_STATUS == OCI_SERVER_NORMAL` via `IsOracleContextHealthy(*ctx, false)`, records `ctx->last_used`, and returns healthy handles to `pool->idle` (unlocking `pool->lock` before `pool->cv.notify_one()`). On checkout, `Acquire()` verifies zero-RTT `OCI_ATTR_SERVER_STATUS == OCI_SERVER_NORMAL`, syncs `OCI_ATTR_CALL_TIMEOUT` (including `0`) and `OCI_ATTR_STMTCACHESIZE` against `ctx->applied_call_timeout_ms` and `ctx->applied_stmt_cache_size`, and runs `OCIPing` (`IsOracleContextHealthy(*ctx, true)`) only after 30 seconds idle (`last_used` >= `IDLE_PING_THRESHOLD`)[^conn-mgr].
- **Concurrency Guard**: Access to the pool is protected by a per-pool mutex (`std::mutex`), an atomic invalidation flag (`std::atomic<bool> pool->stale`), and a condition variable (`std::condition_variable`) with deadline enforcement across `pool->stale` invalidations.
- **Connection Ceiling & Call Timeout**: Bounded by `oracle_connection_limit` (default `8`, validated up to `1024`), `oracle_call_timeout_ms` (default `30000` ms, up to `3600000` ms), and `oracle_stmt_cache_size` (default `20`, up to `1024`).

## Lazy Runtime Instant Client Integration

`duckdb-oracle` compiles with in-tree OCI C ABI declarations (`src/include/oracle_oci_api.hpp`) and zero build-time `DT_NEEDED` dependency on `libclntsh`, dynamically resolving all 23 OCI C ABI functions (`OCIFunctionTable`) via `EnsureOCILoaded` (`dlopen`/`dlsym` on Linux/macOS or `LoadLibraryA`/`GetProcAddress` on Windows) in `src/oracle_oci_api.cpp` when `OracleConnectionManager::GetOrCreateEnv()` is first invoked[^oci-api]:
- **Core Shared Object**: `libclntsh.so` / `libclntsh.so.23.1` / `libclntsh.so.21.1` / `libclntsh.so.19.1` / `libclntsh.so.18.1` (Linux), `libclntsh.dylib` / `libclntsh.dylib.23.1` / `libclntsh.dylib.21.1` / `libclntsh.dylib.19.1` (macOS), `oci.dll` (Windows), searched via `OCI_LIB_DIR`, `ORACLE_HOME`, and system loader paths.
- **Asynchronous I/O Requirement (`libaio`)**: On Linux, Instant Client requires `libaio.so.1`. On Ubuntu 24.04 (Noble), this package is named `libaio1t64`, symlinked by `Makefile`'s `ensure_libaio` macro.
