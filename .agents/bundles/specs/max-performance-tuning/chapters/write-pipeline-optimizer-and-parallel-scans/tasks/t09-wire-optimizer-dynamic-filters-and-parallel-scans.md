---
type: Task
id: "write-pipeline-optimizer-and-parallel-scans:t09"
chapter_id: write-pipeline-optimizer-and-parallel-scans
title: "Register OracleOptimizerExtension and wire filter_pushdown, supports_pushdown_type, and OracleInitLocal on scans"
description: "Invoke RegisterOracleOptimizerExtension from RegisterOracleExtensionOptions, populate base-table and session-owner fields on attached OracleBindData, and wire filter_pushdown = true, filter_prune = false, supports_pushdown_type = OracleSupportsPushdownType, INITIALIZE_ON_EXECUTE, and init_local = OracleInitLocal on attached table scans and oracle_scan."
worksheet_format: compact
status: draft
state: completed
priority: P1
verification_strategy: integration_acceptance
depends_on:
  - "write-pipeline-optimizer-and-parallel-scans:t06"
  - "write-pipeline-optimizer-and-parallel-scans:t07"
read_set:
  - "src/oracle_settings.cpp:255-298"
  - "src/storage/oracle_table_entry.cpp:275-320"
  - "src/oracle_functions.cpp:200-235"
  - "src/include/oracle_optimizer.hpp:1-20"
  - "src/include/oracle_pushdown.hpp:1-12"
  - "src/include/oracle_table_function.hpp:75-97"
files:
  - src/oracle_settings.cpp
  - src/storage/oracle_table_entry.cpp
  - src/oracle_functions.cpp
tests: []
estimated_loc: 75
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
last_verified_at: null
last_verified_commit: null
verification_evidence: null
created_at: 2026-12-11T01:56:26Z
updated_at: 2026-12-11T01:56:26Z
commit: d90772d
sources:
  - id: oracle-settings
    resource: repo:src/oracle_settings.cpp::RegisterOracleExtensionOptions
    title: "Extension option and callback registration seam"
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction
    title: "Attached table scan function construction"
  - id: oracle-funcs
    resource: repo:src/oracle_functions.cpp::RegisterOracleFunctions
    title: "TableFunction registration for oracle_scan and oracle_query"
  - id: duckdb-tf
    resource: repo:duckdb/src/include/duckdb/function/table_function.hpp::BaseTableFunction
    title: "DuckDB v2.0.1 TableFunction capability flags and callbacks"
  - id: tuning-tests
    resource: repo:test/unit_tests/oracle/test_tuning_settings.test
    title: "Pinned default assertions for all nine Oracle tuning settings"
tags: [oracle, optimizer, pushdown, parallel-scan, wiring]
completed_at: 2026-12-11T17:17:34Z
---

# Register OracleOptimizerExtension and wire filter_pushdown, supports_pushdown_type, and OracleInitLocal on scans

## Objective & Scope Boundary

Activate the three Chapter 2 scan/optimizer subsystems (`t02`/`t04`/`t06`/`t07`) at their public DuckDB extension registration seams without changing any pinned setting defaults or altering `oracle_query` raw SQL passthrough[^oracle-settings][^table-entry][^oracle-funcs][^duckdb-tf][^tuning-tests].

Out of scope: adding new `.test` files or benchmark scripts (owned by Chapter 3 `perf-benchmarks-fidelity-and-docs`).

## Bounded Read Manifest

- `"src/oracle_settings.cpp:255-298"`
- `"src/storage/oracle_table_entry.cpp:275-320"`
- `"src/oracle_functions.cpp:200-235"`
- `"src/include/oracle_optimizer.hpp:1-20"`
- `"src/include/oracle_pushdown.hpp:1-12"`
- `"src/include/oracle_table_function.hpp:75-97"`

## Contracts & Edge Cases

1. In `src/oracle_settings.cpp`:
   - Include `"oracle_optimizer.hpp"`.
   - At the end of `RegisterOracleExtensionOptions(DBConfig &config)`, right after `StorageExtension::Register(config, "oracle", CreateOracleStorageExtension());`, call `RegisterOracleOptimizerExtension(config);`.
   - Keep all nine pinned tuning setting defaults (`oracle_enable_pushdown = true`, `oracle_prefetch_rows = 1024`, `oracle_prefetch_memory = 0`, `oracle_array_size = 256`, `oracle_enable_spatial_types = true`, `oracle_connection_cache = true`, `oracle_connection_limit = 8`, `oracle_call_timeout_ms = 30000`, `oracle_stmt_cache_size = 20`) untouched[^tuning-tests].
