---
type: Spec
flow_id: encoding-reliability-and-cleanup
title: "Character Encoding, Reliability, Performance & Cleanup"
description: "Fix UTF-8 and NCHAR encoding (Issue #50), sibling correctness and concurrency bugs, hot-path performance bottlenecks, dead code, and CI/doc/OKF drift on main (DuckDB v2.0.1)."
status: stable
state: planned
has_chapters: true
chapters:
  - oci-utf8-pooling-and-lifecycle
  - scan-write-pushdown-and-catalog
  - tests-ci-docs-and-knowledge
current_chapter: oci-utf8-pooling-and-lifecycle
current_task: "oci-utf8-pooling-and-lifecycle:t01"
planning_quality: standard
planning_degraded_reason: null
kind: Spec
parent_prd: null
plan_revision: 1
plan_commit: db141fb
state_revision: 1
last_reviewed_commit: null
created_at: 2026-12-11T01:05:53Z
tags: [oracle, oci, encoding, utf8, reliability, performance, cleanup]
sources:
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
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: "Scan bind, define buffer sizing, and fetch loop"
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleBindData
    title: "Scan bind data and streaming scan state definitions"
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::SetOracleOutputValue
    title: "OCI string/binary slicing and DuckDB vector population"
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveOciDescribe
    title: "Oracle datatype metadata and OCI describe registry"
  - id: oracle-conn
    resource: repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds
    title: "Metadata query execution and fetch loop"
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction
    title: "Attached table metadata hydration and scan binding"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink
    title: "Batched INSERT array bind and vector formatting"
  - id: pushdown
    resource: repo:src/oracle_pushdown.cpp::ConstantToSQL
    title: "Complex filter pushdown SQL generation"
  - id: catalog-state
    resource: repo:src/storage/oracle_catalog.cpp::OracleCatalogState::DetectOracleVersionInternal
    title: "Catalog version detection, cache invalidation, and state registry"
  - id: oracle-settings
    resource: repo:src/oracle_settings.cpp::ApplyAttachOptions
    title: "Attach option parsing and validation"
  - id: oracle-funcs
    resource: repo:src/oracle_functions.cpp::OracleExecuteFunction
    title: "Direct DDL/DML execution and utility scalar functions"
  - id: test-harness
    resource: repo:scripts/test_integration.sh
    title: "Containerized Oracle 23ai SQLLogicTest runner"
  - id: dist-workflow
    resource: repo:.github/workflows/main-distribution-pipeline.yml
    title: "Main extension distribution workflow platform exclusions"
  - id: compat-doc
    resource: repo:docs/COMPATIBILITY.md
    title: "Oracle Instant Client search order and DuckDB compatibility matrix"
---

# Character Encoding, Reliability, Performance & Cleanup

<!-- truth: start -->
- Root cause of Issue #50: `OracleConnectionManager::GetOrCreateEnv()` calls `OCIEnvCreate` instead of `OCIEnvNlsCreate(..., OCI_THREADED | OCI_OBJECT | OCI_NCHAR_LITERAL_REPLACE_ON, ..., 873, 873)`, leaving unset `NLS_LANG` on 7-bit `US7ASCII` and single-byte `NLS_LANG` locales emitting non-UTF-8 bytes into DuckDB `VARCHAR` vectors[^research-audit][^conn-mgr].
- Every OCI session initializes `OCISessionBegin(..., OCI_STMT_CACHE)` plus `ALTER SESSION SET ... NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'`, prepares statements through RAII `PrepareOCIStatement` (`OCIStmtPrepare2` + `OCIStmtRelease`, never `OCIHandleFree`), and uses `OCI_STRLS_CACHE_DELETE` on `ALTER SESSION` and `oracle_execute` DDL[^oci-api-hdr][^conn-mgr][^oracle-utils].
- Text defines use `SQLT_CHR` with exact `return_lens` byte counts, `NCHAR`/`NVARCHAR2`/`NCLOB` defines and binds set `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = 873`, binary `BLOB`/`RAW`/`LONG RAW` (`SQLT_BIN`) slicing never strips trailing `0x00` bytes, and `NVARCHAR2` pushdown emits `N'...'` literals[^oracle-scan][^type-conv][^oracle-write][^pushdown].
- Non-negotiable invariants preserved across all chapters: zero compile-time or load-time OCI SDK dependency (`dlopen`/`LoadLibraryA` lazy loading only), `output.SetChildCardinality(count)` on flat vectors, all `FP-OCI-01`..`FP-OCI-05` and `FP-DDB-01`..`FP-DDB-05` suppressions, and intact `.clang-format`/`.clang-tidy`/`.editorconfig` symlinks[^oci-api-cpp][^oracle-scan].
- Three sequential chapters deliver this work on `main` (DuckDB `v2.0.1`): `oci-utf8-pooling-and-lifecycle` -> `scan-write-pushdown-and-catalog` -> `tests-ci-docs-and-knowledge`.
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 Problem Statement & User Impact

