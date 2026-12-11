---
type: Spec
parent_flow: encoding-reliability-and-cleanup
flow_id: encoding-reliability-and-cleanup
chapter_id: scan-write-pushdown-and-catalog
title: "Scan, Write, Pushdown & Catalog Correctness and Performance"
description: "Propagate UTF-8 and NCHAR charset semantics across scan, metadata, write, and pushdown paths, eliminate binary truncation and catalog version/schema bugs, remove hot-path memory and allocation overhead, and complete statement-cache migration."
status: stable
state: completed
planning_status: complete
planning_quality: standard
planning_degraded_reason: null
depends_on_chapters:
  - oci-utf8-pooling-and-lifecycle
replan_trigger: null
plan_revision: 1
plan_commit: db141fb
state_revision: 1
current_task: null
last_verified_checkpoint: null
last_reviewed_commit: 304f0bd
created_at: 2026-12-11T01:16:07Z
updated_at: 2026-12-11T02:02:00Z
tags: [oracle, oci, encoding, scan, write, pushdown, catalog]
sources:
  - id: research-audit
    resource: repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md
    title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
  - id: type-reg-hdr
    resource: repo:src/include/oracle_type_registry.hpp::OracleTypeRegistry
    title: "Oracle datatype metadata, column metadata, and type registry header"
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveOciDescribe
    title: "Oracle datatype metadata and OCI describe registry implementation"
  - id: type-conv-hdr
    resource: repo:src/include/oracle_type_conversion.hpp::SetOracleOutputValue
    title: "Oracle output conversion header"
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::SetOracleOutputValue
    title: "OCI string/binary conversion and DuckDB vector population"
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleBindData
    title: "Scan bind data and global scan state definitions"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: "Scan bind, define buffer sizing, and fetch loop"
  - id: oracle-conn-hdr
    resource: repo:src/include/oracle_connection.hpp::OracleConnection
    title: "Metadata connection wrapper header"
  - id: oracle-conn
    resource: repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds
    title: "Metadata query execution and fetch loop"
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction
    title: "Attached table metadata hydration and scan binding"
  - id: oracle-write-hdr
    resource: repo:src/include/oracle_write.hpp::OracleWriteGlobalState
    title: "Batched INSERT bind data and global write state header"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink
    title: "Batched INSERT array bind and vector formatting"
  - id: pushdown
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: "Complex filter pushdown SQL generation"
  - id: catalog-hdr
    resource: repo:src/include/oracle_catalog_state.hpp::OracleCatalogState
    title: "Attached catalog state header"
  - id: catalog-state
    resource: repo:src/storage/oracle_catalog.cpp::OracleCatalogState::DetectOracleVersionInternal
    title: "Catalog version detection, cache invalidation, and state registry"
  - id: settings-hdr
    resource: repo:src/include/oracle_settings.hpp::OracleSettings
    title: "Oracle extension settings struct"
  - id: oracle-settings
    resource: repo:src/oracle_settings.cpp::ApplyAttachOptions
    title: "Attach option parsing and validation"
  - id: oracle-funcs
    resource: repo:src/oracle_functions.cpp::OracleExecuteFunction
    title: "Direct DDL/DML execution scalar function"
  - id: oracle-utils
    resource: repo:src/include/oracle_utils.hpp::AllocateOCIStatement
    title: "OCI RAII handle helpers"
  - id: oci-api-hdr
    resource: repo:src/include/oracle_oci_api.hpp::OCIStmtPrepare
    title: "In-tree OCI C ABI declarations"
  - id: oci-api-cpp
    resource: repo:src/oracle_oci_api.cpp::OCIStmtPrepare
    title: "Lazy runtime OCI symbol dispatcher"
---

# Scan, Write, Pushdown & Catalog Correctness and Performance