2. In `src/storage/oracle_table_entry.cpp`:
   - In `OracleTableEntry::GetScanFunction`:
     - Populate parallel planning fields on `oracle_bind`:
       - `oracle_bind.schema_name = schema_name;`
       - `oracle_bind.table_name = table_name;`
       - `oracle_bind.is_base_table = estimated_rows.IsValid();` (populated from `all_tables.num_rows` / `user_tables.num_rows`, absent for views)
       - `oracle_bind.owner_is_session_user = state && state->IsSessionUserOwner(schema_name);`
       - `oracle_bind.catalog_state = state;`
     - Construct `TableFunction tf({}, OracleQueryFunction, nullptr, OracleInitGlobal, OracleInitLocal);`.
     - Set:
       - `tf.filter_pushdown = true;`
       - `tf.filter_prune = false;`
       - `tf.supports_pushdown_type = OracleSupportsPushdownType;`
       - `tf.global_initialization = TableFunctionInitialization::INITIALIZE_ON_EXECUTE;`
       - Keep `tf.pushdown_complex_filter = OraclePushdownComplexFilter;`, `tf.projection_pushdown = true;`, `tf.statistics = OracleTableScanStatistics;`, `tf.get_bind_info`, `tf.get_table_entry`, `tf.cardinality`, `tf.to_string`, and `tf.name`.
3. In `src/oracle_functions.cpp`:
   - On `oracle_scan_func`:
     - Pass `OracleInitLocal` as the `init_local` argument to `TableFunction("oracle_scan", ..., OracleQueryFunction, OracleScanBind, OracleInitGlobal, OracleInitLocal)`.
     - Set `oracle_scan_func.filter_pushdown = true;`, `oracle_scan_func.filter_prune = false;`, `oracle_scan_func.supports_pushdown_type = OracleSupportsPushdownType;`, and `oracle_scan_func.global_initialization = TableFunctionInitialization::INITIALIZE_ON_EXECUTE;`.
   - On `oracle_query_func`:
     - Keep `init_local = nullptr` and `filter_pushdown = false` (preserving raw user SQL passthrough and `streaming.test`).
4. Follow `cpp-code`: own header first in each `.cpp`, clean `clang-format` and `clang-tidy`.

## Test Matrix

| Case | Input | Expected Outcome |
| --- | --- | --- |
| Pinned defaults unchanged | `./build/release/test/unittest "test/unit_tests/oracle/test_tuning_settings.test"` | All 9 pinned defaults and range validations pass |
| Public surface & filter pushdown unit suite | `make test-unit` | All offline unit `.test` files pass without Oracle Instant Client |
| `clang-format` & `clang-tidy` | `make lint` | Zero diagnostics |
| End-to-end Oracle regression check (optional local check if container available) | `make release && make lint && make test-unit` | Exit `0` |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/oracle_settings.cpp src/storage/oracle_table_entry.cpp src/oracle_functions.cpp && make lint`
- Build and offline unit checks: `make release && ./build/release/test/unittest "test/unit_tests/oracle/test_tuning_settings.test" && make test-unit`

## Acceptance Criteria

- [ ] `RegisterOracleExtensionOptions` registers `OracleOptimizerExtension` without altering any extension setting defaults.
- [ ] Attached table scans (`OracleTableEntry::GetScanFunction`) and `oracle_scan` (`RegisterOracleFunctions`) wire `OracleInitLocal`, `filter_pushdown = true`, `filter_prune = false`, `supports_pushdown_type = OracleSupportsPushdownType`, and `INITIALIZE_ON_EXECUTE`, while `oracle_query` stays on `filter_pushdown = false` and `init_local = nullptr`.
- [ ] `OracleTableEntry::GetScanFunction` populates `schema_name`, `table_name`, `is_base_table`, `owner_is_session_user`, and `catalog_state` on `OracleBindData`.
- [ ] `make release && make lint && make test-unit` exits `0`.
