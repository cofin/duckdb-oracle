# DuckDB Extension False-Positive Suppressions (`FP-DDB-01`..`FP-DDB-05`)

- **`FP-DDB-01` (DO NOT FLAG)**: Setting `filter_pushdown = false` on `oracle_scan`, `oracle_query`, and `OracleTableEntry::GetScanFunction` while routing pushdown through `pushdown_complex_filter = OraclePushdownComplexFilter` (`src/oracle_pushdown.cpp`) and leaving unsupported expressions, empty-string comparisons, and dynamic filters in `residual_expressions`.
  - *Rationale*: Routing predicates through `OraclePushdownComplexFilter` keeps Oracle SQL generation, empty-string `NULL` guards, and `NVARCHAR2` literal handling in one path, while returning unpushed predicates in `residual_expressions` lets DuckDB evaluate them locally without aborting static pushdown on other columns.
- **`FP-DDB-02` (DO NOT FLAG)**: Skipping tables that throw `InvalidInputException` / `NotImplementedException` during `OracleSchemaEntry::Scan` (`unresolvable_entries`) while rethrowing in `OracleSchemaEntry::LookupEntry`.
  - *Rationale*: Allows `duckdb_tables()` and `information_schema.columns` to enumerate schemas containing legacy/unsupported Oracle tables without failing the entire catalog scan, while direct queries against an unsupported table still report the exact error.
- **`FP-DDB-03` (DO NOT FLAG)**: Retaining evicted `OracleSchemaEntry` and `OracleTableEntry` instances inside `retired_schemas` and `retired_tables` vectors on cache invalidation (`SyncGeneration`).
  - *Rationale*: Preserves pointer stability for in-flight DuckDB query plans holding raw `optional_ptr<CatalogEntry>` references across `oracle_clear_cache()`.
- **`FP-DDB-04` (DO NOT FLAG)**: Calling both `duckdb_extension_load(oracle)` and `duckdb_extension_statically_link(oracle)` in `extension_config.cmake`.
  - *Rationale*: Required by DuckDB `2.0.x` CMake build scripts so static `unittest` and `duckdb` shell targets link `oracle_extension` and define `EXT_VERSION_ORACLE`.
- **`FP-DDB-05` (DO NOT FLAG)**: Setting `repo.ref: HEAD` inside the local repository's `description.yml`.
  - *Rationale*: The in-repo `description.yml` uses `ref: HEAD` for local `extension-ci-tools` workflows, while the upstream `duckdb/community-extensions` PR pins `repo.ref` and `repo.variegata` to exact 40-character release commit SHAs.
