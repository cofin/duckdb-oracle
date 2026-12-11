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
    at: 2026-12-11T17:48:00Z
    commit: 4980576
sources:
  - id: oci-api
    resource: repo:src/oracle_oci_api.cpp::EnsureOCILoaded
    title: Lazy runtime dlopen/LoadLibraryA resolver for 29 OCI C ABI functions
  - id: conn-mgr
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionManager::Acquire
    title: Singleton connection pool, session health checks, and handle lifecycle
  - id: conn-ctx
    resource: repo:src/oracle_connection_manager.cpp::OracleContext::~OracleContext
    title: Hierarchical OCI handle teardown and co-owned OCIEnv lifetime
  - id: conn-handle
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionHandle::~OracleConnectionHandle
    title: Zero-RTT read-only connection release and conditional transaction rollback
  - id: oci-dt
    resource: repo:src/include/oracle_utils.hpp::OCIDateTimeArray
    title: RAII OCI datetime descriptor arrays and statement preparation helpers
  - id: debug-stats
    resource: repo:src/oracle_debug_stats.cpp::OracleDebugRecordFetch
    title: Lock-free atomic debug counters with mutex limited to last_query
---

# Oracle OCI Subsystem Architecture

<!-- truth: start -->
- `OracleContext` (`src/oracle_connection_manager.cpp`) holds `std::shared_ptr<OCIEnv> env_owner` as its first member. Its destructor frees `authp`, `svchp`, `srvhp`, and `errhp` before `env_owner.reset()` so child handles never outlive `OCIEnv`[^conn-ctx].
- `src/oracle_oci_api.cpp` resolves all 29 OCI C ABI functions lazily via `EnsureOCILoaded` using `OCI_LIB_DIR`, `ORACLE_HOME/lib` + `ORACLE_HOME`, and system loader paths. It includes `OCIEnvNlsCreate`, `OCIStmtPrepare2`, `OCIStmtRelease`, `OCIArrayDescriptorAlloc`, `OCIArrayDescriptorFree`, `OCIDateTimeGetDate`, `OCIDateTimeGetTime`, `OCIDateTimeGetTimeZoneOffset`, and `OCIDateTimeConstruct`, with zero build-time or `LOAD`-time Oracle library links[^oci-api].
- `OracleConnectionHandle::~OracleConnectionHandle()` enables zero-RTT read-only connection release. It checks `transaction_dirty` (`MarkTransactionDirty()` / `ClearTransactionDirty()`) and local `OCIAttrGet(..., OCI_ATTR_TRANSACTION_IN_PROGRESS, ...)` (`484`, 4-byte `ub4`, never 1-byte `bool`), falling back to `OCITransRollback` when dirty, active, or on error[^conn-handle].
- `OracleConnectionManager` pools connections by normalized `connection_string` and `wallet_path` (`OraclePoolKey`). It checks local `OCI_ATTR_SERVER_STATUS == OCI_SERVER_NORMAL`, runs `OCIPing` only after 30 seconds idle, and syncs `OCI_ATTR_CALL_TIMEOUT` and `OCI_ATTR_STMTCACHESIZE` on checkout[^conn-mgr].
- `OCIDateTimeArray` manages RAII descriptor arrays (`OCI_DTYPE_TIMESTAMP = 68`, `OCI_DTYPE_TIMESTAMP_TZ = 69`, `OCI_DTYPE_TIMESTAMP_LTZ = 70`), and `OCIArrayDescriptorFree` guards against `IsOCILoaded() == false` during teardown[^oci-api][^oci-dt].
- Async prefetch and write threads each own a dedicated `OCIHandlePtr<OCIError>`. Teardown always joins worker threads first, then releases `stmt`, frees descriptor arrays and worker error handles, and releases `conn_handle` last[^oci-dt].
- `oracle_debug_stats` (`src/oracle_debug_stats.cpp`) stores numeric counters in lock-free `std::atomic<idx_t>` fields and limits mutex locking to `last_query`[^debug-stats].
- Seam Classification:
  - `OracleConnectionResolver` / `OracleSettings`: In-process pure parsing and setting precedence (`test/unit_tests/`).
  - `OracleConnectionManager` / `OracleContext`: Remote-owned boundary requiring containerized Oracle 23ai (`make integration`) or offline error-path verification (`test/unit_tests/`).
