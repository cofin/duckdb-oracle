---
type: Task
id: "perf-benchmarks-fidelity-and-docs:t04"
chapter_id: perf-benchmarks-fidelity-and-docs
title: "Parallel AS OF SCN Scan Parity, Unprivileged Fallback & Catalog Metadata/Statistics Tests"
description: "Add secondary duckdb_parallel test user in 01_setup.sql, verify parallel AS OF SCN partition and ROWID-range scans plus unprivileged duckdb_test fallback in partition_pruning.test, and verify single-connection ATTACH, user_* owner routing, bulk schema scan, and zero-RTT GetStatistics() in metadata.test."
status: draft
worksheet_format: compact
state: completed
priority: P1
verification_strategy: integration_acceptance
depends_on: []
read_set:
  - "test/AGENTS.md:1-24"
  - "test/integration_tests/init_sql/01_setup.sql:1-22"
  - "test/integration_tests/oracle/partition_pruning.test:85-163"
  - "test/integration_tests/oracle/metadata.test:185-235"
  - "test/integration_tests/oracle/metadata.test:335-372"
files: []
tests:
  - test/integration_tests/init_sql/01_setup.sql
  - test/integration_tests/oracle/partition_pruning.test
  - test/integration_tests/oracle/metadata.test
estimated_loc: 215
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
generated:
  by: "agent:bb-planner"
  at: "2026-12-11T01:58:00Z"
created_at: "2026-12-11T01:58:00Z"
commit: f2d9284
tags: [oracle, parallelism, catalog, statistics, testing]
sources:
  - id: init-sql
    resource: "repo:test/integration_tests/init_sql/01_setup.sql"
    title: "Containerized Oracle test user bootstrap script"
  - id: partition-test
    resource: "repo:test/integration_tests/oracle/partition_pruning.test"
    title: "Partition metadata and pruning integration baseline"
  - id: metadata-test
    resource: "repo:test/integration_tests/oracle/metadata.test"
    title: "Catalog metadata, lazy loading, and constraint integration baseline"
  - id: table-entry
    resource: "repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetStatistics"
    title: "Attached table statistics seam"
completed_at: 2026-12-11T17:44:43Z
---

# Parallel AS OF SCN Scan Parity, Unprivileged Fallback & Catalog Metadata/Statistics Tests

## Objective & Scope Boundary

Verify Chapter 1's catalog optimizations (single-connection `InitializeMetadata()`, `user_*` vs `all_*` owner routing, bulk `OracleSchemaEntry::Scan()`, zero-RTT `OracleTableEntry::GetStatistics()`) and Chapter 2's snapshot-consistent parallel `AS OF SCN` partition and `ROWID`-range scans alongside unprivileged single-thread fallback across `01_setup.sql`, `partition_pruning.test`, and `metadata.test`[^init-sql][^partition-test][^metadata-test][^table-entry]. Do not create new test files or edit C++ source files.

## Bounded Read Manifest

- `test/AGENTS.md:1-24`
- `test/integration_tests/init_sql/01_setup.sql:1-22`
- `test/integration_tests/oracle/partition_pruning.test:85-163`
- `test/integration_tests/oracle/metadata.test:185-235`
- `test/integration_tests/oracle/metadata.test:335-372`

## Contracts & Edge Cases

1. **`test/integration_tests/init_sql/01_setup.sql`**:
   - Keep `duckdb_test` grants completely untouched (no DBA, `V$INSTANCE`, `V$DATABASE`, or `DBMS_FLASHBACK` grants) so non-DBA version fallback and parallel single-thread fallback stay verified in CI.
   - Append an idempotent `DECLARE` block creating `duckdb_parallel` (`IDENTIFIED BY duckdb_parallel` if absent in `dba_users`) with minimal grants for parallel snapshot tests: `GRANT CREATE SESSION, CREATE TABLE TO duckdb_parallel;`, `ALTER USER duckdb_parallel QUOTA UNLIMITED ON USERS;`, `GRANT SELECT ON SYS.V_$DATABASE TO duckdb_parallel;`, and `GRANT EXECUTE ON SYS.DBMS_FLASHBACK TO duckdb_parallel;`.