<!-- truth: start -->
- Chapter 2 delivers root requirements R6 through R11 on `main` (DuckDB `v2.0.1`), assuming Chapter 1 (`oci-utf8-pooling-and-lifecycle`) has already added `OCIEnvNlsCreate`, `OCI_ATTR_CHARSET_FORM`, `OCI_ATTR_CHARSET_ID`, `SQLCS_IMPLICIT`, `SQLCS_NCHAR`, `OCI_STRLS_CACHE_DELETE`, `OCIStmtPtr`, `PrepareOCIStatement`, and `OracleDebugEnabled`[^research-audit][^oci-api-hdr].
- Text defines across scans and metadata queries use `SQLT_CHR` with exact byte lengths in `return_lens`, `NCHAR`/`NVARCHAR2`/`NCLOB` defines and binds always set `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` (`ub1`, size `0`) before `OCI_ATTR_CHARSET_ID = OCI_CHARSET_AL32UTF8` (`ub2`, size `0`), and `NVARCHAR2` pushdown emits `N'...'` literals[^oracle-scan][^oracle-conn][^oracle-write][^pushdown].
- Fetch buffer sizing is unified in `ComputeOracleFetchBufferSize` (`<= 65535` bytes per `FP-OCI-02`, `64` bytes for scalar non-strings, `MaxValue(char_length * 4, data_length)` for `STANDARD` text), and `OracleTableEntry::GetScanFunction` builds `OracleBindData` directly from persisted `OracleColumnMetadata` without an `OCI_DESCRIBE_ONLY` round-trip[^type-reg-hdr][^table-entry].
- `RawSlice` uses exact `(data, length)` bytes across `PopulateOracleOutputColumn` and `SetOracleOutputValue`'s `LogicalTypeId::BLOB` branch so `BLOB`/`RAW`/`LONG RAW` (`SQLT_BIN`) payloads stay intact, while temporary `Legacy*` shims preserve trailing-`'\0'` stripping exclusively for legacy non-BLOB `SQLT_STR` callers until `t04` switches `src/oracle_scan.cpp` to `SQLT_CHR` + `PopulateOracleOutputColumn` atomically and `t05` switches `src/oracle_connection.cpp` to `SQLT_CHR`; `PopulateOracleOutputColumn` hoists `target_type.id()` dispatch outside the row loop and parses `DECIMAL` directly into flat vectors via `TryDecimalStringCast`; `OracleQueryFunction` preserves `output.SetChildCardinality(rows_fetched)`[^type-conv][^oracle-scan].
- Catalog version detection isolates `V$INSTANCE` from `PRODUCT_COMPONENT_VERSION` so non-DBA `ORA-00942` falls back and transient failures are not cached; `ClearCaches` restores `ATTACH`-pinned `configured_current_schema`; `Register` prunes expired `weak_ptr` entries; all four remaining statement callers migrate to `OCIStmtPtr` + `PrepareOCIStatement` before retiring `AllocateOCIStatement`, `AllocateSharedOCIStatement`, and `OCIStmtPrepare` (`t08`), retiring `SetOracleOutputValue`, temporary `Legacy*` shims, and header-public `OracleConversionContext` (`t09`), and internalizing `OracleBindInternal` into `src/oracle_scan.cpp` (`t10`)[^catalog-state][^oracle-funcs][^oracle-utils][^oci-api-cpp].
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 Chapter Scope & Non-Goals

This chapter fixes character encoding, binary fidelity, catalog metadata reliability, hot-path memory and CPU bottlenecks, and statement-cache migration across the scan, metadata, write, pushdown, and catalog subsystems[^research-audit].

- **In scope (R6–R11)**:
  - `NCHAR`/`NVARCHAR2`/`NCLOB` charset form propagation across describe, catalog hydration, scan defines, metadata defines, write binds, and SQL pushdown literals[^type-reg][^oracle-scan][^oracle-conn][^oracle-write][^pushdown].
  - Switching text defines from `SQLT_STR` to `SQLT_CHR`, unifying UTF-8 and compact buffer sizing in `ComputeOracleFetchBufferSize`, and removing the redundant `OCI_DESCRIBE_ONLY` round-trip on attached tables[^type-reg-hdr][^oracle-scan][^table-entry].
  - Eliminating silent trailing-`0x00` truncation on `BLOB`/`RAW`/`LONG RAW`, hoisting per-column output dispatch in `PopulateOracleOutputColumn`, and parsing `DECIMAL` directly into flat DuckDB vectors without per-row `std::string` or `Value` heap allocations[^type-conv][^oracle-scan].
  - Batch-fetching `64` metadata rows per `OCIStmtFetch2` in `QueryWithStringBinds` with `SQLT_JSON`/`SQLT_VEC` caps, fixing `OracleBindData::Equals` via `OracleSettings::operator==`, removing dead `TO_CHAR`, `"OCI CHARACTER"`, and `"oracle_current_schema"` checks, guarding non-finite `SQLT_ODT` fallback timestamps, lowering initial write string buffers to `64` bytes, and formatting `VECTOR` writes with `duckdb_fmt::memory_buffer`[^oracle-conn][^oracle-scan][^oracle-write][^pushdown][^oracle-settings].
  - Isolating `V$INSTANCE` from `PRODUCT_COMPONENT_VERSION` in `DetectOracleVersionInternal`, preserving `ATTACH`-pinned `configured_current_schema` across `ClearCaches`, and pruning expired catalog registry weak pointers[^catalog-state].
  - Migrating all four remaining statement callers to `PrepareOCIStatement`, retiring legacy `AllocateOCIStatement`, `AllocateSharedOCIStatement`, `OCIStmtPrepare`, and `SetOracleOutputValue`, and internalizing `OracleBindInternal` into `src/oracle_scan.cpp` once `OracleTableEntry::GetScanFunction` stops calling it[^oracle-funcs][^oracle-utils][^oci-api-hdr][^oci-api-cpp].
