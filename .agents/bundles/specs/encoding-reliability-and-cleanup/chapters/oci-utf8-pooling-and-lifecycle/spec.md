---
type: Spec
flow_id: encoding-reliability-and-cleanup
parent_flow: encoding-reliability-and-cleanup
chapter_id: oci-utf8-pooling-and-lifecycle
title: "OCI UTF-8 Environment, Statement Caching, Pooling & Lifecycle"
description: "Switch OCI environment creation to AL32UTF8 with NCHAR literal replacement, enable OCI statement caching and RAII helpers, fix pool concurrency and checkout attribute sync, and eliminate hot-path getenv races."
status: stable
state: completed
planning_status: complete
depends_on_chapters: []
replan_trigger: null
current_task: null
planning_quality: standard
planning_degraded_reason: null
plan_revision: 1
plan_commit: db141fb
state_revision: 1
last_reviewed_commit: 304f0bd
created_at: 2026-12-11T01:16:07Z
tags: [oracle, oci, encoding, utf8, pooling, lifecycle, concurrency]
sources:
  - id: root-spec
    resource: repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md
    title: "Root specification for encoding, reliability, performance, and cleanup"
  - id: research-audit
    resource: repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md
    title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
  - id: oci-api-hdr
    resource: repo:src/include/oracle_oci_api.hpp
    title: "In-tree OCI C ABI declarations and constants"
  - id: oci-api-cpp
    resource: repo:src/oracle_oci_api.cpp::EnsureOCILoaded
    title: "Lazy runtime OCI symbol resolver"
  - id: conn-mgr-hdr
    resource: repo:src/include/oracle_connection_manager.hpp::OracleConnectionPool
    title: "Connection pool state, key, and context definitions"
  - id: conn-mgr
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv
    title: "OCI environment creation, session NLS setup, and pool lifecycle"
  - id: oracle-utils
    resource: repo:src/include/oracle_utils.hpp::HasDuplicateColumnNames
    title: "OCI RAII handle helpers and shared utilities"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleBindInternal
    title: "Scan bind, vector format attribute guard, and debug logging"
  - id: pushdown
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: "Filter pushdown debug logging call sites"
  - id: oracle-funcs
    resource: repo:src/oracle_functions.cpp::OracleExecuteFunction
    title: "Direct DDL/DML execution debug logging call sites"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteInitGlobal
    title: "Write path debug logging call site"
  - id: pool-test
    resource: repo:test/integration_tests/test_connection_pool_lifecycle.test
    title: "Live Oracle connection pool lifecycle integration suite"
---

# OCI UTF-8 Environment, Statement Caching, Pooling & Lifecycle

<!-- truth: start -->
- Fixes the Issue #50 client encoding root cause by replacing `OCIEnvCreate` with lazily loaded `OCIEnvNlsCreate(..., OCI_THREADED | OCI_OBJECT | OCI_NCHAR_LITERAL_REPLACE_ON, ..., OCI_CHARSET_AL32UTF8, OCI_CHARSET_AL32UTF8)` (`873`, `873`) so unset or single-byte `NLS_LANG` locales never corrupt UTF-8 text[^root-spec][^conn-mgr].
- Enables OCI session statement caching (`OCISessionBegin(..., OCI_STMT_CACHE)`), sets `OCI_ATTR_STMTCACHESIZE` before preparing statements, appends `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` to `ALTER SESSION SET`, and introduces RAII `OCIStmtReleaseDeleter`, `OCIStmtPtr`, and `PrepareOCIStatement` (`OCIStmtPrepare2` + `OCIStmtRelease`, never `OCIHandleFree`) while keeping legacy `OCIStmtPrepare` helpers compiling until Chapter 2 migrates callers[^oci-api-hdr][^oracle-utils][^conn-mgr].
- Eliminates concurrency races by converting `OracleConnectionPool::stale` to `std::atomic<bool>` (acquire/release), adding one-time cached `OracleDebugEnabled() noexcept` primed before `ScopedTnsAdmin`, replacing all 18 `getenv("ORACLE_DEBUG")` call sites, and upgrading `HasDuplicateColumnNames()` to $O(N)$ `unordered_set<string>`[^conn-mgr-hdr][^oracle-utils][^oracle-scan][^pushdown].
- Fixes pool checkout staleness and timeout handling via `last_used`, `applied_call_timeout_ms`, and `applied_stmt_cache_size` on `OracleContext`[^conn-mgr-hdr][^conn-mgr]. Applies post-attach `OCI_ATTR_CALL_TIMEOUT` (including `0`) on `srvhp` and `svchp`, runs `OCIPing` only after 30s idle, keeps zero-RTT `OCI_ATTR_SERVER_STATUS`, and syncs changed settings on checkout[^pool-test].
- Preserves zero compile-time or load-time OCI SDK dependency (`dlopen`/`LoadLibraryA` lazy loading), `OCIStmtRelease` destructor safety when `!IsOCILoaded()`, `env_owner` first-member RAII teardown order, and all `FP-OCI-01`..`FP-OCI-05` invariants[^oci-api-cpp][^conn-mgr-hdr].
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 Chapter Scope & User Impact

