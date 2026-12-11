---
type: Gotcha
title: Oracle OCI Edge Cases, Compatibility & Pitfalls
description: Verified edge cases in Oracle Call Interface development, Instant Client quirks, data type precision traps, and timeout behaviors.
x-scope: gotcha
x-domain: oracle
status: stable
tags: [oracle, oci, gotchas, ora-24315, libaio, data-loss]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T05:25:00Z
    commit: 293c117
sources:
  - id: oci-utils
    resource: repo:src/include/oracle_utils.hpp::CheckOCIOptionalAttributeORA24315
    title: ORA-24315 timeout attribute compatibility filter on OCI 23.x
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleQueryFunction
    title: 65535-byte ub2 fetch buffer cap, indicator truncation check, and SetChildCardinality
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction
    title: Zero-RTT attached table scan bind resolving GetVersionInfo before scan handle checkout
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveMetadata
    title: Unconstrained NUMBER mapping to LogicalType::DOUBLE
  - id: buf-size
    resource: repo:src/oracle_type_registry.cpp::ComputeOracleFetchBufferSize
    title: Bounded SQLT_CHR and SQLT_BIN fetch buffer sizing
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::ParseTimestamp
    title: Timezone offset parsing for TIMESTAMP WITH [LOCAL] TIME ZONE
  - id: oracle-settings
    resource: repo:src/oracle_connection_resolver.cpp::GetOracleSettings
    title: Per-ATTACH attach_overridden_keys preservation vs SettingScope::LOCAL
  - id: oracle-pushdown
    resource: repo:src/oracle_pushdown.cpp::ConstantToSQL
    title: Empty string literal NULL guard in Oracle filter pushdown
---

# Oracle OCI Edge Cases, Compatibility & Pitfalls

<!-- truth: start -->
- Wrap `OCI_ATTR_CALL_TIMEOUT` attribute calls in `CheckOCIOptionalAttributeORA24315` (`src/include/oracle_utils.hpp`) because OCI 23.x Instant Client can reject timeout attributes with `ORA-24315`[^oci-utils].
- Check `ind == -2 || ind > 0` across all fetched rows and columns before checking `status == OCI_SUCCESS_WITH_INFO`, and on `OCI_SUCCESS_WITH_INFO` only fail when `OCIErrorCodeMatches(errhp, 1406)` (`ORA-01406`) so benign `ORA-24347` warnings are ignored[^oracle-scan].
- Preserve per-`ATTACH` option overrides in `OracleSettings::attach_overridden_keys` unless `lookup.GetScope() == SettingScope::LOCAL` (`src/oracle_connection_resolver.cpp`), because `DBConfig::AddExtensionOption` populates `SettingScope::GLOBAL` defaults[^oracle-settings].
- Attached table scans use zero-RTT `OracleTableEntry::GetScanFunction` (`src/storage/oracle_table_entry.cpp`), calling `state->GetVersionInfo()` before `OracleInitGlobal` checks out a scan handle, and file-local `OracleBindInternal` (`src/oracle_scan.cpp`) resolves `GetVersionInfo()` before acquiring `conn_handle`; preserving `version_detected` in `ClearCaches()` prevents `oracle_connection_limit = 1` deadlocks[^table-entry][^oracle-scan].
<!-- truth: end -->

## 1. ORA-24315 on OCI 23.x Instant Client

When setting call timeouts on server pre-attach or statement handles[^oci-utils]:
```cpp
OCIAttrSet(stmt.get(), OCI_HTYPE_STMT, &call_timeout_ms, 0, OCI_ATTR_CALL_TIMEOUT, errhp);
```
On Oracle 23.x (23ai) Instant Client, calling `OCIAttrSet` with `OCI_ATTR_CALL_TIMEOUT` can return `ORA-24315: attribute type invalid` depending on the connection state.

**Resolution (`src/include/oracle_utils.hpp`)**[^oci-utils]:
```cpp
inline void CheckOCIOptionalAttributeORA24315(sword status, OCIError *errhp, const std::string &msg) {
    if (status == OCI_SUCCESS || status == OCI_SUCCESS_WITH_INFO) {
        return;
    }
    if (OCIErrorCodeMatches(errhp, 24315)) {
        return;
    }
    CheckOCIError(status, errhp, msg);
}
```

## 2. Linux OS Dependency: `libaio.so.1`

Oracle Instant Client relies on Linux kernel asynchronous I/O (`libaio`).
- On Ubuntu 20.04/22.04 and Debian 11/12, installing `libaio1` provides `/usr/lib/x86_64-linux-gnu/libaio.so.1`.
- On Ubuntu 24.04 (Noble Numbat) and newer Debian derivatives, the 64-bit time transition renamed the package to `libaio1t64`, providing `/usr/lib/x86_64-linux-gnu/libaio.so.1t64`.
- **Resolution**: `Makefile`'s `ensure_libaio` macro detects `libaio.so.1t64` and symlinks it to `libaio.so.1`.