Users reading and writing non-ASCII text (such as Polish diacritics `ąśćżźęółć` in GitHub Issue #50) receive corrupted characters when `NLS_LANG` is unset or set to a single-byte locale[^research-audit][^conn-mgr]. National character columns (`NCHAR`, `NVARCHAR2`, `NCLOB`) also lose characters on non-Unicode databases because OCI defines, binds, and pushed-down predicates omit `SQLCS_NCHAR` and `N'...'` prefixes[^oracle-scan][^oracle-write][^pushdown].

Code audit of the surrounding OCI, scan, write, pushdown, and catalog paths uncovered sibling correctness, concurrency, performance, and repository drift defects that share the same boundaries[^research-audit]:

- `RawSlice()` strips a trailing `0x00` byte on `BLOB`, `RAW`, and `LONG RAW` (`SQLT_BIN`), silently truncating binary payloads ending in zero[^type-conv].
- `DetectOracleVersionInternal()` wraps `V$INSTANCE` and `PRODUCT_COMPONENT_VERSION` in one `try` block, so non-DBA `ORA-00942` skips the fallback and caches `supports_json_type = false` permanently[^catalog-state].
- `OracleCatalogState::ClearCaches()` wipes `ATTACH`-pinned `current_schema`[^catalog-state][^oracle-settings].
- `~OracleConnectionHandle()` reads non-atomic `pool->stale` outside `pool->lock`, and 18 hot-path `getenv("ORACLE_DEBUG")` calls race with `ScopedTnsAdmin` calling `setenv("TNS_ADMIN")`[^conn-mgr-hdr][^conn-mgr].
- Pooled sessions ignore updated `oracle_call_timeout_ms` and `oracle_stmt_cache_size`, force a 10-second `srvhp` timeout when `call_timeout_ms == 0`, leave statement caching inert, and pay an `OCIPing()` round-trip on every checkout[^conn-mgr].
- Attached table scans run a redundant `OCI_DESCRIBE_ONLY` round-trip and allocate 4000B/4096B buffers for narrow numeric, temporal, and string columns[^table-entry][^oracle-scan][^oracle-write]. Per-row output type switching, `std::string` + `Value` `DECIMAL` allocations, `std::ostringstream` `VECTOR` formatting, and single-row metadata fetches add further overhead[^type-conv][^oracle-write][^oracle-conn].
- CI platform exclusions, `docs/COMPATIBILITY.md`, `.gitignore`, `scripts/test_integration.sh`, and OKF knowledge chapters have drifted from live code[^dist-workflow][^compat-doc][^test-harness].

### 1.2 Upstream Execution Baseline

- Branch: `main` (DuckDB `v2.0.1`, C++17, base commit `db141fb`).
- Fast offline verification (zero Oracle SDK required): `make release && make lint && make test-unit`.
- Live Oracle 23ai verification: `make integration` (or `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart make integration`).
- Bundle verification: `bb validate --okf --strict --workspace . --json`.

### 1.3 Code Analysis & Seam Summary

| Chapter | Subsystem & Files | Public Seam & Dependency Category |
| --- | --- | --- |
| `oci-utf8-pooling-and-lifecycle` | `src/include/oracle_oci_api.hpp`, `src/oracle_oci_api.cpp`, `src/include/oracle_connection_manager.hpp`, `src/oracle_connection_manager.cpp`, `src/include/oracle_utils.hpp`, plus `getenv("ORACLE_DEBUG")` and `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` call sites | Lazy OCI symbol table (`EnsureOCILoaded`), environment/pool lifecycle (`OracleConnectionManager::Acquire`, `GetOrCreateEnv`), RAII statement helper (`PrepareOCIStatement`); remote-owned boundary tested via offline unit tests + containerized Oracle[^oci-api-hdr][^oci-api-cpp][^conn-mgr][^oracle-utils] |
| `scan-write-pushdown-and-catalog` | `src/include/oracle_type_registry.hpp`, `src/oracle_type_registry.cpp`, `src/include/oracle_table_function.hpp`, `src/oracle_scan.cpp`, `src/include/oracle_type_conversion.hpp`, `src/oracle_type_conversion.cpp`, `src/oracle_connection.cpp`, `src/storage/oracle_table_entry.cpp`, `src/include/oracle_write.hpp`, `src/storage/oracle_write.cpp`, `src/oracle_pushdown.cpp`, `src/include/oracle_catalog_state.hpp`, `src/storage/oracle_catalog.cpp`, `src/oracle_settings.cpp`, `src/oracle_functions.cpp` | `oracle_scan`, `oracle_query`, `oracle_execute`, `ATTACH`, `INSERT INTO`, `OraclePushdownComplexFilter`, `OracleCatalogState`; pure type/setting logic unit-tested offline, live OCI verified via `make integration`[^oracle-scan][^type-reg][^type-conv][^table-entry][^oracle-write][^pushdown][^catalog-state][^oracle-funcs] |
| `tests-ci-docs-and-knowledge` | `test/integration_tests/oracle/{type_conversion,pushdown,write,streaming,schema_resolution}.test`, `test/integration_tests/test_write_lobs.test`, `scripts/test_integration.sh`, `.github/workflows/main-distribution-pipeline.yml`, `.gitignore`, `docs/COMPATIBILITY.md`, `.agents/bundles/knowledge/**`, `.agents/skills/review-duckdb-extension/references/false-positive-suppressions.md` | Public SQL tests (`ATTACH`, `oracle_scan`, `oracle_query`, `oracle_execute`, `INSERT INTO`), CI workflow config, documentation, and OKF v0.3 bundle[^test-harness][^dist-workflow][^compat-doc] |

### 1.4 Relevant OKF Knowledge Chapters & Skills

- `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md`
- `.agents/bundles/knowledge/domains/duckdb-extension.md`
- `.agents/bundles/knowledge/domains/oracle-oci.md`
- `.agents/bundles/knowledge/patterns/duckdb-pushdown.md`
- `.agents/bundles/knowledge/patterns/duckdb-write-pipeline.md`
- `.agents/bundles/knowledge/patterns/oci-raii-handles.md`
- `.agents/bundles/knowledge/gotchas/oracle-oci.md`
- `.agents/bundles/knowledge/testing/duckdb-test-harness.md`
- `.agents/skills/oracle-oci/SKILL.md` and `.agents/skills/review-oracle-oci/references/false-positive-suppressions.md`
- `.agents/skills/duckdb-extension/SKILL.md` and `.agents/skills/review-duckdb-extension/references/false-positive-suppressions.md`

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Functional & Performance Requirements

#### Chapter 1: `oci-utf8-pooling-and-lifecycle`

- **R1 (OCI C ABI & Lazy Loader)**: Declare and lazily resolve `OCIEnvNlsCreate`, `OCIStmtPrepare2`, and `OCIStmtRelease` in `src/include/oracle_oci_api.hpp` and `src/oracle_oci_api.cpp`[^oci-api-hdr][^oci-api-cpp]. Add verified constants: `OCI_CHARSET_AL32UTF8 = 873` (`ub2`), `OCI_NCHAR_LITERAL_REPLACE_ON = 0x00400000` (`ub4`), `OCI_STMT_CACHE = 0x00000040` (`ub4`), `OCI_STRLS_CACHE_DELETE = 0x0010` (`ub4`), `OCI_ATTR_CHARSET_ID = 31` (`ub4`), `OCI_ATTR_CHARSET_FORM = 32` (`ub4`), `SQLCS_IMPLICIT = 1` (`ub1`), `SQLCS_NCHAR = 2` (`ub1`), keeping `OCI_ATTR_CHAR_SIZE = 286` (`ub4`) and removing the misnumbered `OCI_ATTR_CONN_TIMEOUT = 177`. Remove the duplicate `#ifndef/#define/#endif OCI_ATTR_VECTOR_DATA_FORMAT` macro in `src/include/oracle_oci_api.hpp` alongside the matching `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` guard in `src/oracle_scan.cpp` so `SQLT_VEC` format detection stays active. Retire unused `OCIEnvCreate` once `GetOrCreateEnv()` switches to `OCIEnvNlsCreate`. Keep `OCIStmtRelease` destructor-safe by returning `OCI_SUCCESS` when `!IsOCILoaded()`.
- **R2 (UTF-8 Environment & Binary Session Collation)**: Update `OracleConnectionManager::GetOrCreateEnv()` to call `OCIEnvNlsCreate(&raw_env, OCI_THREADED | OCI_OBJECT | OCI_NCHAR_LITERAL_REPLACE_ON, nullptr, nullptr, nullptr, nullptr, 0, nullptr, OCI_CHARSET_AL32UTF8, OCI_CHARSET_AL32UTF8)` (both charset arguments non-zero to avoid `ORA-24820`)[^conn-mgr]. Update `CreateConnection()` to append `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` to the `ALTER SESSION SET` statement so Oracle string comparisons match DuckDB binary UTF-8 ordering even under linguistic `NLS_LANG` locales.
- **R3 (Statement Caching & RAII Helpers)**: Pass `OCI_STMT_CACHE` to `OCISessionBegin` in `CreateConnection()`, configure `OCI_ATTR_STMTCACHESIZE` on `svchp` before preparing the first statement, and add `OCIStmtReleaseDeleter`, `OCIStmtPtr`, and `PrepareOCIStatement` in `src/include/oracle_utils.hpp` backed by `OCIStmtPrepare2` + `OCIStmtRelease` (never calling `OCIHandleFree` on `OCIStmtPrepare2` handles)[^conn-mgr][^oracle-utils]. Prepare the `ALTER SESSION SET` statement in `CreateConnection()` with `OCI_STRLS_CACHE_DELETE`. Keep legacy `AllocateOCIStatement`/`AllocateSharedOCIStatement` and `OCIStmtPrepare` compiling during Chapter 1 until Chapter 2 migrates all callers and retires them.
- **R4 (Concurrency & Hot-Path Helper Safety)**: Change `OracleConnectionPool::stale` from `bool` to `std::atomic<bool>` (`memory_order_acquire`/`memory_order_release`) in `src/include/oracle_connection_manager.hpp` and `src/oracle_connection_manager.cpp`[^conn-mgr-hdr][^conn-mgr]. Add thread-safe one-time cached `OracleDebugEnabled()` (`static const bool` initialized once from `std::getenv("ORACLE_DEBUG")`) in `src/include/oracle_utils.hpp` and replace all 18 `getenv("ORACLE_DEBUG")` call sites across `src/oracle_scan.cpp` (5), `src/oracle_pushdown.cpp` (9), `src/oracle_functions.cpp` (3), and `src/storage/oracle_write.cpp` (1)[^oracle-utils]. Replace the $O(N^2)$ loop in `HasDuplicateColumnNames()` with an $O(N)$ `unordered_set<string>` lookup[^oracle-utils].
- **R5 (Pool Checkout Settings Sync, Zero Timeout & Idle `OCIPing`)**: Record `last_used`, `applied_call_timeout_ms`, and `applied_stmt_cache_size` on `OracleContext`[^conn-mgr-hdr][^conn-mgr]. In `CreateConnection()`, keep bounded 10s pre-attach connect timeouts on `srvhp`, then unconditionally apply post-attach `OCI_ATTR_CALL_TIMEOUT` (including `0` to disable timeout) to both `srvhp` and `svchp`. On pool checkout in `Acquire()`, always run zero-RTT `OCI_ATTR_SERVER_STATUS == OCI_SERVER_NORMAL`, invoke `OCIPing` only when idle duration exceeds 30 seconds (`std::chrono::seconds(30)`), and sync `OCI_ATTR_CALL_TIMEOUT` and `OCI_ATTR_STMTCACHESIZE` whenever requested `OracleSettings` differ from `ctx->applied_*` (discarding the session on fatal non-`ORA-24315` errors).

#### Chapter 2: `scan-write-pushdown-and-catalog`

- **R6 (NCHAR Charset Propagation & `SQLT_CHR` Defines)**: Read `OCI_ATTR_CHARSET_FORM` (`ub1`) in `OracleBindInternal` and `OracleConnection::QueryWithStringBinds`[^oracle-scan][^oracle-conn]. Carry `ub1 charset_form = SQLCS_IMPLICIT` across `OracleTypeMetadata`, `OracleTypeDecision`, `OracleColumnMetadata`, `OracleBindData`, and `OracleWriteBindData` so `NCHAR`, `NVARCHAR2`, and `NCLOB` preserve `SQLCS_NCHAR` (`2`) across describe, catalog hydration, scan defines, and write binds[^type-reg][^table-func-hdr][^oracle-write]. Switch text `OCIDefineByPos` calls in `OracleInitGlobal` and `QueryWithStringBinds` from `SQLT_STR` to `SQLT_CHR`. Whenever `charset_form == SQLCS_NCHAR` on a text `OCIDefine` or `OCIBind`, set `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` (`ub1`, size `0`) before `OCI_ATTR_CHARSET_ID = OCI_CHARSET_AL32UTF8` (`ub2`, size `0`).
- **R7 (UTF-8 & Compact Buffer Sizing + Zero-RTT Attached Table Bind)**: Add a shared `ComputeOracleFetchBufferSize` helper in `src/include/oracle_type_registry.hpp` returning final bounded byte sizes clamped to `<= 65535` per `FP-OCI-02`[^type-reg][^oracle-scan]. Use `65535` bytes for large or rewritten categories (`JSON`, `VECTOR`, `SPATIAL`, `XML`, `CLOB`/`NCLOB`, `BLOB`, `LONG`, `LONG RAW`) and `64` bytes for scalar non-string categories (`NUMERIC`, `FLOATING`, `TEMPORAL`, `TIMESTAMP_TZ`, `TIMESTAMP_LTZ`, `INTERVAL`). Size `RAW`/`ROW_ID` as `MaxValue(data_length, 64)` and `STANDARD` text as `MaxValue(char_length * 4, data_length)` (or `data_length * 4` when `char_length == 0`, fallback `4000`, floor `64`). Persist `data_length`, `char_length`, and `charset_form` on `OracleColumnMetadata` during `LoadColumns()` and build `OracleBindData` directly in `OracleTableEntry::GetScanFunction()` without invoking `OracleBindInternal()` or an `OCI_DESCRIBE_ONLY` round-trip[^table-entry].
- **R8 (Binary `BLOB`/`RAW` Preservation, Hoisted Dispatch & Direct `DECIMAL` Parsing)**: Use exact `(data, length)` slicing (`RawSlice`) inside `PopulateOracleOutputColumn()` and `SetOracleOutputValue()`'s `BLOB` branch so `SQLT_BIN` (`BLOB`, `RAW`, `LONG RAW`) and `SQLT_CHR` strings keep trailing `0x00` bytes. Keep temporary trailing-`'\0'` stripping only for legacy non-BLOB `SQLT_STR` calls until `src/oracle_scan.cpp` switches to `SQLT_CHR` + `PopulateOracleOutputColumn()` and `src/oracle_connection.cpp` switches to `SQLT_CHR`[^type-conv]. Add `PopulateOracleOutputColumn()` in `src/include/oracle_type_conversion.hpp` and `src/oracle_type_conversion.cpp` to hoist `target_type.id()` dispatch outside the per-row fetch loop in `OracleQueryFunction()`, and parse `DECIMAL` columns directly into flat `int16_t`/`int32_t`/`int64_t`/`hugeint_t` vectors via DuckDB's `TryDecimalStringCast` (`duckdb/common/operator/decimal_cast_operators.hpp`) without per-row `std::string` or `Value` heap allocations[^oracle-scan][^type-conv]. After `OracleQueryFunction()` and `QueryWithStringBinds()` migrate, retire `SetOracleOutputValue()`, temporary `Legacy*` shims, and header-public `OracleConversionContext` (confining `OracleConversionContext` to `src/oracle_type_conversion.cpp`'s anonymous namespace).
- **R9 (Metadata Batch Fetch, `OracleBindData::Equals` & Scan Dead Code)**: Update `OracleConnection::QueryWithStringBinds()` to cap `SQLT_JSON` and `SQLT_VEC` at `65535` bytes, apply `SQLT_CHR` + `SQLCS_NCHAR` + UTF-8 sizing, and fetch `64` rows per `OCIStmtFetch2` call using `OCIDefineArrayOfStruct` and `OCI_ATTR_ROWS_FETCHED` (processing final partial batches before breaking on `OCI_NO_DATA`)[^oracle-conn]. Add `OracleSettings::operator==` and update `OracleBindData::Equals()` to compare all semantic bind fields (`connection_string`, `wallet_path`, `base_query`, `query`, `direct_from_sql`, `direct_select_list_sql`, `pushdown_clauses`, `charset_forms`, `settings`)[^table-func-hdr][^oracle-scan]. Remove the dead `TO_CHAR` check in `OracleQueryBind()`[^oracle-scan].
- **R10 (Write Path & Pushdown Fixes)**: In `src/storage/oracle_write.cpp` and `src/include/oracle_write.hpp`, propagate `charset_forms` on `OracleWriteBindData` and set `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = 873` on `NCHAR`/`NVARCHAR2`/`NCLOB` binds[^oracle-write]. Guard `duck_ts.IsFinite()` in the `SQLT_ODT` fallback branch, lower the initial string/binary write buffer floor from `4096` to `64` bytes (growing from measured chunk `max_len`), and replace `std::ostringstream` in `FormatOracleVector()` with `duckdb_fmt::memory_buffer`. In `src/oracle_pushdown.cpp`, emit `N'...'` string literals for `NVARCHAR2` across `ConstantToSQL` and `TryExtractLike` (`~~`, `like_escape`, `prefix`, `suffix`, `contains`), and remove the dead `"OCI CHARACTER"` check in `CanPushdownLike()`[^pushdown].
- **R11 (Catalog State Fixes, Statement-Cache Caller Migration & Dead-Code Cleanup)**: In `src/storage/oracle_catalog.cpp` and `src/include/oracle_catalog_state.hpp`: isolate `V$INSTANCE` in its own `try/catch` inside `DetectOracleVersionInternal()` so `PRODUCT_COMPONENT_VERSION` runs on non-DBA `ORA-00942` and avoid setting `version_detected = true` when both queries fail transiently; store `ATTACH`-pinned `configured_current_schema` separately so `ClearCaches()` restores it; prune expired `weak_ptr` entries from `Registry()` and `AliasRegistry()` inside `Register()`; remove the dead `"oracle_current_schema"` insert in `src/oracle_settings.cpp`[^catalog-state][^oracle-settings]. Migrate all remaining statement callers (`src/oracle_connection.cpp`, `src/oracle_scan.cpp`, `src/oracle_functions.cpp`, `src/storage/oracle_write.cpp`) to `OCIStmtPtr` + `PrepareOCIStatement` (setting `OCI_STRLS_CACHE_DELETE` on `oracle_execute` DDL and refreshing per-statement timeout/prefetch attributes after prepare), then retire unused `AllocateOCIStatement`, `AllocateSharedOCIStatement`, and `OCIStmtPrepare`[^oracle-conn][^oracle-scan][^oracle-funcs][^oracle-write][^oracle-utils][^oci-api-hdr]. Once `OracleQueryFunction()` and `OracleTableEntry::GetScanFunction()` complete migration, retire `SetOracleOutputValue` / header-public `OracleConversionContext` and internalize `OracleBindInternal` inside `src/oracle_scan.cpp`'s anonymous namespace without dead `bind_data_ptr`, `state`, or `reject_bare_identifier` parameters[^type-conv][^table-func-hdr][^table-entry].

#### Chapter 3: `tests-ci-docs-and-knowledge`

- **R12 (Encoding, Binary, Catalog & Streaming Regression Tests)**: Add integration regressions in canonical `test/integration_tests/` files for Polish diacritics (`'ąśćżźęółć'`, `'ĄŚĆŻŹĘÓŁĆ'`), 4-byte UTF-8 emoji (`'😀🚀🎉'`), `VARCHAR2(N CHAR)` 4-byte boundaries, and `NCHAR`/`NVARCHAR2`/`NCLOB` read, write, and pushdown under `NLS_SORT = 'BINARY'`. Also add tests for trailing-`0x00` `BLOB`/`RAW`/`LONG RAW` byte-exact round-trips and `ATTACH ... (current_schema '...')` persistence across `oracle_clear_cache()`. Update `test/integration_tests/oracle/streaming.test` so 64000-byte JSON succeeds via working `JSON_SERIALIZE(... RETURNING CLOB)` and a `> 65535`-byte JSON row triggers the bounded-buffer error. Extend `scripts/test_integration.sh` to run the encoding/pushdown regression tests with both `NLS_LANG` unset and `NLS_LANG=POLISH_POLAND.EE8MSWIN1250`[^test-harness].
- **R13 (CI Parity, Repo Hygiene, Docs & OKF Knowledge Sync)**: Align `.github/workflows/main-distribution-pipeline.yml` `exclude_archs` with `description.yml` (adding `windows_amd64_mingw;windows_arm64`)[^dist-workflow]. Prune stale entries from `.gitignore` (`test/python/__pycache__/`, `test_connection.test`, `test/unit_tests/test_integration_temp.test`, `uv.toml`) and remove `LEGACY_INTEGRATION_TEMP_TEST_FILE` from `scripts/test_integration.sh`[^test-harness]. Update `docs/COMPATIBILITY.md` to match the 3-step library search order implemented in `src/oracle_oci_api.cpp::EnsureOCILoaded`[^compat-doc][^oci-api-cpp]. Synchronize drifted OKF knowledge chapters (`.agents/bundles/knowledge/domains/duckdb-extension.md`, `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md`, `.agents/bundles/knowledge/patterns/duckdb-pushdown.md`, `.agents/bundles/knowledge/patterns/oci-raii-handles.md`, `.agents/bundles/knowledge/domains/community-extensions.md`, `.agents/bundles/knowledge/domains/oracle-oci.md`, `.agents/bundles/knowledge/patterns/oci-batch-operations.md`) and `.agents/skills/review-duckdb-extension/references/false-positive-suppressions.md` while preserving all `FP-OCI-01`..`FP-OCI-05`, `FP-DDB-01`..`FP-DDB-05`, and config symlinks.

### 2.2 Public Type, Signature & Integration Contracts

- **OCI C ABI signatures (`src/include/oracle_oci_api.hpp`)**:
  - `sword OCIEnvNlsCreate(OCIEnv **envhpp, ub4 mode, dvoid *ctxp, dvoid *(*malocfp)(dvoid *ctxp, size_t size), dvoid *(*ralocfp)(dvoid *ctxp, dvoid *memptr, size_t newsize), void (*mfreefp)(dvoid *ctxp, dvoid *memptr), size_t xtramemsz, dvoid **usrmempp, ub2 charset, ub2 ncharset);`
  - `sword OCIStmtPrepare2(OCISvcCtx *svchp, OCIStmt **stmthp, OCIError *errhp, const OraText *stmttext, ub4 stmt_len, const OraText *key, ub4 keylen, ub4 language, ub4 mode);`
  - `sword OCIStmtRelease(OCIStmt *stmthp, OCIError *errhp, const OraText *key, ub4 keylen, ub4 mode);`
- **RAII Statement & Utility Helpers (`src/include/oracle_utils.hpp`)**:
  - `struct OCIStmtReleaseDeleter { OCIError *errhp = nullptr; ub4 release_mode = OCI_DEFAULT; void operator()(OCIStmt *stmt) const noexcept; };`
  - `using OCIStmtPtr = std::unique_ptr<OCIStmt, OCIStmtReleaseDeleter>;`
  - `OCIStmtPtr PrepareOCIStatement(OCISvcCtx *svchp, OCIError *errhp, const std::string &sql, const std::string &msg, ub4 release_mode = OCI_DEFAULT);`
  - `bool OracleDebugEnabled() noexcept;`
- **Type Registry & Sizing Contracts (`src/include/oracle_type_registry.hpp`)**:
  - `OracleTypeMetadata`: add `ub1 charset_form = SQLCS_IMPLICIT;`.
  - `OracleTypeDecision`: add `ub1 charset_form = SQLCS_IMPLICIT;`.
  - `OracleColumnMetadata`: add `idx_t data_length = 0; idx_t char_length = 0; ub1 charset_form = SQLCS_IMPLICIT;`.
  - `ub4 ComputeOracleFetchBufferSize(OracleTypeCategory category, bool requires_query_rewrite, idx_t data_length, idx_t char_length);`
- **Column Batch Population (`src/include/oracle_type_conversion.hpp`)**:
  - `void PopulateOracleOutputColumn(ClientContext &context, Vector &output_vector, idx_t row_count, const char *col_buf, ub4 element_size, const vector<sb2> &indicators, const vector<ub2> &return_lens, const LogicalType &target_type, const string &column_name, const string &oracle_type);`
- **Handle Teardown Order Contract**:
  - `OracleScanState` (`conn_handle` declared before `stmt`) and `OracleWriteGlobalState` (`connection` declared before `stmthp`) must destroy their `OCIStmt` before releasing the connection handle back to the pool so `OCIStmtRelease` always executes against a live `errhp` and `svchp`[^table-func-hdr][^oracle-write].

### 2.3 Non-Goals

- Streaming `> 65535`-byte `CLOB`/`BLOB`/`JSON` payloads via `OCILobRead2`/`OCILobWrite2` (`FP-OCI-02` `ub2` 65535-byte bounded buffer remains intentional)[^research-audit].
- Backporting commits to `feat/duckdb-v1.5.6`, bumping versions/tags, merging PR #52, or submitting PRs to `duckdb/community-extensions` (tracked separately in a follow-up release spec)[^research-audit].
- Adding `andium` (`v1.4.5`) or `ref_next` build tracks (both disabled upstream in `duckdb/community-extensions`)[^research-audit].
- Introducing Python/`pytest-databases` tooling (repository stays native C++ SQLLogicTest)[^research-audit].
- Modifying `.clang-format`, `.clang-tidy`, or `.editorconfig` symlinks into `duckdb/`.

### 2.4 Failure Modes & Edge-Case Invariants

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| `OCIStmtRelease` called on freed `errhp`/`svchp` or `OCIHandleFree` called on `OCIStmtPrepare2` handle | Wrong member order or legacy deleter mixed with `OCIStmtPrepare2` | Keep `stmt`/`stmthp` declared after `conn_handle`/`connection`; use `OCIStmtReleaseDeleter` exclusively for `OCIStmtPrepare2`; guard `OCIStmtRelease` with `if (!IsOCILoaded()) return OCI_SUCCESS;` |
| Silent `SQLT_VEC` format regression between Chapter 1 and Chapter 2 | Removing `#define OCI_ATTR_VECTOR_DATA_FORMAT` while `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` remains in `src/oracle_scan.cpp` | Remove the `#ifdef` guard in `src/oracle_scan.cpp` in the same Chapter 1 task that deletes the duplicate `#define` |
| `NCHAR`/`NVARCHAR2` charset silently reset to `AL32UTF8` implicit form | Setting `OCI_ATTR_CHARSET_ID` before `OCI_ATTR_CHARSET_FORM`, or passing `ub4*` instead of `ub1*` | Always pass `ub1` to `OCI_ATTR_CHARSET_FORM`, and always set `OCI_ATTR_CHARSET_FORM` before `OCI_ATTR_CHARSET_ID` |
| Cached statement inherits stale `OCI_ATTR_CALL_TIMEOUT` or `OCI_ATTR_PREFETCH_ROWS` | Reusing a statement from OCI session cache across differing DuckDB settings | Apply `OCI_ATTR_CALL_TIMEOUT` (including `0`) and prefetch attrs (`OCI_ATTR_PREFETCH_ROWS`, `OCI_ATTR_PREFETCH_MEMORY`) after every `PrepareOCIStatement`; evict one-off `ALTER SESSION` and `oracle_execute` DDL via `OCI_STRLS_CACHE_DELETE` |
| Partial final metadata batch dropped in `QueryWithStringBinds` | Breaking immediately on `OCI_NO_DATA` without checking `OCI_ATTR_ROWS_FETCHED` | Query `OCI_ATTR_ROWS_FETCHED` on `OCI_NO_DATA`, process all `rows_fetched` rows, and break only when `status == OCI_NO_DATA` after extraction |
| `ORA-24820` on `OCIEnvNlsCreate` | Passing `0` for either `charset` or `ncharset` | Pass `OCI_CHARSET_AL32UTF8` (`873`) for both `charset` and `ncharset` |
| Trailing `'\0'` corrupts non-BLOB scans between Chapter 2 Step 1 (`t02`) and Step 2 (`t04`/`t05`) | Removing trailing-`'\0'` stripping from legacy `SQLT_STR` callers before `src/oracle_scan.cpp` and `src/oracle_connection.cpp` switch to `SQLT_CHR` | Use exact `RawSlice` in `PopulateOracleOutputColumn` and `SetOracleOutputValue`'s `BLOB` branch, keep temporary `Legacy*` NUL-stripping shims for legacy `SQLT_STR` paths until `t04` and `t05` switch atomically to `SQLT_CHR`, then retire `SetOracleOutputValue` and `Legacy*` in `t09` |
| Transient catalog network glitch permanently disables Oracle 21c/23ai features | Setting `version_detected = true` when both `V$INSTANCE` and `PRODUCT_COMPONENT_VERSION` throw | Isolate each query in its own `try/catch`; set `version_detected = true` only when a version parses or at least one query succeeds cleanly |

### 2.5 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Deep OCI boundary + shared type/sizing registry** | `OCIEnvNlsCreate(873, 873)` + `OCI_NCHAR_LITERAL_REPLACE_ON` in `repo:src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv`; checkout attr sync + 30s idle `OCIPing` in `Acquire`; `PrepareOCIStatement` in `repo:src/include/oracle_utils.hpp::HasDuplicateColumnNames`; `charset_form` + `ComputeOracleFetchBufferSize` in `repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveOciDescribe` | High — centralizes UTF-8/NCHAR rules, statement cache lifecycle, and buffer sizing | High — each invariant has one owning module; scan, write, pushdown, and catalog stay thin consumers | `2` core seams (OCI lifecycle boundary + type/sizing registry) | Chosen: fixes Issue #50 across read, write, metadata, and pushdown without mutating process env vars or multiplying pool sessions |
| **Option 2: Process `NLS_LANG` mutation + expanded `OraclePoolKey`** | Call `setenv("NLS_LANG", ".AL32UTF8")` before `OCIEnvCreate`, add `call_timeout_ms`/`stmt_cache_size` to `repo:src/include/oracle_connection_manager.hpp::OracleConnectionPool`, and retain legacy `OCIStmtPrepare` across `repo:src/oracle_scan.cpp::OracleInitGlobal` and `repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink` | Low — leaks global env side effects and leaves statement caching unused | Low — `setenv` races with host threads; extra pool keys multiply Oracle sessions and weaken `oracle_connection_limit` | `4` caller paths managing statements and NCHAR independently | Rejected: introduces POSIX `setenv`/`getenv` races, breaks host process locale isolation, and leaves `oracle_stmt_cache_size` inert |
| **Option 3: Server-side SQL `CONVERT`/`TO_CHAR` rewrites + `SQLT_STR + 1`** | Wrap character columns in `ConversionExpression` (`repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveOciDescribe`) and pad `SQLT_STR` define buffers with `+ 1` NUL byte | Medium-low — couples query rewriting to encoding conversion | Fragmented — disables filter pushdown on wrapped text columns (`pushdown_eligible = false`), leaves `INSERT` writes (`repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink`) and metadata reads (`repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds`) unfixed | `3` separate encoding adapters across scan, write, and metadata | Rejected: defeats Oracle index pushdown on string columns, cannot represent embedded NULs or full 65535B strings in `SQLT_STR`, and fails to fix write paths |

## 3. Documentation & OKF Knowledge Plan

- `[0/14 files documented]` `docs/COMPATIBILITY.md` — align Instant Client library search order with the 3 steps implemented in `src/oracle_oci_api.cpp::EnsureOCILoaded`.
- `[0/14 files documented]` `.agents/bundles/knowledge/domains/duckdb-extension.md`, `patterns/duckdb-pushdown.md`, and `.agents/skills/review-duckdb-extension/references/false-positive-suppressions.md` — correct `filter_pushdown = false`, remove retired `FilterToSQL` / `OraclePushdownFilterSet` / `filter_prune` references while preserving `FP-DDB-01`..`FP-DDB-05`, and document `NVARCHAR2` `N'...'` pushdown.
- `[0/14 files documented]` `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md`, `patterns/oci-raii-handles.md`, and `domains/community-extensions.md` — update `OCIEnvNlsCreate`, `OCI_STMT_CACHE` + `PrepareOCIStatement` (`OCIStmtPrepare2`/`OCIStmtRelease`), `EnsureOCILoaded`, `OracleContext` header/source paths, `TIME_ZONE = '+00:00'` + `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'`, checkout attr sync, 30s idle `OCIPing`, zero-RTT `OracleTableEntry::GetScanFunction`, and OCI symbol count (`23`).
- `[0/14 files documented]` `.agents/bundles/knowledge/domains/oracle-oci.md`, `patterns/oci-batch-operations.md`, and `gotchas/oracle-oci.md` — replace retired `SetOracleOutputValue`, stale `GetOracleSettings` path (`src/oracle_settings.cpp` -> `src/oracle_connection_resolver.cpp::GetOracleSettings`), `OCIStmtPrepare`, and `SQLT_STR` references/URIs with `PopulateOracleOutputColumn`, `PrepareOCIStatement`, `SQLT_CHR` + `SQLCS_NCHAR`, `ComputeOracleFetchBufferSize`, and direct `TryDecimalStringCast`.
- `[0/14 files documented]` `.agents/bundles/knowledge/testing/duckdb-test-harness.md`, `product/product.md`, `knowledge/architecture/duckdb-extension-architecture.md`, and `knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md` — document dual `NLS_LANG` integration runs and fix dead `OCIInitClient`, `OCIEnvCreate`, and `filter_prune` references.

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Owning Chapter | Verification Strategy | Canonical Test / Check |
| --- | --- | --- | --- |
| R1, R2, R3, R4, R5 | `oci-utf8-pooling-and-lifecycle` | `regression_tdd` + `static_validation` | `make release && make lint && make test-unit`; live pool/charset check in `make integration` |
| R6, R7, R8, R9, R10, R11 | `scan-write-pushdown-and-catalog` | `regression_tdd` + `characterization` | `make release && make lint && make test-unit`; live scan/write/pushdown/catalog check in `make integration` |
| R12 | `tests-ci-docs-and-knowledge` | `integration_acceptance` | `make integration` including `env -u NLS_LANG` and `NLS_LANG=POLISH_POLAND.EE8MSWIN1250` runs |
| R13 | `tests-ci-docs-and-knowledge` | `static_validation` + `documentation_validation` | `bb validate --okf --strict --workspace . --json`, `make lint`, workflow/descriptor parity check |

## 5. Implementation Plan

- [ ] oci-utf8-pooling-and-lifecycle — OCI UTF-8 Environment, Statement Caching, Pooling & Lifecycle (chapters/oci-utf8-pooling-and-lifecycle/spec.md)
  - **Chapter Recovery Checkpoint**: `make release && make lint && make test-unit`
- [ ] scan-write-pushdown-and-catalog — Scan, Write, Pushdown & Catalog Correctness and Performance (chapters/scan-write-pushdown-and-catalog/spec.md)
  - **Chapter Recovery Checkpoint**: `make release && make lint && make test-unit`
- [ ] tests-ci-docs-and-knowledge — Regression Tests, CI Parity, Docs & OKF Knowledge Sync (chapters/tests-ci-docs-and-knowledge/spec.md)
  - **Chapter Recovery Checkpoint**: `make release && make lint && make test-unit && make integration && bb validate --okf --strict --workspace . --json`

## 6. Current State & Remaining Plan Snapshot

- Active state: `planned` (`status: stable`, `planning_quality: standard`)
- Current chapter / task: `oci-utf8-pooling-and-lifecycle` / `"oci-utf8-pooling-and-lifecycle:t01"`
- Completed chapters: `0/3`
- Last reviewed commit: `null`
- Next step: Run independent spec review and approve the spec to start execution at `"oci-utf8-pooling-and-lifecycle:t01"`.