2. **`test/integration_tests/oracle/partition_pruning.test` (live Oracle)**:
   - Append before final cleanup drops while preserving all existing partition metadata and pruning assertions.
   - **Privileged parallel `AS OF SCN` partition & `ROWID`-range scans (`duckdb_parallel`)**:
     - Create secret `oracle_parallel_test` (`USER 'duckdb_parallel'`, `PASSWORD 'duckdb_parallel'`, `HOST '${ORACLE_HOST}'`, `PORT ${ORACLE_PORT}`, `SERVICE '${ORACLE_SERVICE}'`), macro `oracle_parallel_conn()`, and `ATTACH '' AS ora_par (TYPE ORACLE, SECRET 'oracle_parallel_test')`.
     - Create 4-partition table `parallel_part_probe (id NUMBER(10), grp NUMBER(5)) PARTITION BY RANGE (id)` (4 partitions covering `1..25000`, `25001..50000`, `50001..75000`, `75001..100000`), bulk-insert `100000` rows via `INSERT /*+ APPEND */ INTO parallel_part_probe SELECT LEVEL, MOD(LEVEL, 10) FROM DUAL CONNECT BY LEVEL <= 100000`, and gather stats (`BEGIN DBMS_STATS.GATHER_TABLE_STATS(USER, 'PARALLEL_PART_PROBE'); END;`).
     - Create non-partitioned multi-extent table `parallel_rowid_probe (id NUMBER(10), payload VARCHAR2(100)) STORAGE (INITIAL 64K NEXT 64K)` with `100000` rows (`RPAD('x', 80, 'x')` so `USER_EXTENTS` holds `>= 4` extents) and gather stats (`DBMS_STATS.GATHER_TABLE_STATS(USER, 'PARALLEL_ROWID_PROBE')`).
     - Run `SELECT oracle_clear_cache();` so `OracleTableEntry` loads `estimated_row_count >= 100000`.
     - Query `SELECT SUM(id), COUNT(id), MIN(id), MAX(id)` (`SUM(id)` keeps `LogicalAggregate` local in DuckDB so `OptimizerExtension` does not suppress parallel scan):
       - Compare `SET oracle_connection_limit = 1;` vs `SET oracle_connection_limit = 4;` on both `ora_par.duckdb_parallel.parallel_part_probe` and `ora_par.duckdb_parallel.parallel_rowid_probe`: assert identical `5000050000, 100000, 1, 100000` (proves zero missing or duplicated rows across splits).
       - Under `oracle_connection_limit = 4`, assert `contains(oracle_debug_last_query(), 'AS OF SCN')` and `contains(oracle_debug_last_query(), 'PARTITION (')` for `parallel_part_probe`, and `contains(oracle_debug_last_query(), 'AS OF SCN')` plus `contains(oracle_debug_last_query(), 'ROWID BETWEEN CHARTOROWID(')` for `parallel_rowid_probe`.
     - Run `SELECT id FROM ora_par.duckdb_parallel.parallel_part_probe ORDER BY id ASC LIMIT 5` under `oracle_connection_limit = 4`: assert `1..5` (proves pushed `TopN` stays exact and single-threaded).
   - **Unprivileged fallback (`duckdb_test`, no `V$DATABASE`/`DBMS_FLASHBACK`)**:
     - Create `100000`-row 4-partition table `parallel_unpriv_probe` under `duckdb_test`, gather stats, clear cache, set `SET oracle_connection_limit = 4;`, and run `SELECT SUM(id), COUNT(id) FROM ora_partition.duckdb_test.parallel_unpriv_probe;`: assert exact `5000050000, 100000` with zero privilege errors (proves silent fallback to `MaxThreads() = 1`).
   - Restore `SET oracle_connection_limit = 8;`, detach `ora_par`, drop all three probe tables (`PURGE`), and drop `oracle_parallel_test`.