This chapter establishes the UTF-8 OCI environment, session statement cache, thread-safe helper utilities, and pool checkout lifecycle required by both Issue #50 and downstream Chapter 2 scan, write, pushdown, and catalog improvements[^root-spec][^research-audit].

Users connecting with `NLS_LANG` unset or set to a single-byte locale (for example `POLISH_POLAND.EE8MSWIN1250`) receive corrupted non-ASCII text because `GetOrCreateEnv()` calls `OCIEnvCreate` and `CreateConnection()` omits binary `NLS_SORT`/`NLS_COMP`[^conn-mgr]. Pooled connections also ignore changed `oracle_call_timeout_ms` and `oracle_stmt_cache_size`, keep `10000ms` stuck on `srvhp` when `oracle_call_timeout_ms = 0`, leave `OCI_ATTR_STMTCACHESIZE` inert without `OCI_STMT_CACHE`, and pay an `OCIPing()` RTT on every checkout[^conn-mgr]. In addition, `~OracleConnectionHandle()` reads non-atomic `pool->stale` outside `pool->lock`, and 18 hot-path `getenv("ORACLE_DEBUG")` calls race with `ScopedTnsAdmin` calling `setenv("TNS_ADMIN")`[^conn-mgr-hdr][^oracle-scan][^pushdown].

### 1.2 Upstream Baseline & Affected Seams

- Base branch and commit: `main` (`db141fb`, DuckDB `v2.0.1`, C++17).
- Offline verification (zero Oracle SDK required): `make release && make lint && make test-unit`.
- Live Oracle 23ai verification: `make integration` (specifically exercising `test/integration_tests/test_connection_pool_lifecycle.test` alongside existing suites).

| Task | Owned Files & Tests | Primary Seam |
| --- | --- | --- |
| `t01` | `src/include/oracle_oci_api.hpp`, `src/oracle_oci_api.cpp`, `src/oracle_connection_manager.cpp` | Lazy OCI symbol table (`EnsureOCILoaded`), OCI C ABI constants, `GetOrCreateEnv()` UTF-8 init[^oci-api-hdr][^oci-api-cpp][^conn-mgr] |
| `t02` | `src/include/oracle_utils.hpp` | `OCIStmtReleaseDeleter`, `OCIStmtPtr`, `PrepareOCIStatement`, `OracleDebugEnabled()`, `HasDuplicateColumnNames()`[^oracle-utils] |
| `t03` | `src/include/oracle_connection_manager.hpp`, `src/oracle_connection_manager.cpp`, `test/integration_tests/test_connection_pool_lifecycle.test` | `OracleContext`, `OracleConnectionPool`, `OracleConnectionHandle`, `OracleConnectionManager::{Acquire,CreateConnection,Clear}`[^conn-mgr-hdr][^conn-mgr][^pool-test] |
| `t04` | `src/include/oracle_oci_api.hpp`, `src/oracle_scan.cpp` | Duplicate `OCI_ATTR_VECTOR_DATA_FORMAT` macro removal + scan `ORACLE_DEBUG` call sites[^oci-api-hdr][^oracle-scan] |
| `t05` | `src/oracle_pushdown.cpp`, `src/oracle_functions.cpp`, `src/storage/oracle_write.cpp` | Remaining 13 `ORACLE_DEBUG` call sites across pushdown, functions, and writes[^pushdown][^oracle-funcs][^oracle-write] |

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Chapter Requirements (R1–R5)