<!-- truth: end -->

The Oracle Call Interface (OCI) subsystem connects DuckDB to Oracle Database instances. It uses in-tree C ABI declarations (`src/include/oracle_oci_api.hpp`) and lazy runtime loading of Oracle Instant Client (`src/oracle_oci_api.cpp`)[^oci-api].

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
       |    +---> OCIError (Session diagnostic + worker handles) |
       |    +---> OCISvcCtx (Service Context + OCI_STMT_CACHE)   |
       |            +---> OCIServer (Physical connection)        |
       |            +---> OCISession (Authenticated user)        |
       |                                                         |
       |  Per-Execution Resources (joined before teardown):      |
       |    +---> OCIStmt (PrepareOCIStatement / OCIStmtRelease) |
       |    +---> OCIDateTimeArray (OCI_DTYPE_TIMESTAMP[_TZ|LTZ])|
       |    +---> OCIHandlePtr<OCIError> (Async worker error)    |
       +---------------------------------------------------------+
                           |
                           v  (OCI Array Fetch / Array Bind via TCP)
       +---------------------------------------------------------+
       | Oracle Database Instance (11g / 19c / 21c / 23ai)       |
       +---------------------------------------------------------+
```

## Handle Ownership & Lifetime Hierarchy

OCI enforces parent-child relationships between handles. Freeing a parent handle invalidates child handles if teardown does not run in reverse allocation order[^conn-ctx]:

1. **Environment Handle (`std::shared_ptr<OCIEnv>`)**:
   - Allocated via `OCIEnvNlsCreate(..., OCI_THREADED | OCI_OBJECT, ..., 873, 873)` (`OCI_CHARSET_AL32UTF8` for `charset` and `ncharset`). Omitting `OCI_NCHAR_LITERAL_REPLACE_ON` prevents client SQL pre-scanning from corrupting 4-byte UTF-8 characters inside `N'...'`[^conn-mgr].
   - Shared across threads so all subordinate handles inherit memory allocation, thread safety, and `AL32UTF8` character set settings.
   - Co-owned via `std::shared_ptr<OCIEnv> env_owner` as the first member of `OracleContext` and inside `OracleConnectionManager`. `OracleContext::~OracleContext` frees `authp`, `svchp`, `srvhp`, and `errhp` before `env_owner.reset()`[^conn-ctx].

2. **Error Handle (`OCIError`)**:
   - Child of `OCIEnv` with handle type `OCI_HTYPE_ERROR` used to retrieve error codes and diagnostics via `OCIErrorGet`.
   - Async scan prefetch (`OracleScanStreamState::worker_err`) and async write execution (`OracleWriteGlobalState::worker_errhp`) each allocate a dedicated `OCIHandlePtr<OCIError>` so background threads never race with `ctx->errhp`[^oci-dt].

3. **Server Handle (`OCIServer`)**:
   - Represents the physical transport connection to the database listener.
   - Attached using `OCIServerAttach` with an Oracle Net connect descriptor, TNS alias, or Easy Connect string (`host:port/service_name`)[^conn-mgr].

4. **Session Handle (`OCISession`)**:
   - Authenticated via `OCISessionBegin` with `OCI_STMT_CACHE` using `OCI_CRED_RDBMS` (scrubbing the plaintext password buffer afterward) or `OCI_CRED_EXT` for External Password Store (SEPS `/@connect_identifier`) wallets[^conn-mgr].
   - Configures `OCI_ATTR_STMTCACHESIZE` and `OCI_ATTR_CALL_TIMEOUT` (including `0`) on the connection, then executes an `ALTER SESSION SET` setup statement using `OCI_STRLS_CACHE_DELETE`[^conn-mgr].
   - Session setup fixes `TIME_ZONE = '+00:00'`, `NLS_DATE_FORMAT = 'YYYY-MM-DD HH24:MI:SS'`, `NLS_TIMESTAMP_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FF'`, `NLS_TIMESTAMP_TZ_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FFTZH:TZM'` (no space before offset), `NLS_NUMERIC_CHARACTERS = '.,'`, `NLS_SORT = 'BINARY'`, and `NLS_COMP = 'BINARY'`[^conn-mgr].
   - For Oracle Autonomous Database (ADB) or mTLS, `ScopedTnsAdmin` sets `TNS_ADMIN` only when `wallet_path` is non-empty and differs from active `TNS_ADMIN`, releasing immediately after `OCISessionBegin`[^conn-mgr].

5. **Service Context Handle (`OCISvcCtx`)**:
   - Composite handle referencing the active `OCIServer` and `OCISession`.
   - All statement execution, transactions, and commits run through the service context.

6. **Statement Handle (`OCIStmt`)**:
   - Prepared via `PrepareOCIStatement` (`OCIStmtPrepare2`) and released via `OCIStmtRelease` (`OCIStmtPtr` / `OCIStmtReleaseDeleter`, never `OCIHandleFree`) before connection handles are destroyed[^oci-dt].
   - One-off `ALTER SESSION` setup statements and `oracle_execute` DDL pass `OCI_STRLS_CACHE_DELETE` to evict them from the statement cache on release.

7. **RAII Descriptor Arrays & Async Thread Teardown**:
   - `OCIDateTimeArray` (`src/include/oracle_utils.hpp`) wraps `OCIArrayDescriptorAlloc` and `OCIArrayDescriptorFree` for `OCI_DTYPE_TIMESTAMP` (`68`), `OCI_DTYPE_TIMESTAMP_TZ` (`69`), and `OCI_DTYPE_TIMESTAMP_LTZ` (`70`)[^oci-dt].
   - `OCIArrayDescriptorFree` in `src/oracle_oci_api.cpp` checks `IsOCILoaded()` and returns `OCI_SUCCESS` when Instant Client is not loaded, matching the destructor guards in `OCIHandleFree` and `OCIDescriptorFree`[^oci-api].
   - Async scan and write states enforce thread-join-first teardown: `~OracleScanStreamState()` and `~OracleWriteGlobalState()` join `prefetch_thread` / `worker_thread` first, then release `stmt`/`stmthp`, free `OCIDateTimeArray` descriptors and worker `OCIHandlePtr<OCIError>`, and release `conn_handle`/`connection` last[^oci-dt].

## Connection Pooling & Session Caching

`OracleConnectionManager` (`src/oracle_connection_manager.cpp`) maintains a connection cache[^conn-mgr]:

- **Cache Key**: `OraclePoolKey` hashes normalized `connection_string` and `wallet_path` only. Runtime settings are excluded so changing settings does not fragment the pool.
- **Zero-RTT Read-Only Release**: When returning a handle to `pool->idle`, `OracleConnectionHandle::~OracleConnectionHandle()` checks `transaction_dirty` (toggled by `MarkTransactionDirty()` / `ClearTransactionDirty()` in write and `oracle_execute` paths)[^conn-handle].
- **Local Transaction Probe**: When `transaction_dirty` is false, `HasSessionTransactionInProgress()` runs a local zero-RTT `OCIAttrGet(ctx->authp, OCI_HTYPE_SESSION, &tx_in_progress, &val_len, OCI_ATTR_TRANSACTION_IN_PROGRESS, ctx->errhp)` using attribute `484` and a 4-byte `ub4` buffer (never a 1-byte `bool`)[^conn-handle].
- **Rollback Fallback**: If `transaction_dirty` is true, `tx_in_progress != 0`, or `OCIAttrGet` fails, the destructor calls `OCITransRollback`. Clean read-only queries skip the rollback round-trip completely[^conn-handle].
- **Session Health Checks**: On return, `~OracleConnectionHandle()` checks local `OCI_ATTR_SERVER_STATUS == OCI_SERVER_NORMAL`, stamps `ctx->last_used`, and returns healthy contexts to `pool->idle` (unlocking `pool->lock` before `pool->cv.notify_one()`)[^conn-handle].
- **Checkout Validation**: `Acquire()` checks `OCI_ATTR_SERVER_STATUS == OCI_SERVER_NORMAL`, syncs `OCI_ATTR_CALL_TIMEOUT` (including `0`) and `OCI_ATTR_STMTCACHESIZE` against `ctx->applied_*`, and runs `OCIPing` only after 30 seconds idle (`IDLE_PING_THRESHOLD`)[^conn-mgr].
- **Concurrency Guard**: Pool access uses a per-pool `std::mutex`, an atomic `pool->stale` flag, and a `std::condition_variable` with deadline enforcement across pool invalidations.
- **Limits & Timeouts**: Controlled by `oracle_connection_limit` (default `8`, max `1024`), `oracle_call_timeout_ms` (default `30000` ms, max `3600000` ms), and `oracle_stmt_cache_size` (default `20`, max `1024`).

## Lock-Free Debug Telemetry

`oracle_debug_stats` (`src/oracle_debug_stats.cpp`) tracks fetch calls, write executions, buffer byte counts, and effective settings using lock-free `std::atomic<idx_t>` counters (`fetch_add`, `store`, and compare-exchange max updates)[^debug-stats]. Mutex locking (`QueryLock()`) is limited to `last_query` string updates and reads so concurrent parallel scans and writes avoid counter contention[^debug-stats].

## Lazy Runtime Instant Client Integration

`duckdb-oracle` compiles with in-tree OCI C ABI declarations (`src/include/oracle_oci_api.hpp`) and zero build-time `DT_NEEDED` dependency on `libclntsh`[^oci-api]. `EnsureOCILoaded` (`src/oracle_oci_api.cpp`) resolves all 29 OCI C ABI functions via `ResolveOCISymbol` (`dlopen`/`dlsym` on Linux/macOS or `LoadLibraryA`/`GetProcAddress` on Windows) on first use[^oci-api]:

- **Resolved 29-Symbol Surface**: Includes `OCIEnvNlsCreate`, `OCIHandleAlloc`, `OCIHandleFree`, `OCIDescriptorFree`, `OCIArrayDescriptorAlloc`, `OCIArrayDescriptorFree`, `OCIAttrSet`, `OCIAttrGet`, `OCIServerAttach`, `OCIServerDetach`, `OCISessionBegin`, `OCISessionEnd`, `OCIPing`, `OCIStmtPrepare2`, `OCIStmtRelease`, `OCIStmtExecute`, `OCIStmtFetch2`, `OCIParamGet`, `OCIDefineByPos`, `OCIDefineArrayOfStruct`, `OCIBindByPos`, `OCIBindArrayOfStruct`, `OCITransCommit`, `OCITransRollback`, `OCIErrorGet`, `OCIDateTimeGetDate`, `OCIDateTimeGetTime`, `OCIDateTimeGetTimeZoneOffset`, and `OCIDateTimeConstruct`[^oci-api].
- **3-Step Library Search Order**: `EnsureOCILoaded` searches (1) `OCI_LIB_DIR`, (2) `ORACLE_HOME/lib` followed by `ORACLE_HOME`, and (3) system loader paths (`LD_LIBRARY_PATH` / `DYLD_LIBRARY_PATH` / `PATH`) for `libclntsh.so` (`.23.1`, `.21.1`, `.19.1`, `.18.1`), `libclntsh.dylib` (`.23.1`, `.21.1`, `.19.1`), or `oci.dll`[^oci-api].
- **Asynchronous I/O Requirement (`libaio`)**: On Linux, Instant Client requires `libaio.so.1`. On Ubuntu 24.04 (Noble), this package is named `libaio1t64`, symlinked by `Makefile`'s `ensure_libaio` macro.