3. **`test/integration_tests/oracle/metadata.test` (live Oracle)**:
   - Append before final settings reset and cleanup drops:
   - **`user_*` vs `all_*` owner routing (`current_schema 'SYS'` and cross-schema `DUCKDB_PARALLEL` bulk scan)**:
     - Attach `ATTACH '' AS ora_sys (TYPE oracle, SECRET oracle_meta_test, current_schema 'SYS');` -> assert `SELECT COUNT(*) FROM ora_sys.dual;` returns `1` (on-demand `LookupEntry` via `all_*`; do NOT run an unbounded `duckdb_tables()` scan over all of `SYS` where thousands of dictionary views risk hitting `INTEGRATION_TEST_TIMEOUT=120`), then `DETACH ora_sys;`.
     - Create a small table `cross_schema_bulk_probe (id NUMBER(10,0) NOT NULL, label VARCHAR2(20))` under `duckdb_parallel` with `GRANT SELECT ON duckdb_parallel.cross_schema_bulk_probe TO duckdb_test;`, attach `ora_other` using `oracle_meta_test` with `current_schema 'DUCKDB_PARALLEL'`, and verify `SELECT COUNT(*) FROM duckdb_tables() WHERE database_name = 'ora_other' AND schema_name = 'DUCKDB_PARALLEL' AND table_name = 'CROSS_SCHEMA_BULK_PROBE';` returns `1` (proves `owner != session_user` bulk `OracleSchemaEntry::Scan()` works via `all_tab_columns` cleanly and fast), then detach and drop `cross_schema_bulk_probe`.
   - **Bulk `OracleSchemaEntry::Scan()` & uppercase/mixed-case predicates**:
     - Create three tables under `duckdb_test`: `stats_not_null_probe (id NUMBER(10,0) NOT NULL, label VARCHAR2(20))`, `meta_vec_bulk_probe (id NUMBER(10,0) NOT NULL, emb VECTOR(3, FLOAT32))`, and mixed-case `"MixedCaseMeta" (id NUMBER(10,0) NOT NULL, note VARCHAR2(20))` (guarded drops before create, cleanup drops at end).
     - Insert `(1, 'a')` and `(2, NULL)` into `stats_not_null_probe`, call `SELECT oracle_clear_cache();`, attach `ora_bulk`, and verify `duckdb_tables()` and `duckdb_columns()` return all three tables with accurate `is_nullable` (`false` for `ID`, `true` for `LABEL`) and `FLOAT[]` for `EMB` in one bulk schema scan.
   - **Zero-RTT `OracleTableEntry::GetStatistics()` (`StatsInfo::CANNOT_HAVE_NULL_VALUES`)**:
     - Call `SELECT oracle_debug_reset_stats();`.
     - Run `SELECT COUNT(*) FROM ora_bulk.duckdb_test.stats_not_null_probe WHERE id IS NULL;` -> assert `0`, then assert `SELECT oracle_debug_counter('fetch_calls')::INTEGER;` returns `0` (proves DuckDB folded `EMPTY_RESULT` from `NOT NULL` `BaseStatistics` with zero Oracle fetches).
     - Run `SELECT COUNT(*) FROM ora_bulk.duckdb_test.stats_not_null_probe WHERE id IS NOT NULL;` -> assert `2`, and `SELECT COUNT(*) FROM ora_bulk.duckdb_test.stats_not_null_probe WHERE label IS NULL;` -> assert `1` (proves nullable columns return `nullptr` statistics and scan Oracle accurately).
     - Detach `ora_bulk` and drop all three probe tables.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Privileged parallel `PARTITION` scan (`duckdb_parallel`) | `100000`-row 4-partition table, `oracle_connection_limit = 4` vs `1`, `SUM(id)` | Exact `5000050000, 100000, 1, 100000`; `AS OF SCN` + `PARTITION (` in `oracle_debug_last_query()` |