- **R1 (OCI C ABI & Lazy Loader)**:
  - Add verified OCI constants in `src/include/oracle_oci_api.hpp`:
    - Modes and flags: `constexpr ub4 OCI_STMT_CACHE = 0x00000040;`, `constexpr ub4 OCI_STRLS_CACHE_DELETE = 0x0010;`, `constexpr ub4 OCI_NCHAR_LITERAL_REPLACE_ON = 0x00400000;`.
    - Character sets and forms: `constexpr ub2 OCI_CHARSET_AL32UTF8 = 873;`, `constexpr ub1 SQLCS_IMPLICIT = 1;`, `constexpr ub1 SQLCS_NCHAR = 2;`.
    - Attributes: `constexpr ub4 OCI_ATTR_CHARSET_ID = 31;`, `constexpr ub4 OCI_ATTR_CHARSET_FORM = 32;` (retaining `OCI_ATTR_CHAR_SIZE = 286` and removing the misnumbered `OCI_ATTR_CONN_TIMEOUT = 177`).
  - Declare and lazily resolve `OCIEnvNlsCreate`, `OCIStmtPrepare2`, and `OCIStmtRelease` in `src/include/oracle_oci_api.hpp` and `src/oracle_oci_api.cpp`[^oci-api-hdr][^oci-api-cpp].
  - Retire `OCIEnvCreate` in the same task that migrates `OracleConnectionManager::GetOrCreateEnv()` to `OCIEnvNlsCreate` (`t01`), leaving zero unused OCI symbols. Keep `OCIStmtPrepare` compiling until Chapter 2 migrates all callers.
  - Keep `OCIStmtRelease` destructor-safe by returning `OCI_SUCCESS` immediately when `!IsOCILoaded()`.
  - Delete `#ifndef OCI_ATTR_VECTOR_DATA_FORMAT` / `#define OCI_ATTR_VECTOR_DATA_FORMAT 696` / `#endif` from `src/include/oracle_oci_api.hpp` and delete `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` / `#endif` from `src/oracle_scan.cpp` in the same task (`t04`) so `SQLT_VEC` format detection unconditionally uses `constexpr ub4 OCI_ATTR_VECTOR_DATA_FORMAT = 696;`[^oci-api-hdr][^oracle-scan].
- **R2 (UTF-8 Environment & Binary Session Collation)**:
  - Call `OCIEnvNlsCreate(&raw_env, OCI_THREADED | OCI_OBJECT | OCI_NCHAR_LITERAL_REPLACE_ON, nullptr, nullptr, nullptr, nullptr, 0, nullptr, OCI_CHARSET_AL32UTF8, OCI_CHARSET_AL32UTF8)` in `GetOrCreateEnv()` (`t01`)[^conn-mgr]. Both charset parameters must be `873` (`AL32UTF8`), never `0`, `871`, or `2000`.
  - Append `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` to the `ALTER SESSION SET` statement in `CreateConnection()` (`t03`) so Oracle comparison order matches DuckDB binary UTF-8 ordering regardless of `NLS_LANG` language/territory[^conn-mgr].
- **R3 (Statement Caching & RAII Helpers)**:
  - Add `OCIStmtReleaseDeleter`, `OCIStmtPtr`, and `PrepareOCIStatement` in `src/include/oracle_utils.hpp` backed by `OCIStmtPrepare2` and `OCIStmtRelease` (`t02`), keeping legacy `AllocateOCIStatement` and `AllocateSharedOCIStatement` compiling until Chapter 2 retires them[^oracle-utils].
  - Pass `OCI_STMT_CACHE` to `OCISessionBegin` in `CreateConnection()`, configure `OCI_ATTR_STMTCACHESIZE` on `ctx->svchp` before preparing the first statement, and prepare `ALTER SESSION SET` via `PrepareOCIStatement(..., OCI_STRLS_CACHE_DELETE)` so one-off session setup never pollutes the statement cache (`t03`)[^conn-mgr].