## 3. 64 KB (`65535`-Byte) Fetch Buffers & Indicator Truncation vs `ORA-24347`

In `src/oracle_scan.cpp`, `src/oracle_type_registry.cpp`, and `src/storage/oracle_table_entry.cpp`[^oracle-scan][^buf-size]:
- `ComputeOracleFetchBufferSize` sizes `SQLT_CHR` and `SQLT_BIN` fetch buffers: `64` bytes for scalar non-strings (`NUMERIC`, `FLOATING`, `TEMPORAL`, `TIMESTAMP_TZ`, `TIMESTAMP_LTZ`, `INTERVAL`), `MaxValue(data_length, 64)` for `RAW`/`ROW_ID`, UTF-8-scaled `MaxValue(char_length * 4, data_length)` (with `64`-byte floor and `4000`-byte fallback) for `STANDARD` `VARCHAR2`/`CHAR`/`NVARCHAR2`/`NCHAR`, and the maximum `ub2` define capacity (`65535` bytes, `FP-OCI-02`) for `CLOB`, `NCLOB`, `BLOB`, `JSON`, `XMLTYPE`, `SDO_UTIL.TO_WKTGEOMETRY(col)`, and `VECTOR_SERIALIZE(col RETURNING CLOB)`.
- During `OCIStmtFetch2`, `OracleQueryFunction` inspects `ind == -2 || ind > 0` across all fetched rows and columns *before* checking `status == OCI_SUCCESS_WITH_INFO`, and on `OCI_SUCCESS_WITH_INFO` only raises a truncation error if `OCIErrorCodeMatches(errhp, 1406)` (`ORA-01406`), ignoring benign `ORA-24347` warnings (NULL column in an aggregate function)[^oracle-scan].

## 4. Unconstrained NUMBER Mapping & Floating-Point Write Precision

Oracle tables and expressions frequently declare numeric columns without precision or scale constraints (`col NUMBER` where `has_precision == false` and `has_scale == false`), or use `FLOAT(p)` (`scale == -127` in `ALL_TAB_COLUMNS` and OCI describe)[^type-reg]:
- `OracleTypeRegistry::NumberLogicalType` maps `NUMBER(*, s)` (`s <= 38`) to `DECIMAL(38, s)`, negative-scale `NUMBER(p, -s)` (`p + s <= 38`) to `DECIMAL(p + s, 0)`, and overscaled `NUMBER(p, s > p)` (`s <= 38`) to `DECIMAL(s, s)`.
- Unconstrained `NUMBER` (and out-of-range variants) resolve to `settings.number_as` (`oracle_number_as`, defaulting to `LogicalType::DOUBLE`), while file-local `OracleBindInternal` sets `has_scale = false` whenever `OCI_ATTR_PRECISION == 0` so computed `oracle_query` expressions respect `oracle_number_as`, and `ResolveOciDescribe` keeps `SQLT_NUM`/`SQLT_VNU` with `scale == -127` as `DOUBLE` (`OCI FLOAT`).
- Mapping `NUMBER` to `'VARCHAR'` disables predicate pushdown (`pushdown_eligible = false`).
- On `INSERT INTO`, `OracleTypeRegistry::ResolveWrite` binds `FLOAT`/`DOUBLE` inputs as shortest round-trip decimal text (`SQLT_CHR` via `duckdb_fmt::format`) when targeting non-binary Oracle columns (`NUMBER`, `FLOAT`), rejecting `NaN`/`Infinity` while preserving `SQLT_BDOUBLE` for `BINARY_FLOAT`/`BINARY_DOUBLE`.

## 5. Timezone Handling on TSTZ / LTZ

When fetching or writing `TIMESTAMP WITH TIME ZONE` or `TIMESTAMP WITH LOCAL TIME ZONE` columns as `SQLT_CHR`[^type-conv]:
- `OracleConnectionManager::CreateConnection` configures `TIME_ZONE = '+00:00'`, `NLS_TIMESTAMP_TZ_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FFTZH:TZM'` (no space before `TZH:TZM`, required so DuckDB parses numeric offsets instead of treating them as named zones), and `NLS_NUMERIC_CHARACTERS = '.,'` in `ALTER SESSION SET`.
- `ParseTimestamp` (`src/oracle_type_conversion.cpp`) calls `Timestamp::TryConvertTimestamp(slice.ptr, slice.len, result, true)` (`use_offset = true`) so UTC and numeric-offset timestamps normalize into UTC microseconds for DuckDB's `LogicalType::TIMESTAMP`, while session `TIME_ZONE = '+00:00'` ensures `TIMESTAMP WITH LOCAL TIME ZONE` and write-back `TO_TIMESTAMP` inserts preserve UTC instants independently of the client OS timezone[^type-conv].