- **Out of scope (owned by sibling chapters or separate specs)**:
  - `OCIEnvNlsCreate`, session `NLS_SORT = 'BINARY'`, `OCISessionBegin(..., OCI_STMT_CACHE)`, `OracleConnectionPool::stale` atomic fix, `OracleDebugEnabled`, and checkout timeout/idle-ping logic (completed in Chapter 1 `oci-utf8-pooling-and-lifecycle`).
  - New SQLLogicTest integration suites, `scripts/test_integration.sh` dual-`NLS_LANG` execution, CI `exclude_archs`, `docs/COMPATIBILITY.md`, `.gitignore`, and OKF knowledge synchronization (completed in Chapter 3 `tests-ci-docs-and-knowledge`).
  - Streaming `> 65535`-byte LOBs via `OCILobRead2`/`OCILobWrite2` (`FP-OCI-02` remains intact) or modifying `.clang-format`/`.clang-tidy`/`.editorconfig` symlinks.

### 1.2 Code Analysis & Seam Summary

| Area | Files Examined | Public Seam and Dependency Category |
| --- | --- | --- |
| Type registry & sizing | `src/include/oracle_type_registry.hpp::OracleTypeRegistry`, `src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveOciDescribe` | Pure metadata/OCI datatype policy and fetch buffer sizing; no network I/O[^type-reg-hdr][^type-reg] |
| Output conversion | `src/include/oracle_type_conversion.hpp::SetOracleOutputValue`, `src/oracle_type_conversion.cpp::SetOracleOutputValue` | DuckDB flat-vector population (`StringVector`, `TryDecimalStringCast`) for scan chunks[^type-conv-hdr][^type-conv] |
| Catalog & settings | `src/include/oracle_catalog_state.hpp::OracleCatalogState`, `src/storage/oracle_catalog.cpp::OracleCatalogState::DetectOracleVersionInternal`, `src/include/oracle_settings.hpp::OracleSettings`, `src/oracle_settings.cpp::ApplyAttachOptions` | `ATTACH`, `oracle_clear_cache`, dictionary version detection, and settings equality[^catalog-hdr][^catalog-state][^settings-hdr][^oracle-settings] |
| Scan & attached table bind | `src/include/oracle_table_function.hpp::OracleBindData`, `src/oracle_scan.cpp::OracleInitGlobal`, `src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction` | `oracle_scan`, `oracle_query`, attached table scans, and `OCIDefineByPos` fetch loop[^table-func-hdr][^oracle-scan][^table-entry] |
| Metadata & DDL execute | `src/include/oracle_connection.hpp::OracleConnection`, `src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds`, `src/oracle_functions.cpp::OracleExecuteFunction` | Metadata dictionary queries and `oracle_execute` statement lifecycle[^oracle-conn-hdr][^oracle-conn][^oracle-funcs] |
| Write & pushdown | `src/include/oracle_write.hpp::OracleWriteGlobalState`, `src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink`, `src/oracle_pushdown.cpp::OraclePushdownComplexFilter` | `INSERT INTO` batched array bind and `WHERE` pushdown SQL generation[^oracle-write-hdr][^oracle-write][^pushdown] |
| Legacy statement cleanup | `src/include/oracle_utils.hpp::AllocateOCIStatement`, `src/include/oracle_oci_api.hpp::OCIStmtPrepare`, `src/oracle_oci_api.cpp::OCIStmtPrepare` | Lazy OCI symbol table and RAII statement helper retirement[^oracle-utils][^oci-api-hdr][^oci-api-cpp] |

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Chapter Requirements (R6–R11)

- **R6 (NCHAR Charset Propagation & `SQLT_CHR` Defines)**:
  - Read `OCI_ATTR_CHARSET_FORM` (`ub1`) in `OracleBindInternal` and `OracleConnection::QueryWithStringBinds` (defaulting to `SQLCS_IMPLICIT` if `OCIAttrGet` does not return `OCI_SUCCESS`)[^oracle-scan][^oracle-conn].
  - Carry `ub1 charset_form = SQLCS_IMPLICIT` across `OracleTypeMetadata`, `OracleTypeDecision`, `OracleColumnMetadata`, `OracleBindData`, and `OracleWriteBindData`. In `OracleTypeRegistry::ResolveOciDescribe`, distinguish `NCHAR` (`SQLT_AFC`), `NVARCHAR2` (`SQLT_CHR`/`SQLT_VCS`/`SQLT_AVC`), and `OCI NCLOB` (`SQLT_CLOB`) when `metadata.charset_form == SQLCS_NCHAR`; in `ResolveMetadata`, set `decision.charset_form = SQLCS_NCHAR` for `NCHAR`, `NVARCHAR2`, `NCLOB`, `NATIONAL CHAR`, and `NATIONAL CHARACTER`[^type-reg-hdr][^type-reg].
  - Switch text `OCIDefineByPos` calls (including the dummy `SELECT 1` define) in `OracleInitGlobal` and `QueryWithStringBinds` from `SQLT_STR` to `SQLT_CHR`. Whenever a text `OCIDefine` or `OCIBind` targets `SQLCS_NCHAR`, call `OCIAttrSet(..., OCI_ATTR_CHARSET_FORM, &csform, 0, ...)` (`ub1`) before `OCIAttrSet(..., OCI_ATTR_CHARSET_ID, &csid, 0, ...)` (`ub2 = OCI_CHARSET_AL32UTF8`)[^oracle-scan][^oracle-conn][^oracle-write].