- **R4 (Concurrency & Hot-Path Helper Safety)**:
  - Change `OracleConnectionPool::stale` from `bool` to `std::atomic<bool> stale {false};` using `std::memory_order_release` in `Clear()` and `std::memory_order_acquire` across `~OracleConnectionHandle()` and `Acquire()` (`t03`)[^conn-mgr-hdr][^conn-mgr].
  - Add `inline bool OracleDebugEnabled() noexcept` backed by a function-local `static const bool` (`val != nullptr && val[0] != '\0'`) in `src/include/oracle_utils.hpp` (`t02`) and prime it inside `OracleConnectionManager::OracleConnectionManager()` (`t03`) before `ScopedTnsAdmin` can mutate `TNS_ADMIN`[^oracle-utils]. Replace all 18 `getenv("ORACLE_DEBUG")` call sites across `src/oracle_scan.cpp` (5 in `t04`), `src/oracle_pushdown.cpp` (9 in `t05`), `src/oracle_functions.cpp` (3 in `t05`), and `src/storage/oracle_write.cpp` (1 in `t05`)[^oracle-scan][^pushdown][^oracle-funcs][^oracle-write].
  - Replace the $O(N^2)$ nested loop in `HasDuplicateColumnNames()` with an $O(N)$ `unordered_set<string>` lookup (`t02`)[^oracle-utils].
- **R5 (Pool Checkout Settings Sync, Zero Timeout & Idle `OCIPing`)**:
  - Track `std::chrono::steady_clock::time_point last_used`, `ub4 applied_call_timeout_ms`, and `ub4 applied_stmt_cache_size` on `OracleContext` (`t03`), keeping `std::shared_ptr<OCIEnv> env_owner` as the first struct member[^conn-mgr-hdr].
  - Keep bounded `10000ms` pre-attach connect timeouts on `srvhp`, then after `OCI_ATTR_SESSION` unconditionally apply `OCI_ATTR_CALL_TIMEOUT` (including `0` to disable timeout) to both `srvhp` and `svchp` and record `applied_call_timeout_ms` (`t03`)[^conn-mgr].
  - Stamp `ctx->last_used = std::chrono::steady_clock::now()` in `CreateConnection()` and on return in `~OracleConnectionHandle()`.
  - On pool checkout in `Acquire()`, run zero-RTT `OCI_ATTR_SERVER_STATUS == OCI_SERVER_NORMAL` on every idle context, invoke `OCIPing` only when `now - ctx->last_used >= std::chrono::seconds(30)`, and update `OCI_ATTR_CALL_TIMEOUT` / `OCI_ATTR_STMTCACHESIZE` whenever requested `OracleSettings` differ from `ctx->applied_*`, discarding the context outside `pool->lock` on any fatal non-`ORA-24315` `IOException` (`t03`)[^conn-mgr].

### 2.2 Concrete Type & Function Contracts

- **OCI C ABI (`src/include/oracle_oci_api.hpp`, `src/oracle_oci_api.cpp`)**:
  ```cpp
  sword OCIEnvNlsCreate(OCIEnv **envhpp, ub4 mode, dvoid *ctxp, dvoid *(*malocfp)(dvoid *ctxp, size_t size),
                        dvoid *(*ralocfp)(dvoid *ctxp, dvoid *memptr, size_t newsize),
                        void (*mfreefp)(dvoid *ctxp, dvoid *memptr), size_t xtramemsz, dvoid **usrmempp, ub2 charset,
                        ub2 ncharset);
  sword OCIStmtPrepare2(OCISvcCtx *svchp, OCIStmt **stmthp, OCIError *errhp, const OraText *stmttext, ub4 stmt_len,
                        const OraText *key, ub4 keylen, ub4 language, ub4 mode);
  sword OCIStmtRelease(OCIStmt *stmthp, OCIError *errhp, const OraText *key, ub4 keylen, ub4 mode);
  ```