## 6. Configurable Call Timeout (`oracle_call_timeout_ms`)

`oracle_scan.cpp`, `oracle_functions.cpp`, and `oracle_connection_manager.cpp` configure `OCI_ATTR_CALL_TIMEOUT` from `oracle_call_timeout_ms` (default `30000` ms, validated between `0` and `3600000` ms)[^oracle-scan]:
- Long-running analytical scans taking more than 30 seconds per round-trip without returning rows time out with `ORA-01013: user requested cancel of current operation`.
- Increase `SET oracle_call_timeout_ms = 600000;` (or `0` to disable), tune `oracle_prefetch_rows`, or apply predicate pushdown for heavy queries.

## 7. Per-`ATTACH` Options vs `DBConfig::AddExtensionOption`

In DuckDB (`v1.5.x` and `v2.0.0`), `DBConfig::AddExtensionOption` inserts default values directly into `db_config.user_settings`, causing `ClientContext::TryGetCurrentSetting` to return a `SettingScope::GLOBAL` match even when the user never ran `SET oracle_*`[^oracle-settings].
- **Resolution (`src/oracle_settings.cpp`, `src/oracle_connection_resolver.cpp`, `src/storage/oracle_storage_extension.cpp`)**: `OracleAttach` initializes `state->settings` from `GetOracleSettings(context, nullptr)` before calling `state->ApplyOptions(attach_options)` so explicit `ATTACH` options override prior session `SET` values, `ApplyAttachOptions` records overridden keys in `OracleSettings::attach_overridden_keys`, and runtime `GetOracleSettings` preserves `state->settings` for keys in `attach_overridden_keys` unless `lookup.GetScope() == SettingScope::LOCAL`[^oracle-settings].

## 8. Oracle Empty String (`''`) NULL Semantics in Filter Pushdown

Oracle treats empty `VARCHAR2` literals (`''`) as `NULL`, so `WHERE col = ''` and `WHERE col <> ''` always evaluate to `UNKNOWN` in Oracle (returning 0 rows), whereas DuckDB evaluates `''` as a non-null zero-length string[^oracle-pushdown].
- **Resolution (`src/oracle_pushdown.cpp`)**: `ConstantToSQL` and `TryExtractLike` / `TryExtractPrefix` / `TryExtractSuffix` / `TryExtractContains` refuse to push down empty string literals (`str_val.empty()`), leaving empty-string predicates for DuckDB's local filter executor[^oracle-pushdown].

## 9. DuckDB 2.0 Vector Size Synchronization (`SetChildCardinality` vs `SetCardinalityUnsafe`)

In DuckDB `v2.0.0`, each `VectorBuffer` tracks its own element count (`vector.size()`). Vectorized operators such as `VectorOperations::IsNull` and `VectorOperations::IsNotNull` read `auto count = input.size();` rather than `DataChunk::size()`[^oracle-scan].
- **Resolution (`src/oracle_scan.cpp`, `src/storage/oracle_insert.cpp`)**: Always call `output.SetChildCardinality(rows_fetched)` (and `output.SetChildCardinality(0)` on empty/finished chunks) so `FlatVector::SetSize(v, rows_fetched)` is synchronized across all output vectors[^oracle-scan].

## 10. Single-Connection Pool (`oracle_connection_limit = 1`) & `GetVersionInfo()` Ordering

Resolving `state->GetVersionInfo()` opens a short-lived metadata connection when `version_detected` is false[^table-entry].
- **Pitfall**: Calling `state->GetVersionInfo()` *after* checking out `conn_handle` from `OracleConnectionManager` deadlocks when `oracle_connection_limit = 1`, and resetting `version_detected = false` inside `OracleCatalogState::ClearCaches()` re-triggers that deadlock after `oracle_clear_cache()`.
- **Resolution (`src/storage/oracle_table_entry.cpp`, `src/oracle_scan.cpp`, `src/storage/oracle_catalog.cpp`)**: Attached catalog tables use zero-RTT `OracleTableEntry::GetScanFunction`, which builds `OracleBindData` from cached `OracleColumnMetadata` and calls `state->GetVersionInfo()` before `OracleInitGlobal` ever checks out a scan handle; standalone `oracle_scan` and `oracle_query` calls resolve `resolved.catalog_state->GetVersionInfo()` inside file-local `OracleBindInternal` before acquiring `conn_handle`, and `ClearCaches()` preserves `version_detected`[^table-entry][^oracle-scan].