- **R7 (Unified Fetch Buffer Sizing & Zero-RTT Attached Table Bind)**:
  - Add `ComputeOracleFetchBufferSize` in `src/include/oracle_type_registry.hpp` and `src/oracle_type_registry.cpp` returning final byte sizes clamped to `<= 65535` (`FP-OCI-02`): `65535` for large or rewritten categories (`requires_query_rewrite || IsLargeOracleCategory(category)`), `64` for scalar non-string categories (`NUMERIC`, `FLOATING`, `TEMPORAL`, `TIMESTAMP_TZ`, `TIMESTAMP_LTZ`, `INTERVAL`), `MaxValue(data_length, 64)` clamped to `65535` for `RAW`/`ROW_ID`, and `MaxValue(char_length * 4, data_length)` (or `data_length * 4` when `char_length == 0`, fallback `4000`, floor `64`, cap `65535`, overflow-safe) for `STANDARD` text[^type-reg-hdr][^type-reg].
  - Store final bounded byte sizes directly in `OracleBindData::oci_sizes` and remove the redundant `* 4` scaling and `4000`-byte floor from `OracleInitGlobal`[^oracle-scan].
  - Persist `data_length`, `char_length`, and `charset_form` on `OracleColumnMetadata` in `LoadColumns`, and construct `OracleBindData` directly in `OracleTableEntry::GetScanFunction` via `ResolveOracleConnection` without calling `OracleBindInternal` or performing an `OCI_DESCRIBE_ONLY` round-trip[^table-entry].