- **RAII Statement & Utility Helpers (`src/include/oracle_utils.hpp`)**:
  ```cpp
  struct OCIStmtReleaseDeleter {
      OCIError *errhp = nullptr;
      ub4 release_mode = OCI_DEFAULT;

      void operator()(OCIStmt *stmt) const noexcept {
          if (stmt && errhp) {
              (void)OCIStmtRelease(stmt, errhp, nullptr, 0, release_mode);
          }
      }
  };

  using OCIStmtPtr = std::unique_ptr<OCIStmt, OCIStmtReleaseDeleter>;

  inline OCIStmtPtr PrepareOCIStatement(OCISvcCtx *svchp, OCIError *errhp, const std::string &sql,
                                        const std::string &msg, ub4 release_mode = OCI_DEFAULT);
  inline bool OracleDebugEnabled() noexcept;
  inline bool HasDuplicateColumnNames(const vector<string> &names);
  ```
- **Pool & Context Tracking (`src/include/oracle_connection_manager.hpp`)**:
  - `OracleContext`: keeps `std::shared_ptr<OCIEnv> env_owner;` first; appends `std::chrono::steady_clock::time_point last_used = std::chrono::steady_clock::now();`, `ub4 applied_call_timeout_ms = 0;`, `ub4 applied_stmt_cache_size = 0;`.
  - `OracleConnectionPool`: replaces `bool stale = false;` with `std::atomic<bool> stale {false};`.
- **C++17 Organization**: Follow `.agents/skills/cpp-code/SKILL.md` (`public:` before `private:`, methods before data members while preserving RAII destruction order, file-private helpers inside `namespace { ... }` in `.cpp`, own header included first, `clang-format` and `clang-tidy` zero warnings).

### 2.3 Non-Goals

- Migrating `src/oracle_connection.cpp`, `src/oracle_scan.cpp`, `src/oracle_functions.cpp`, or `src/storage/oracle_write.cpp` from `AllocateOCIStatement` / `OCIStmtPrepare` to `PrepareOCIStatement`, and retiring `OCIStmtPrepare` (owned by Chapter 2).
- Modifying `OCIDefineByPos`, `OCIBindByPos`, `OracleTypeRegistry`, `RawSlice`, or `ConstantToSQL` for `SQLT_CHR` / `SQLCS_NCHAR` / `N'...'` (owned by Chapter 2).
- Adding Polish diacritic, emoji, NCHAR, or `NLS_LANG` environment matrix integration tests to `test/integration_tests/oracle/*.test` or `scripts/test_integration.sh` (owned by Chapter 3).
- Modifying `CMakeLists.txt` linkage (remains strictly `${CMAKE_DL_LIBS}`) or `.clang-format` / `.clang-tidy` / `.editorconfig` symlinks.

### 2.4 Failure Modes & Edge-Case Invariants

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| `ORA-24820` on `OCIEnvNlsCreate` | Passing `0` for `charset` or `ncharset` | Pass `OCI_CHARSET_AL32UTF8` (`873`) for both `charset` and `ncharset` in `GetOrCreateEnv()` |
| Crash or statement-cache corruption on statement destruction | Calling `OCIHandleFree` on an `OCIStmtPrepare2` handle, or throwing inside a deleter when OCI is unloaded | Wrap `OCIStmtPrepare2` handles exclusively in `OCIStmtPtr` (`OCIStmtReleaseDeleter`); guard `OCIStmtRelease` with `if (!IsOCILoaded()) { return OCI_SUCCESS; }` |
| Silent `SQLT_VEC` format detection disabled | Deleting `#define OCI_ATTR_VECTOR_DATA_FORMAT` while `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` stays in `src/oracle_scan.cpp` | Delete both the macro in `src/include/oracle_oci_api.hpp` and the `#ifdef`/`#endif` in `src/oracle_scan.cpp` together in `t04` |
| First-call `getenv("ORACLE_DEBUG")` racing with `ScopedTnsAdmin` `setenv("TNS_ADMIN")` | Worker thread calling `OracleDebugEnabled()` for the first time concurrently with wallet attach | Prime `(void)OracleDebugEnabled();` inside `OracleConnectionManager::OracleConnectionManager()` before any `CreateConnection()` can construct `ScopedTnsAdmin` |
| `ORA-24315` discarding healthy pooled sessions on Instant Client 23.x | Applying `OCI_ATTR_CALL_TIMEOUT` or `OCI_ATTR_STMTCACHESIZE` during checkout sync | Route both checkout attribute updates through `CheckOCIOptionalAttributeORA24315` so only non-`24315` errors discard the context |
| Dead host hanging forever when `oracle_call_timeout_ms = 0` | Disabling pre-attach server timeout when user sets `0` | Keep best-effort `10000ms` pre-attach `OCI_ATTR_CALL_TIMEOUT` on `srvhp` (ORA-24315-tolerant on Instant Client 23.x per `FP-OCI-03`), remove the misnumbered `OCI_ATTR_CONN_TIMEOUT = 177` call, and apply `0` post-attach on both `srvhp` and `svchp` |
| `pool->lock` held across network I/O or OCI handle destruction | Calling `OCIPing`, `OCIAttrSet`, or `ctx.reset()` while holding `pool->lock` | Perform `IsOracleContextHealthy`, checkout attribute sync, and `ctx.reset()` after `lock.unlock()`, re-locking only to decrement `pool->total` or notify `pool->cv` |

