---
type: Task
id: "zero-rtt-pool-catalog-and-binary-scans:t06"
chapter_id: zero-rtt-pool-catalog-and-binary-scans
title: "Wire InitializeMetadata, bulk schema CreateBulk scan, zero-RTT NOT NULL GetStatistics, and oci_types scan bind propagation"
description: "Route OracleCatalog::Initialize through InitializeMetadata(), add OracleTableEntry::CreateBulk for one-query schema scanning in OracleSchemaEntry::Scan(), optimize single-table LoadColumns with user_* and exact uppercase predicates, expose GetColumnMetadata() and zero-RTT NOT NULL BaseStatistics in GetStatistics(), and propagate oci_types in GetScanFunction()."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on:
  - "zero-rtt-pool-catalog-and-binary-scans:t03"
  - "zero-rtt-pool-catalog-and-binary-scans:t04"
read_set:
  - "src/include/oracle_table_entry.hpp:10-43"
  - "src/storage/oracle_table_entry.cpp:18-245"
  - "src/storage/oracle_table_entry.cpp:275-331"
  - "src/storage/oracle_schema_entry.cpp:45-95"
  - "src/storage/oracle_schema_entry.cpp:280-292"
  - "src/include/oracle_catalog_state.hpp:40-98"
  - "src/storage/oracle_catalog.cpp:60-72"
  - "src/storage/oracle_catalog.cpp:183-196"
  - "duckdb/src/include/duckdb/storage/statistics/base_statistics.hpp:82-135"
files:
  - src/include/oracle_table_entry.hpp
  - src/storage/oracle_table_entry.cpp
  - src/storage/oracle_schema_entry.cpp
  - src/include/oracle_catalog_state.hpp
  - src/storage/oracle_catalog.cpp
tests: []
estimated_loc: 245
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
created_at: 2026-12-11T01:56:26Z
commit: d90772d
tags: [oracle, catalog, metadata, statistics, bulk-scan]
sources:
  - id: table-entry-hdr
    resource: repo:src/include/oracle_table_entry.hpp::OracleTableEntry
    title: "Attached table catalog entry header"
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetStatistics
    title: "Attached table column loading, scan binding, and statistics"
  - id: schema-entry
    resource: repo:src/storage/oracle_schema_entry.cpp::OracleSchemaEntry::Scan
    title: "Schema table enumeration and catalog initialization"
  - id: sibling-spec
    resource: repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md
    title: "Prerequisite specification establishing zero-RTT OracleTableEntry::GetScanFunction"
completed_at: 2026-12-11T16:35:39Z
---

# Wire InitializeMetadata, bulk schema CreateBulk scan, zero-RTT NOT NULL GetStatistics, and oci_types scan bind propagation

## Objective & Scope Boundary

Collapse `ATTACH` and `SHOW TABLES` metadata RTTs while exposing zero-RTT statistics and OCI wire types for attached tables[^table-entry-hdr][^table-entry][^schema-entry]. Switch `OracleCatalog::Initialize()` to `state->InitializeMetadata()`, add `OracleTableEntry::CreateBulk(...)` for single-connection schema scanning in `OracleSchemaEntry::Scan()`, and apply `user_*` and exact uppercase predicates to single-table loads. Expose `GetColumnMetadata()`, implement zero-RTT `NOT NULL` `BaseStatistics` in `GetStatistics()`, and populate `oracle_bind->oci_types` in `GetScanFunction()`.

Out of scope:
- Do not re-implement zero-RTT `OracleTableEntry::GetScanFunction()` (`OracleBindInternal` removal already landed by `encoding-reliability-and-cleanup`; extend it with `oci_types`)[^sibling-spec].
- Do not modify `OracleCatalog::PlanInsert()` (Chapter 2 consumes `GetColumnMetadata()` there).
- Do not modify `src/oracle_scan.cpp` (owned by `t09`).

## Bounded Read Manifest

- `"src/include/oracle_table_entry.hpp:10-43"` — `OracleTableEntry` public methods and private members.
- `"src/storage/oracle_table_entry.cpp:18-245"` — `LoadSpatialSRIDs`, `LoadVectorColumnTypes`, `LoadColumns`, and `OracleTableEntry::Create`.
- `"src/storage/oracle_table_entry.cpp:275-331"` — `OracleTableEntry::GetScanFunction`, `GetStorageInfo`, and `GetStatistics`.
- `"src/storage/oracle_schema_entry.cpp:45-95"` — `OracleSchemaEntry::Scan` and `LookupEntry`.
- `"src/storage/oracle_schema_entry.cpp:280-292"` — `OracleCatalog::Initialize`.
- `"duckdb/src/include/duckdb/storage/statistics/base_statistics.hpp:82-135"` — `BaseStatistics::CreateUnknown`, `Set(StatsInfo::CANNOT_HAVE_NULL_VALUES)`, and `ToUnique()`.