- **R8 (Binary `BLOB`/`RAW` Preservation, Hoisted Dispatch & Direct `DECIMAL` Parsing)**:
  - Use exact `(data, length)` slicing (`RawSlice`) inside `PopulateOracleOutputColumn` and `SetOracleOutputValue`'s `LogicalTypeId::BLOB` branch so `SQLT_BIN` (`BLOB`, `RAW`, `LONG RAW`) and `SQLT_CHR` strings never lose trailing `0x00` bytes; keep temporary file-private `LegacyStrSlice` / `LegacyTrimmedSlice` / `LegacyReadOracleString` NUL-stripping shims exclusively for legacy non-BLOB `SQLT_STR` paths in `SetOracleOutputValue` and `TryParseOracleMetadataInt` / `TryParseOracleMetadataIndex` until `t04` atomically switches `src/oracle_scan.cpp` to `SQLT_CHR` + `PopulateOracleOutputColumn` and `t05` switches `src/oracle_connection.cpp` to `SQLT_CHR`[^type-conv].
  - Add `PopulateOracleOutputColumn` in `src/include/oracle_type_conversion.hpp` and `src/oracle_type_conversion.cpp` hoisting `target_type.id()` dispatch and `FlatVector::GetDataMutable<T>` outside the row loop, call it from `OracleQueryFunction` (keeping `output.SetChildCardinality(rows_fetched)`), and parse `DECIMAL` directly into flat `int16_t`/`int32_t`/`int64_t`/`hugeint_t` vectors via `TryDecimalStringCast` (`duckdb/common/operator/decimal_cast_operators.hpp`) without per-row `std::string` or `Value` heap allocations[^type-conv-hdr][^type-conv][^oracle-scan].
  - Once `t04` and `t05` land, retire `SetOracleOutputValue`, temporary `Legacy*` helpers, and header-public `OracleConversionContext` (moving `OracleConversionContext` into `src/oracle_type_conversion.cpp`'s anonymous namespace) in `t09`[^type-conv-hdr][^type-conv].
- **R9 (Metadata Batch Fetch, `OracleBindData::Equals` & Scan Dead Code)**:
  - Update `OracleConnection::QueryWithStringBinds` to cap `SQLT_JSON`, `SQLT_VEC`, `SQLT_LBI`, and `SQLT_LVC` alongside `SQLT_CLOB`/`SQLT_BLOB`/`SQLT_LNG` at `65535` bytes, size `SQLT_BIN` for `2 * data_size` hex expansion and text/scalar columns via `ComputeOracleFetchBufferSize`, define `SQLT_CHR` + `SQLCS_NCHAR` with `OCIDefineArrayOfStruct`, set `OCI_ATTR_PREFETCH_MEMORY = 0`, and fetch `64` rows per `OCIStmtFetch2` using `OCI_ATTR_ROWS_FETCHED` so final partial batches are extracted before breaking on `OCI_NO_DATA`[^oracle-conn].
  - Add inline `OracleSettings::operator==` and `operator!=` in `src/include/oracle_settings.hpp` and update `OracleBindData::Equals` to compare `connection_string`, `wallet_path`, `base_query`, `query`, `direct_from_sql`, `direct_select_list_sql`, `pushdown_clauses`, `charset_forms`, and `settings`[^settings-hdr][^table-func-hdr][^oracle-scan].
  - Remove the dead `TO_CHAR` check in `OracleQueryBind`[^oracle-scan].
- **R10 (Write Path & Pushdown Fixes)**:
  - Propagate `charset_forms` on `OracleWriteBindData` and into `OracleWriteGlobalState::Sink`, setting `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = OCI_CHARSET_AL32UTF8` on `SQLT_CHR` binds targeting `NCHAR`/`NVARCHAR2`/`NCLOB`[^oracle-write-hdr][^oracle-write].
  - Add a `duck_ts.IsFinite()` guard in the `SQLT_ODT` fallback branch of `OracleWriteGlobalState::BindColumn`, lower the initial write string/binary buffer floor from `4096` to `64` bytes (growing dynamically from measured chunk `max_len`), and replace `std::ostringstream` in `FormatOracleVector` with `duckdb_fmt::memory_buffer`[^oracle-write].
  - In `src/oracle_pushdown.cpp`, emit `N'...'` string literals for `NVARCHAR2` (and `NCHAR` if ever pushdown-eligible) in `ConstantToSQL` and `TryExtractLike` (`~~`, `like_escape`, `prefix`, `suffix`, `contains`), and remove the dead `"OCI CHARACTER"` check in `CanPushdownLike`[^pushdown].
- **R11 (Catalog State Fixes & Statement-Cache Caller Migration)**:
  - In `src/storage/oracle_catalog.cpp` and `src/include/oracle_catalog_state.hpp`, run `V$INSTANCE` and `PRODUCT_COMPONENT_VERSION` in isolated `try/catch` blocks inside `DetectOracleVersionInternal` and leave `version_detected = false` when both fail transiently; store `configured_current_schema` separately so `ClearCaches` restores it; prune expired `weak_ptr` entries from `Registry` and `AliasRegistry` in `Register`; remove the dead `"oracle_current_schema"` insert from `src/oracle_settings.cpp`[^catalog-hdr][^catalog-state][^oracle-settings].
  - Migrate `src/oracle_scan.cpp` (`OCIStmtPtr` + `PrepareOCIStatement`), `src/oracle_connection.cpp` (`PrepareOCIStatement`), `src/oracle_functions.cpp` (`PrepareOCIStatement` with `OCI_STRLS_CACHE_DELETE` on DDL and rejected `SELECT`), and `src/storage/oracle_write.cpp` (`OCIStmtPtr` + `PrepareOCIStatement`), refreshing `OCI_ATTR_CALL_TIMEOUT` (including `0`) and prefetch attributes (`OCI_ATTR_PREFETCH_ROWS`, `OCI_ATTR_PREFETCH_MEMORY`) after every prepare[^oracle-scan][^oracle-conn][^oracle-funcs][^oracle-write].
  - Once all four callers migrate, retire unused `AllocateOCIStatement` and `AllocateSharedOCIStatement` from `src/include/oracle_utils.hpp`, and retire `OCIStmtPrepare` from `src/include/oracle_oci_api.hpp` and `src/oracle_oci_api.cpp` (`t08`); retire `SetOracleOutputValue`, temporary `Legacy*` shims, and header-public `OracleConversionContext` (`t09`); remove `OracleBindInternal` and unused `class OracleCatalogState;` from `src/include/oracle_table_function.hpp`, move `OracleBindInternal` into `namespace { ... }` in `src/oracle_scan.cpp`, and drop permanently dead `bind_data_ptr`, `state`, and `reject_bare_identifier` parameters plus the dead `if (state)` branch once `t07` removes `oracle_table_entry.cpp`'s call (`t10`)[^oracle-utils][^oci-api-hdr][^oci-api-cpp][^type-conv-hdr][^table-func-hdr].

### 2.2 Public Type, Signature & Integration Contracts

- **Type registry (`src/include/oracle_type_registry.hpp`)**:
  - `OracleTypeMetadata`: add `ub1 charset_form = SQLCS_IMPLICIT;`.
  - `OracleTypeDecision`: add `ub1 charset_form = SQLCS_IMPLICIT;`.
  - `OracleColumnMetadata`: add `idx_t data_length = 0; idx_t char_length = 0; ub1 charset_form = SQLCS_IMPLICIT;`.
  - `ub4 ComputeOracleFetchBufferSize(OracleTypeCategory category, bool requires_query_rewrite, idx_t data_length, idx_t char_length);`
- **Column conversion (`src/include/oracle_type_conversion.hpp`)**:
  - `void PopulateOracleOutputColumn(ClientContext &context, Vector &output_vector, idx_t row_count, const char *col_buf, ub4 element_size, const vector<sb2> &indicators, const vector<ub2> &return_lens, const LogicalType &target_type, const string &column_name, const string &oracle_type);`
  - Final header surface after `t09`: `PopulateOracleOutputColumn`, `TryParseOracleMetadataInt`, `TryParseOracleMetadataIndex`, and `ParseOracleVectorElements` (`SetOracleOutputValue` retired and `OracleConversionContext` confined to `src/oracle_type_conversion.cpp`'s anonymous namespace).
- **Settings & bind contracts (`src/include/oracle_settings.hpp`, `src/include/oracle_table_function.hpp`, `src/include/oracle_write.hpp`, `src/include/oracle_connection.hpp`, `src/include/oracle_catalog_state.hpp`)**:
  - `OracleSettings`: inline `bool operator==(const OracleSettings &other) const;` and `bool operator!=(const OracleSettings &other) const;`.
  - `OracleBindData`: add `vector<ub1> charset_forms;` copied in `Copy()` and compared in `Equals()`.
  - `src/include/oracle_table_function.hpp` final header surface after `t10`: remove `OracleBindInternal` and unused `class OracleCatalogState;` forward declaration; confine simplified 6-argument `OracleBindInternal` to `namespace { ... }` in `src/oracle_scan.cpp`.
  - `OracleWriteBindData`: add `vector<ub1> charset_forms;`.
  - `OracleWriteGlobalState`: change `stmthp` from `OCIHandlePtr<OCIStmt>` to `OCIStmtPtr` (declared after `connection`), add `idx_t call_timeout_ms = DEFAULT_ORACLE_CALL_TIMEOUT_MS` constructor parameter, and accept `const vector<ub1> &charset_forms` in `Sink`.
  - `OracleConnection`: store `idx_t call_timeout_ms = DEFAULT_ORACLE_CALL_TIMEOUT_MS;` captured in `Connect`.
  - `OracleCatalogState`: add private `string configured_current_schema;`.

### 2.3 Non-Goals & Failure Modes

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| Silent `NCHAR`/`NVARCHAR2` reset to `SQLCS_IMPLICIT` | Setting `OCI_ATTR_CHARSET_ID` before `OCI_ATTR_CHARSET_FORM` or passing `ub4*` instead of `ub1*` | Always pass `ub1` for `OCI_ATTR_CHARSET_FORM`, and always set `OCI_ATTR_CHARSET_FORM` before `OCI_ATTR_CHARSET_ID` |
| Double-scaled fetch buffers (`* 16`) or retained `4000`-byte floor | Keeping old `size * 4` / `size < 4000` logic in `OracleInitGlobal` after `ComputeOracleFetchBufferSize` returns final bytes | Store final bounded byte size in `OracleBindData::oci_sizes` and read it directly in `OracleInitGlobal` |
| `OCIStmtRelease` called on freed `errhp`/`svchp` or `OCIHandleFree` mixed with `OCIStmtPrepare2` | Wrong member teardown order or keeping `OCIHandlePtr<OCIStmt>` on `OracleWriteGlobalState` | Change `OracleWriteGlobalState::stmthp` to `OCIStmtPtr` declared after `connection`; keep `OracleScanState::stmt` declared after `conn_handle` |
| Stale cached statement timeout or prefetch attributes | Reusing a statement from OCI session cache after `SET oracle_call_timeout_ms = 0` or `SET oracle_prefetch_memory = 0` | Apply `OCI_ATTR_CALL_TIMEOUT` (including `0`), `OCI_ATTR_PREFETCH_ROWS`, and `OCI_ATTR_PREFETCH_MEMORY` (including `0`) after every `PrepareOCIStatement` |
| Final partial batch dropped in `QueryWithStringBinds` | Breaking immediately on `OCI_NO_DATA` without checking `OCI_ATTR_ROWS_FETCHED` | Query `OCI_ATTR_ROWS_FETCHED`, extract all `rows_fetched` rows, check truncation, and only then break on `OCI_NO_DATA` |
| Trailing `'\0'` corrupting live non-BLOB scans between `t02` and `t04`/`t05` | Removing trailing-`'\0'` stripping from legacy `SQLT_STR` paths before `src/oracle_scan.cpp` and `src/oracle_connection.cpp` switch to `SQLT_CHR` | Use exact `RawSlice` in `PopulateOracleOutputColumn` and `SetOracleOutputValue`'s `BLOB` branch, keep temporary `Legacy*` NUL-stripping shims for legacy `SQLT_STR` non-BLOB calls in `t02`, switch `oracle_scan.cpp` atomically in `t04` and `oracle_connection.cpp` in `t05`, then retire `SetOracleOutputValue` and `Legacy*` in `t09` |
| `DECIMAL` parse mismatch or heap churn | Casting via `Value(string).DefaultCastAs(target_type)` per row or omitting `PhysicalType::INT16`/`INT32`/`INT64`/`INT128` | Dispatch `target_type.InternalType()` once per column batch and call `TryDecimalStringCast<T>` directly into flat vector storage |
| `oracle_connection_limit = 1` deadlock in `OracleTableEntry::GetScanFunction` | Opening a nested metadata connection while holding a pooled scan handle | `GetScanFunction` performs zero scan connection checkout; `state->GetVersionInfo()` runs before `OracleInitGlobal` acquires a scan handle |

### 2.4 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Unified type/sizing registry + column-batch conversion** | Carry `charset_form` and `ComputeOracleFetchBufferSize` on `repo:src/include/oracle_type_registry.hpp::OracleTypeRegistry`, hoist vector dispatch in `repo:src/include/oracle_type_conversion.hpp::SetOracleOutputValue` via `PopulateOracleOutputColumn`, and build `OracleBindData` directly in `repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction` | High — sizing, charset policy, and conversion live in two cohesive modules | High — scan, metadata, write, and attached table paths consume one shared contract with separate files per task | `2` core seams (registry + conversion) | Chosen: eliminates duplicated buffer math, saves one Oracle RTT per attached table scan, removes per-row allocations, and keeps `FP-OCI-01`..`FP-OCI-05` intact |
| **Option 2: Inline sizing and `SQLCS_NCHAR` detection per caller** | Repeat `char_len * 4` math and string-name checks separately inside `repo:src/oracle_scan.cpp::OracleInitGlobal`, `repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds`, `repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction`, and `repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink` | Low — duplicates rules across four call sites | Low — drift risk whenever a datatype or `ub2` cap rule changes | `4` independent adapters | Rejected: prone to inconsistent buffer floors (as already seen between `4000` and `4096`) and misses `SQLT_AFC`/`SQLT_CLOB` `NCHAR` variants on `oracle_query` |
| **Option 3: Retain `OCI_DESCRIBE_ONLY` on attached tables and keep `SetOracleOutputValue` per row** | Keep `OracleTableEntry::GetScanFunction` calling `OracleBindInternal` and keep per-row `switch` + `Value::DefaultCastAs` in `repo:src/oracle_type_conversion.cpp::SetOracleOutputValue` | Low — patches only `RawSlice` and `SQLCS_NCHAR` flags | Medium — smaller diff but leaves every attached query paying an extra network RTT and every `DECIMAL` row allocating heap memory | `2` shallow patches | Rejected: leaves the verified hot-path CPU, memory, and network bottlenecks unfixed |

## 3. Documentation & OKF Knowledge Plan

- `[0/0 files documented]` No documentation or OKF knowledge files are modified in this chapter; Chapter 3 (`tests-ci-docs-and-knowledge`) updates `docs/COMPATIBILITY.md`, `.agents/bundles/knowledge/**`, and `.agents/skills/review-duckdb-extension/references/false-positive-suppressions.md` after runtime verification passes.

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Owning Task | Verification Strategy | Canonical Test / Check |
| --- | --- | --- | --- |
| R6, R7 (registry charset propagation & fetch buffer sizing) | `scan-write-pushdown-and-catalog:t01` | `regression_tdd` | `make release && make lint && make test-unit` |
| R8 (binary `BLOB` preservation, hoisted dispatch & direct `DECIMAL`) | `scan-write-pushdown-and-catalog:t02` | `regression_tdd` | `make release && make lint && make test-unit` |
| R11 (catalog version fallback, `current_schema` persistence, registry pruning, dead attach key) | `scan-write-pushdown-and-catalog:t03` | `regression_tdd` | `make release && make lint && make test-unit` |
| R6, R7, R8, R9, R11 (scan defines, compact sizing, hoisted dispatch, `Equals`, dead `TO_CHAR`, `PrepareOCIStatement`) | `scan-write-pushdown-and-catalog:t04` | `regression_tdd` | `make release && make lint && make test-unit` |
| R6, R9, R11 (metadata 64-row batch fetch, `SQLT_CHR`/`SQLCS_NCHAR`, JSON/VECTOR caps, `oracle_execute` `PrepareOCIStatement`) | `scan-write-pushdown-and-catalog:t05` | `regression_tdd` | `make release && make lint && make test-unit` |
| R6, R10, R11 (write `SQLCS_NCHAR`, `SQLT_ODT` `IsFinite`, 64B floor, `duckdb_fmt` vector, `PrepareOCIStatement`, `NVARCHAR2` `N'...'` pushdown) | `scan-write-pushdown-and-catalog:t06` | `regression_tdd` | `make release && make lint && make test-unit` |
| R6, R7 (attached table column metadata persistence & zero-RTT `GetScanFunction`) | `scan-write-pushdown-and-catalog:t07` | `characterization` | `make release && make lint && make test-unit` |
| R11 (retire `AllocateOCIStatement`, `AllocateSharedOCIStatement`, `OCIStmtPrepare`) | `scan-write-pushdown-and-catalog:t08` | `characterization` | `make release && make lint && make test-unit` |
| R8, R11 (retire `SetOracleOutputValue`, temporary `Legacy*` shims, and header-public `OracleConversionContext`) | `scan-write-pushdown-and-catalog:t09` | `characterization` | `make release && make lint && make test-unit` |
| R11 (internalize `OracleBindInternal` into `oracle_scan.cpp` and drop dead parameters) | `scan-write-pushdown-and-catalog:t10` | `characterization` | `make release && make lint && make test-unit` |

## 5. Implementation Plan

### Step 1: Registry, Conversion & Catalog Foundations (parallel, separate files)

- [x] [015fc9f] t01 — Propagate NCHAR charset form and unify fetch buffer sizing in OracleTypeRegistry (tasks/t01-type-registry-nchar-and-buffer-sizing.md)
- [x] [015fc9f] t02 — Fix trailing-0x00 BLOB truncation, hoist column dispatch, and parse DECIMAL directly (tasks/t02-binary-blob-preservation-and-hoisted-conversion.md)
- [x] [015fc9f] t03 — Fix catalog version fallback, ATTACH current_schema persistence, registry pruning, and dead attach key (tasks/t03-catalog-version-fallback-and-schema-persistence.md)

### Step 2: Scan, Metadata, Execute, Write & Pushdown Callers (parallel after Step 1, separate files)

- [x] [015fc9f] t04 — Migrate scan path to SQLT_CHR, SQLCS_NCHAR, compact sizing, hoisted dispatch, full Equals, and PrepareOCIStatement (tasks/t04-scan-utf8-nchar-dispatch-and-stmt-cache.md)
- [x] [015fc9f] t05 — Batch-fetch metadata rows with SQLT_CHR/SQLCS_NCHAR and migrate metadata and oracle_execute to PrepareOCIStatement (tasks/t05-metadata-batch-fetch-and-execute-stmt-cache.md)
- [x] [015fc9f] t06 — Fix write NCHAR binds, SQLT_ODT IsFinite, 64B floor, duckdb_fmt vector formatting, and NVARCHAR2 pushdown literals (tasks/t06-write-nchar-tuning-and-pushdown-literals.md)

### Step 3: Zero-RTT Table Bind & Legacy Symbol Retirement (parallel after Step 2, separate files)

- [x] [015fc9f] t07 — Persist column sizing and charset metadata for zero-RTT OracleTableEntry::GetScanFunction bind (tasks/t07-attached-table-zero-rtt-bind.md)
- [x] [015fc9f] t08 — Retire legacy AllocateOCIStatement, AllocateSharedOCIStatement, and OCIStmtPrepare symbols (tasks/t08-retire-legacy-oci-statement-helpers.md)
- [x] [015fc9f] t09 — Retire SetOracleOutputValue, temporary SQLT_STR shims, and header-public OracleConversionContext (tasks/t09-retire-legacy-set-oracle-output-value.md)

### Step 4: Scan Bind Helper Internalization (after `t07`)

- [x] [015fc9f] t10 — Internalize OracleBindInternal in oracle_scan.cpp and drop dead parameters (tasks/t10-internalize-oracle-bind-internal.md)

- **Chapter Recovery Checkpoint**: `make release && make lint && make test-unit`

## 6. Current State & Remaining Plan Snapshot

- Chapter state: `planned` (`status: stable`, `planning_status: complete`, `planning_quality: standard`)
- Depends on chapters: `oci-utf8-pooling-and-lifecycle`
- Current task: `"scan-write-pushdown-and-catalog:t01"`
- Completed tasks: `0/10`
- Last reviewed commit: `null`
- Next step: Begin Step 1 (`t01`, `t02`, `t03` in parallel) once Chapter 1 (`oci-utf8-pooling-and-lifecycle`) completes its checkpoint.