### 2.5 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Deep OCI env + in-place checkout sync + typed `OCIStmtPtr`** | `OCIEnvNlsCreate(873, 873)` in `repo:src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv`, `OCIStmtPtr` / `PrepareOCIStatement` in `repo:src/include/oracle_utils.hpp::HasDuplicateColumnNames`, and in-place timeout/cache sync + 30s idle `OCIPing` in `repo:src/oracle_connection_manager.cpp::OracleConnectionManager::Acquire` | High — centralizes encoding, statement release semantics, and session reuse invariants inside two core modules | High — callers consume `PrepareOCIStatement` and `OracleDebugEnabled()` with zero boilerplate or pool fragmentation | `2` seams (`oracle_oci_api`/`oracle_utils` + `OracleConnectionManager`) | Chosen: eliminates process-wide `setenv` races, preserves `oracle_connection_limit` pooling across `SET` changes, and prevents `OCIHandleFree` misuse by type |
| **Option 2: Add `call_timeout_ms` and `stmt_cache_size` to `OraclePoolKey`** | Extend `repo:src/include/oracle_connection_manager.hpp::OraclePoolKey` to key pools by timeout and cache size, keeping checkout read-only | Medium — avoids `OCIAttrSet` on checkout | Low — splits one logical database pool across multiple `OracleConnectionPool` instances, multiplying Oracle sessions and bypassing `oracle_connection_limit` | `2` seams (`OraclePoolKey` + `OracleConnectionManager`) | Rejected: violates single-pool session limits when users tune settings mid-session and incurs fresh TCP + auth handshakes on every `SET` |
| **Option 3: Mutate `NLS_LANG` via `SetOracleEnvVar` before `OCIEnvCreate`** | Call `SetOracleEnvVar("NLS_LANG", ".AL32UTF8")` under `WalletEnvLock()` before `OCIEnvCreate` in `repo:src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv` and keep `OCIStmtPrepare` | Low — relies on process global environment state and leaves statement caching unused | Low — mutates host process environment (racing with arbitrary host threads using `getenv`/`setlocale`), omits `OCI_NCHAR_LITERAL_REPLACE_ON`, and leaves `oracle_stmt_cache_size` inert | `1` env hook + `4` uncached caller paths | Rejected: unsafe in embedded DuckDB hosts (Python/R/JVM/Go), fails to enable `N'...'` literal replacement, and ignores statement caching |

## 3. Documentation & OKF Knowledge Plan