| Privileged parallel `ROWID`-range scan (`duckdb_parallel`) | `100000`-row multi-extent table, `oracle_connection_limit = 4` vs `1`, `SUM(id)` | Exact `5000050000, 100000, 1, 100000`; `AS OF SCN` + `ROWID BETWEEN CHARTOROWID(` in `oracle_debug_last_query()` |
| Unprivileged parallel fallback (`duckdb_test`) | `100000`-row 4-partition table without `V$DATABASE`/`DBMS_FLASHBACK`, `oracle_connection_limit = 4` | Exact `5000050000, 100000`, zero privilege errors |
| `user_*` vs `all_*` owner routing & bulk schema scan | `ATTACH (current_schema 'SYS')` (`ora_sys.dual`), cross-schema `DUCKDB_PARALLEL` bulk scan, `DUCKDB_TEST` bulk scan with `NOT NULL`, `VECTOR`, `"MixedCaseMeta"` | `ora_sys.dual` returns `1`; cross-schema and session-user bulk scans discover all tables/columns with accurate `is_nullable` and `FLOAT[]` |
| Zero-RTT `OracleTableEntry::GetStatistics()` | `WHERE id IS NULL` (`NOT NULL`), `WHERE id IS NOT NULL`, `WHERE label IS NULL` (nullable) | `id IS NULL` -> `0` with `fetch_calls = 0`; `id IS NOT NULL` -> `2`; `label IS NULL` -> `1` |

## Verification

- Offline unit check (safe during parallel Step 1 authoring): `make test-unit`
- Live Oracle verification: executed once at the Chapter 3 recovery checkpoint after `t01`–`t04` finish so parallel workers never race on `duckdb-oracle-test-db`.

## Acceptance Criteria

- [x] `test/integration_tests/init_sql/01_setup.sql` creates `duckdb_parallel` idempotently with `V_$DATABASE` and `DBMS_FLASHBACK` grants while keeping `duckdb_test` unprivileged.
- [x] `test/integration_tests/oracle/partition_pruning.test` verifies parallel `AS OF SCN` partition and `ROWID`-range parity (`SUM`/`COUNT`/`MIN`/`MAX`), SQL shape assertions, `TopN` single-thread safety, and unprivileged `duckdb_test` fallback.
- [x] `test/integration_tests/oracle/metadata.test` verifies `current_schema 'SYS'` (`ora_sys.dual`), cross-schema `DUCKDB_PARALLEL` `all_*` bulk scan, session-user `user_*` bulk schema scan with `NOT NULL`/`VECTOR`/mixed-case tables, and zero-RTT `GetStatistics()` (`fetch_calls = 0` on `NOT NULL` `IS NULL`).
- [ ] Offline `make test-unit` exits `0`, and live integration passes at the Chapter 3 recovery checkpoint.

## Notes & Discoveries

- **Offline lint substitution**: `make lint` failed inside `duckdb/Makefile`'s `format_venv` (`pip install black==24.*` unavailable offline/in sandbox); verified formatting and static analysis using the documented offline check `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && make tidy-check` (exited `0`, 16/16 files clean).
- **Deferred live Oracle integration**: `make integration` against containerized Oracle Free 23ai was intentionally deferred to the Chapter 3 recovery checkpoint per task verification rules so parallel Step 1 workers (`t01`–`t04`) never race on `duckdb-oracle-test-db`. `make test-unit` exited `0` (17/17 passed, 0 skipped), and static sqllogictest/OCI SQL validation confirmed tab column counts, balanced quotes, and OCI `oracle_execute` semicolon discipline across `partition_pruning.test` (48 statements, 18 queries) and `metadata.test` (80 statements, 29 queries).
- **Single-connection `InitializeMetadata()` coverage**: Test 20 in `test/integration_tests/oracle/metadata.test` wraps `ATTACH '' AS ora_sys (TYPE oracle, SECRET oracle_meta_test, current_schema 'SYS')` and `SELECT COUNT(*) FROM ora_sys.dual` under `SET oracle_connection_limit = 1` before restoring `8`, verifying single-connection `ATTACH` without pool deadlock alongside `all_*` on-demand lookup.