## Symbol & Signature Contracts

1. **`src/include/oracle_table_entry.hpp`**:
   - Add `#include "duckdb/common/case_insensitive_map.hpp"` if needed for `case_insensitive_set_t`.
   - On `OracleTableEntry` (maintaining `public:` -> `private:` layout per `cpp-code`), add:
     ```cpp
     const vector<OracleColumnMetadata> &GetColumnMetadata() const {
         return column_metadata;
     }

     static vector<unique_ptr<OracleTableEntry>> CreateBulk(Catalog &catalog, SchemaCatalogEntry &schema,
                                                            const string &oracle_schema,
                                                            const vector<string> &object_names,
                                                            shared_ptr<OracleCatalogState> state,
                                                            case_insensitive_set_t &unresolvable_entries);
     ```
2. **`src/storage/oracle_table_entry.cpp`**:
   - Include `"oracle_table_entry.hpp"` first and add `#include "duckdb/storage/statistics/base_statistics.hpp"` plus `#include <unordered_set>`.
   - Confine all file-private helpers inside `namespace { ... }` per `cpp-code`:
     - `bool IsUppercaseIdentifier(const string &ident)` (`!ident.empty() && StringUtil::Upper(ident) == ident`).
     - Update `LoadSpatialSRIDs(OracleConnection &conn, OracleCatalogState &state, const string &schema, const string &table)` and `LoadVectorColumnTypes(OracleConnection &conn, OracleCatalogState &state, const string &schema, const string &table)` to reuse `conn`, query `USER_SDO_GEOM_METADATA` / `user_vec_columns` when `state.IsSessionUserOwner(schema)`, and emit exact uppercase `=` predicates when `schema`/`table` are uppercase.
     - Add schema-wide bulk helpers `LoadSchemaSpatialSRIDs(OracleConnection &conn, OracleCatalogState &state, const string &schema)` returning `unordered_map<string, unordered_map<string, idx_t>>` (`upper_table -> (upper_col -> srid)`) and `LoadSchemaVectorColumnTypes(OracleConnection &conn, OracleCatalogState &state, const string &schema)` returning `unordered_map<string, unordered_map<string, string>>` (`upper_table -> (upper_col -> vec_spec)`), both using `USER_*` views when `state.IsSessionUserOwner(schema)` and exact `owner = :1` when uppercase.
     - Factor shared row-to-column builder `BuildTableColumnsFromRows(const OracleSettings &settings, const string &owner, const string &table, const vector<const vector<string> *> &table_rows, const unordered_map<string, idx_t> *srid_map, const unordered_map<string, string> *vec_map, vector<ColumnDefinition> &columns, vector<OracleColumnMetadata> &metadata, vector<idx_t> &not_null_columns, optional_idx &out_estimated_rows)`:
       - Preserves `meta.data_length`, `meta.char_length`, and `meta.charset_form` from `encoding-reliability-and-cleanup`.
       - Also sets `meta.oci_type = decision.oci_type;` and `meta.nullable = (row[nullable_idx] != "N");`. Use a clean column-offset helper across the 12-column `all_tab_columns` row (`[owner, table_name, column_name, ..., num_rows]`) and 11-column `user_tab_columns` row (`[table_name, column_name, ..., num_rows]`, passing `owner = state.GetSessionUser()`) so parsing logic is not duplicated.
     - Update `LoadColumns(...)` to open ONE `OracleConnection` and reuse it for conditional spatial and vector queries, delegating column building to `BuildTableColumnsFromRows`. Use `user_tab_columns LEFT JOIN user_tables` when `state.IsSessionUserOwner(schema)` (with exact `c.table_name = :1` for uppercase `table`, else `(c.table_name = :1 OR c.table_name = UPPER(:2))` and exact-match-first `ORDER BY CASE`), and emit exact `=` predicates for uppercase `schema`/`table` on `all_tab_columns LEFT JOIN all_tables`.
     - Add shared `MakeTableEntry(...)` helper building `CreateTableInfo` (with `NotNullConstraint`s) and returning `make_uniq<OracleTableEntry>(...)`.
   - Implement `OracleTableEntry::CreateBulk(...)`:
     - If `object_names.empty()`, return `{}`.
     - Build `unordered_set<string> requested(object_names.begin(), object_names.end())`.
     - Open ONE `OracleConnection conn; conn.Connect(state->connection_string, state->wallet_path, state->settings);`.
     - Run ONE bulk query on `conn`:
       - When `state->IsSessionUserOwner(oracle_schema)`: query `user_tab_columns c LEFT JOIN user_tables t ON t.table_name = c.table_name ORDER BY c.table_name, c.column_id`.
       - Else: query `all_tab_columns c LEFT JOIN all_tables t ON t.owner = c.owner AND t.table_name = c.table_name` with `WHERE c.owner = :1` when `IsUppercaseIdentifier(oracle_schema)` (else `(c.owner = :1 OR c.owner = UPPER(:2))`), `ORDER BY c.owner, c.table_name, c.column_id`.
     - Group rows matching `requested.count(table_name) > 0` by `(owner, table_name)` (keeping only the preferred matching owner if `!IsSessionUserOwner` and mixed-case), while tracking `has_any_spatial` and `has_any_vector`.
     - Conditionally execute `LoadSchemaSpatialSRIDs` only if `has_any_spatial` and `LoadSchemaVectorColumnTypes` only if `has_any_vector` on the SAME `conn`.
     - For each grouped table, call `BuildTableColumnsFromRows` inside `try/catch (const Exception &)`: on success push `MakeTableEntry(...)` to `created`; on exception (for example unsupported column type such as `BFILE`), insert `table_name` into `unresolvable_entries` so `OracleSchemaEntry::Scan()` does not retry it individually.
   - In `OracleTableEntry::GetScanFunction(...)` (extending `encoding-reliability-and-cleanup`'s zero-RTT implementation):
     - Reserve and populate `oracle_bind->oci_types` alongside `oracle_type_names`, `pushdown_eligible`, `oci_sizes`, and `charset_forms`:
       - When `i < column_metadata.size()`: push `rewrites ? SQLT_CLOB : meta.oci_type`.
       - Defensive fallback (`i >= column_metadata.size()`): push `SQLT_CHR`.
     - Add a file-private callback `OracleTableScanStatistics(ClientContext &context, const FunctionData *bind_data, column_t column_index)` inside `namespace { ... }` that returns `nullptr` when `!bind_data`, casts `bind_data` to `const OracleBindData &`, and delegates to `oracle_bind.table_entry.get_mutable()->GetStatistics(context, column_index)` after checking `oracle_bind.table_entry != nullptr` (`optional_ptr<T>::operator->() const` returns `const T *`, so `get_mutable()` is required). Wire `tf.statistics = OracleTableScanStatistics;` on the returned `TableFunction` so DuckDB's `StatisticsPropagator` (`duckdb/src/optimizer/statistics/operator/propagate_get.cpp:172-184`, which invokes `get.function.statistics` rather than `TableCatalogEntry::GetStatistics` directly) consumes `NOT NULL` column statistics.
   - Implement zero-RTT `OracleTableEntry::GetStatistics(ClientContext &, column_t column_id)`:
     ```cpp
     unique_ptr<BaseStatistics> OracleTableEntry::GetStatistics(ClientContext &, column_t column_id) {
         if (column_id == COLUMN_IDENTIFIER_ROW_ID || column_id >= column_metadata.size()) {
             return nullptr;
         }
         const auto &meta = column_metadata[column_id];
         if (meta.nullable) {
             return nullptr;
         }
         auto stats = BaseStatistics::CreateUnknown(meta.decision.duckdb_type);
         stats.Set(StatsInfo::CANNOT_HAVE_NULL_VALUES);
         return stats.ToUnique();
     }
     ```
3. **`src/storage/oracle_schema_entry.cpp`**:
   - In `OracleCatalog::Initialize(bool load_builtin)`:
     - Replace `state->Connect(); state->DetectCurrentSchema(); state->DetectOracleVersion();` with `state->InitializeMetadata();`.
   - In `OracleSchemaEntry::Scan(CatalogType type, const std::function<void(CatalogEntry &)> &callback)`:
     - Inside `if (!tables_enumerated)`:
       - Collect `vector<string> missing_names;` from `object_names` skipping names already in `tables` or `unresolvable_entries`.
       - Call `auto bulk_entries = OracleTableEntry::CreateBulk(catalog, *this, oracle_schema, missing_names, state, unresolvable_entries);` wrapped in `try/catch (const Exception &)` (if bulk query fails for any permission/dictionary reason, fall through to per-table `LoadTableEntryLocked`).
       - Move each entry from `bulk_entries` into `tables[entry->name.GetIdentifierName()]`.
       - Loop remaining `obj_name` in `missing_names`: if still absent from `tables` and `unresolvable_entries` (for example cross-schema `SYNONYM`s), call `LoadTableEntryLocked(obj_name)` and mark `unresolvable_entries` on `nullptr` or exception identically to before.
       - Preserve `SyncCacheGenerationLocked()`, `tables_enumerated = true;`, and sorted callback output.
4. **`src/include/oracle_catalog_state.hpp` and `src/storage/oracle_catalog.cpp`**:
   - Now that `OracleCatalog::Initialize` calls `state->InitializeMetadata()`, retire the zero-caller `OracleCatalogState::Connect()` and `OracleCatalogState::DetectOracleVersion()` methods (retaining `DetectCurrentSchema()` for `OracleCatalog::GetDefaultSchema()` at `src/storage/oracle_schema_entry.cpp:322` and `DetectOracleVersionInternal()` for `GetVersionInfo()`).

## Edge Cases & Error Semantics

- **Cross-schema synonyms in `SHOW TABLES`**: `SYNONYM` entries returned by `ListObjects` do not appear in `user_tab_columns` / `all_tab_columns`, so `CreateBulk` leaves them out of `tables` and `unresolvable_entries`, and the fallback loop resolves them via `LoadTableEntryLocked` -> `ResolveSynonym`.
- **Unsupported column types in one table**: A table containing `BFILE` or a custom Oracle object throws inside `ValidateSupported` during `CreateBulk`, gets recorded in `unresolvable_entries`, and never aborts enumeration of other valid tables in the schema.
- **`BaseStatistics` correctness**: `BaseStatistics::CreateUnknown(type)` initializes `has_null = true` and `has_no_null = true`; calling `stats.Set(StatsInfo::CANNOT_HAVE_NULL_VALUES)` clears `has_null = false` while leaving numeric/string bounds unknown, so DuckDB can safely prune redundant `IS NOT NULL` checks without assuming false min/max ranges.
- **`COLUMN_IDENTIFIER_ROW_ID`**: Guarding `column_id == COLUMN_IDENTIFIER_ROW_ID || column_id >= column_metadata.size()` prevents out-of-bounds vector indexing when DuckDB requests virtual row-id statistics.
- **Definition order**: Define `OracleTableEntry` methods in `src/storage/oracle_table_entry.cpp` matching declaration order in `src/include/oracle_table_entry.hpp` per `cpp-code`.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean C++17 compile, `clang-format` and `clang-tidy` exit `0` |
| Offline attach & schema tests | `./build/release/test/unittest "test/unit_tests/test_attach_and_scan.test"` and `make test-unit` | All unit tests pass without Instant Client installed |
| Live `ATTACH`, `SHOW TABLES`, synonyms & `GetStatistics` | `test/integration_tests/oracle/{metadata,schema_resolution,type_conversion}.test` (at chapter checkpoint) | Bulk `SHOW TABLES` enumerates all tables and synonyms, `NOT NULL` columns return `CANNOT_HAVE_NULL_VALUES` stats with zero RTTs, and attached scans receive populated `oci_types` |

## Verification

```bash
clang-format --dry-run --Werror src/include/oracle_table_entry.hpp src/storage/oracle_table_entry.cpp src/storage/oracle_schema_entry.cpp src/include/oracle_catalog_state.hpp src/storage/oracle_catalog.cpp
make release
make lint
./build/release/test/unittest "test/unit_tests/test_attach_and_scan.test"
make test-unit
```

## Acceptance Criteria

- [ ] Maps to R4: `OracleCatalog::Initialize()` calls `state->InitializeMetadata()` (one connection for `ATTACH`) and unused `OracleCatalogState::Connect()` / `DetectOracleVersion()` are removed.
- [ ] `OracleSchemaEntry::Scan()` bulk-loads schema table columns via `OracleTableEntry::CreateBulk(...)` on one connection while preserving synonym resolution, unsupported-type skipping, and `cache_generation` invalidation.
- [ ] `OracleTableEntry` exposes `GetColumnMetadata()`, populates `oracle_bind->oci_types` and wires `tf.statistics = OracleTableScanStatistics` in `GetScanFunction()`, and returns zero-RTT `BaseStatistics` (`CANNOT_HAVE_NULL_VALUES`) from `GetStatistics()` for `!nullable` columns (`nullptr` for nullable columns).
- [ ] Single-table and bulk dictionary queries use `user_*` views strictly when `owner == session_user` and exact equality predicates for uppercase identifiers.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0`.

## Notes & Discoveries

- Keeping bulk schema column SQL constant (no dynamic `IN (...)` table list) avoids Oracle's 1000-element `IN` limit and hits OCI's session statement cache across repeated `SHOW TABLES` / cache refreshes.
- `OracleTableEntry::CreateBulk` takes `const shared_ptr<OracleCatalogState> &state` rather than by-value `shared_ptr` to satisfy `clang-tidy`'s `performance-unnecessary-value-param` check (since `state` is copied into each created table entry inside the loop).
- In the offline sandbox, `make lint`'s `format-check` sub-target fails trying to pip-install `black==24.*`; verified directly via `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp` and `CCACHE_DISABLE=1 make tidy-check` (all 16 files clean) per `AGENTS.md`.
- Live Oracle 23ai integration tests (`test/integration_tests/oracle/{metadata,schema_resolution,type_conversion}.test`) were not executed in this offline unit-test run and remain scheduled for the chapter checkpoint.