- `[0/1 files documented]` Chapter 1 implements the C++ runtime and pool lifecycle contracts; synchronized updates to `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md`, `.agents/bundles/knowledge/patterns/oci-raii-handles.md`, and `docs/COMPATIBILITY.md` are deferred to Chapter 3 (`tests-ci-docs-and-knowledge`) after Chapter 2 completes the statement-cache caller migration and retires `OCIStmtPrepare`[^root-spec].

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Task ID | Verification Strategy | Canonical Test / Check |
| --- | --- | --- | --- |
| R1 (constants, `OCIEnvNlsCreate`, `OCIStmtPrepare2`, `OCIStmtRelease`, retire `OCIEnvCreate`), R2 (`GetOrCreateEnv` UTF-8 init) | `"oci-utf8-pooling-and-lifecycle:t01"` | `regression_tdd` | `make release && make lint && make test-unit`; live check in `make integration` |
| R3 (`OCIStmtReleaseDeleter`, `OCIStmtPtr`, `PrepareOCIStatement`), R4 (`OracleDebugEnabled()`, O(N) `HasDuplicateColumnNames`) | `"oci-utf8-pooling-and-lifecycle:t02"` | `characterization` | `make release && make lint && make test-unit` |
| R2 (`NLS_SORT`/`NLS_COMP`), R3 (`OCI_STMT_CACHE`, `OCI_ATTR_STMTCACHESIZE`, `ALTER SESSION` `OCI_STRLS_CACHE_DELETE`), R4 (atomic `pool->stale`, debug priming), R5 (zero timeout, 30s idle `OCIPing`, checkout sync) | `"oci-utf8-pooling-and-lifecycle:t03"` | `regression_tdd` | `make release && make lint && make test-unit`; live assertions in `test/integration_tests/test_connection_pool_lifecycle.test` via `make integration` |
| R1 (remove duplicate `#define OCI_ATTR_VECTOR_DATA_FORMAT` + `#ifdef` guard), R4 (5 scan `ORACLE_DEBUG` call sites) | `"oci-utf8-pooling-and-lifecycle:t04"` | `characterization` | `make release && make lint && make test-unit`; `grep` verifies zero remaining macro/guard/scan `getenv("ORACLE_DEBUG")` |
| R4 (13 remaining `ORACLE_DEBUG` call sites across pushdown, functions, write) | `"oci-utf8-pooling-and-lifecycle:t05"` | `characterization` | `make release && make lint && make test-unit`; `grep` verifies zero `getenv("ORACLE_DEBUG")` across `src/` |

## 5. Implementation Plan

- [x] [015fc9f] t01 — Declare & lazily resolve UTF-8 and statement-cache OCI ABI symbols (`OCIEnvNlsCreate`, `OCIStmtPrepare2`, `OCIStmtRelease`), add verified OCI constants, and switch `GetOrCreateEnv()` to `AL32UTF8` (tasks/t01-oci-abi-utf8-env-and-symbols.md)
- [x] [015fc9f] t02 — Add RAII `PrepareOCIStatement`, cached `OracleDebugEnabled()`, and $O(N)$ `HasDuplicateColumnNames()` in `oracle_utils.hpp` (tasks/t02-raii-stmt-cache-and-utils.md)
- [x] [015fc9f] t03 — Wire `OCI_STMT_CACHE`, `NLS_SORT`/`NLS_COMP = BINARY`, atomic `pool->stale`, post-attach zero timeout, 30s idle `OCIPing`, checkout settings sync, and pool lifecycle tests (tasks/t03-session-cache-pooling-and-lifecycle.md)
- [x] [015fc9f] t04 — Remove duplicate `OCI_ATTR_VECTOR_DATA_FORMAT` macro and scan `#ifdef` guard, and migrate scan `ORACLE_DEBUG` checks to `OracleDebugEnabled()` (tasks/t04-scan-vector-macro-and-debug-env.md)
- [x] [015fc9f] t05 — Migrate remaining `ORACLE_DEBUG` checks in pushdown, functions, and writes to `OracleDebugEnabled()` (tasks/t05-pushdown-funcs-write-debug-env.md)

**Chapter Recovery Checkpoint**: `make release && make lint && make test-unit` (plus `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart make integration` when a container runtime is available).

## 6. Current State & Remaining Plan Snapshot

- Active state: `planned` (`status: stable`, `planning_status: complete`, `planning_quality: standard`)
- Current task: `"oci-utf8-pooling-and-lifecycle:t01"`
- Execution order: Step 1 (`t01`) -> Step 2 (`t02`) -> Step 3 (`t03`, `t04`, `t05` in parallel on separate files)
- Completed tasks: `0/5`
- Last reviewed commit: `null`
- Next step: Begin execution at `"oci-utf8-pooling-and-lifecycle:t01"` after root spec approval.
