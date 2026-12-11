---
type: Task
id: "perf-benchmarks-fidelity-and-docs:t02"
chapter_id: perf-benchmarks-fidelity-and-docs
title: "OptimizerExtension, Expanded Filter & Dynamic HashJoin Pushdown Regression Tests"
description: "Add live Oracle integration regressions in pushdown.test covering LIMIT, TopN, COUNT/MIN/MAX/GROUP BY/DISTINCT OptimizerExtension rewrites, recursive OR, NULL-safe NOT IN, IN(150)/IN(1005), UTC TIMESTAMP_TZ, and dynamic HashJoin semi-join bounds."
status: draft
worksheet_format: compact
state: completed
priority: P1
verification_strategy: integration_acceptance
depends_on: []
read_set:
  - "test/AGENTS.md:1-24"
  - "test/integration_tests/oracle/pushdown.test:20-85"
  - "test/integration_tests/oracle/pushdown.test:315-398"
files: []
tests:
  - test/integration_tests/oracle/pushdown.test
estimated_loc: 220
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
tags: [oracle, duckdb, pushdown, optimizer, testing]
sources:
  - id: pushdown-test
    resource: "repo:test/integration_tests/oracle/pushdown.test"
    title: "Projection and filter pushdown integration baseline"
  - id: pushdown-cpp
    resource: "repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter"
    title: "Complex filter pushdown translator"
  - id: duckdb-opt
    resource: "repo:duckdb/src/include/duckdb/optimizer/optimizer_extension.hpp::OptimizerExtension"
    title: "DuckDB v2.0.1 OptimizerExtension registration and plan hook"
completed_at: 2026-12-11T17:52:57Z
---

# OptimizerExtension, Expanded Filter & Dynamic HashJoin Pushdown Regression Tests

## Objective & Scope Boundary

Verify Chapter 2's `OracleOptimizerExtension` (`LIMIT`, `TopN`, exact aggregates, `DISTINCT`), expanded `OraclePushdownComplexFilter` (`OR`, NULL-safe `NOT IN`, `IN <= 1000`, UTC `TIMESTAMP_TZ`), and dynamic HashJoin semi-join pushdown (under `filter_pushdown = true` with residual static filter lifting) in `test/integration_tests/oracle/pushdown.test`[^pushdown-test][^pushdown-cpp][^duckdb-opt]. Do not create new test files or edit C++ source files.

## Bounded Read Manifest

- `test/AGENTS.md:1-24`
- `test/integration_tests/oracle/pushdown.test:20-85`
- `test/integration_tests/oracle/pushdown.test:315-398`

## Contracts & Edge Cases

1. **Test Fixture Setup (`test/integration_tests/oracle/pushdown.test`)**:
   - Append before final cleanup (`DETACH ora_pushdown_on;`, `DROP TABLE read_pushdown_baseline`) while preserving existing assertions and prerequisite `encoding-reliability-and-cleanup` UTF-8/`NVARCHAR2` pushdown assertions.
   - Create helper tables `pushdown_opt_probe (id NUMBER(10), category VARCHAR2(20), amount NUMBER(10,2), note VARCHAR2(50), tstz_col TIMESTAMP(6) WITH TIME ZONE)` (6 rows including NULL `category`, NULL `note`, negative `amount`, and multiple `tstz_col` offsets `+05:00` and `-04:00`) and `pushdown_empty_probe (id NUMBER(10), amount NUMBER(10,2))` (0 rows), both with guarded `IF SQLCODE <> -942 THEN RAISE; END IF;` drops before create and cleanup drops at end.
   - Run `BEGIN DBMS_STATS.GATHER_TABLE_STATS(USER, 'PUSHDOWN_OPT_PROBE'); END;` before `SELECT oracle_clear_cache();` so `OracleTableEntry::estimated_rows` is `6` (keeping `pushdown_opt_probe` on the HashJoin probe side where DuckDB pushes dynamic bounds) and both `ora_pushdown_on` and `ora_pushdown_off` discover the new tables cleanly.
2. **`LogicalLimit` & `LogicalTopN` Pushdown**:
   - `LIMIT` / `OFFSET` on `ora_pushdown_on.duckdb_test.pushdown_opt_probe` and `oracle_scan(...)`: test `LIMIT 2`, `LIMIT 2 OFFSET 1`, `LIMIT 0` (0 rows), and `OFFSET 10` (0 rows); assert exact row counts/values and confirm `contains(oracle_debug_last_query(), 'FETCH NEXT')` (and `'OFFSET'` when offset > 0) for pushed queries.
   - Confirm `oracle_query(oracle_pushdown_conn(), 'SELECT id FROM pushdown_opt_probe ORDER BY id') LIMIT 2` returns exact top 2 rows while `oracle_debug_last_query()` does not append `FETCH NEXT` (raw user SQL passthrough preserved).
   - `TopN` with explicit NULL ordering under `NLS_SORT = 'BINARY'`: assert exact parity between `ora_pushdown_on` and `ora_pushdown_off` for:
     - `ORDER BY note ASC NULLS FIRST LIMIT 3`
     - `ORDER BY note ASC NULLS LAST LIMIT 3`
     - `ORDER BY amount DESC NULLS FIRST LIMIT 3`
     - `ORDER BY category ASC NULLS LAST, id DESC LIMIT 4 OFFSET 1`
     - Assert `oracle_debug_last_query()` contains `ORDER BY` and `NULLS FIRST` / `NULLS LAST` + `FETCH NEXT`.
   - Non-pushable `ORDER BY` fallback: run `ORDER BY description ASC LIMIT 2` on `read_pushdown_baseline` (`CLOB` column), and place the `ORDER BY n_val ASC LIMIT 1` assertion on `read_pushdown_number_varchar` immediately before `DETACH ora_num_varchar;` (`pushdown.test:382`) while `ora_num_varchar` (`oracle_number_as = 'VARCHAR'`) is still attached, verifying exact DuckDB-side ordering parity without errors.
3. **`LogicalAggregate` & `LogicalDistinct` Pushdown**:
   - Ungrouped aggregates on `pushdown_opt_probe`: `SELECT COUNT(*), COUNT(note), MIN(amount), MAX(amount)` — assert exact parity between `ora_pushdown_on` and `ora_pushdown_off` and confirm `oracle_debug_last_query()` contains `COUNT(*)` and `MIN(` / `MAX(`.
   - Empty-table ungrouped aggregates on `pushdown_empty_probe`: `SELECT COUNT(*), COUNT(amount), MIN(amount), MAX(amount)` -> assert `0, 0, NULL, NULL`.
   - Grouped aggregates: `SELECT category, COUNT(*), COUNT(note), MIN(amount), MAX(amount) FROM ... GROUP BY category ORDER BY category NULLS LAST` — assert exact parity including the `NULL` group and confirm `GROUP BY` in `oracle_debug_last_query()`.
   - `SELECT DISTINCT category FROM ... ORDER BY category NULLS LAST` — assert exact parity including `NULL` and confirm `SELECT DISTINCT` in `oracle_debug_last_query()`.
   - Non-pushable aggregate fallback: `SELECT SUM(amount), COUNT(DISTINCT category)` — assert exact parity between `ora_pushdown_on` and `ora_pushdown_off`.
4. **Expanded `OraclePushdownComplexFilter` Predicates**:
   - Recursive `CONJUNCTION_OR`: `WHERE (category = 'alpha' AND amount < 50) OR (category = 'beta' AND amount >= 250)` — assert exact parity and `contains(oracle_debug_last_query(), ' OR ')`.
   - Empty-string `''` safety inside `OR`: `WHERE category = 'alpha' OR category = ''` — assert `ora_pushdown_on` matches `ora_pushdown_off` (NULL row must not match `category = ''`) and `oracle_debug_last_query()` does not push `''`.
   - NULL-safe `COMPARE_NOT_IN`: `WHERE category NOT IN ('alpha')` and `WHERE id NOT IN (1, 3)` — assert exact parity (NULL `category` row excluded per SQL three-valued logic) and `contains(oracle_debug_last_query(), 'NOT IN')`.
   - `IN(150)` pushdown and `IN(1005)` fallback:
     - Query `WHERE id IN (1, 2, ..., 150)` (generated concisely via explicit list or DuckDB constant list of 150 integers, exceeding legacy 100 cap): assert exact parity and `contains(oracle_debug_last_query(), ' IN (')`.
     - Query a literal `> 1000`-constant list `WHERE id IN (1, 2, ..., 1005)` (not a `SELECT` subquery, which DuckDB plans as a semi/mark `HashJoin` instead of `COMPARE_IN`) so `TryExtractIn`'s `> 1000` `ORA-01795` guard is exercised directly, asserting exact parity.
   - UTC `TIMESTAMP_TZ` pushdown: `WHERE tstz_col >= TIMESTAMP '2024-06-15 00:00:00'` and `WHERE tstz_col = TIMESTAMP '2024-01-01 05:00:00'` (using UTC `TIMESTAMP` literals matching `tstz_col`'s DuckDB `LogicalType::TIMESTAMP` type so DuckDB does not wrap `tstz_col` in `BoundCastExpression`, matching the row stored as `2024-01-01 10:00:00 +05:00`) — assert exact parity and `contains(oracle_debug_last_query(), '+00:00')`.
5. **Dynamic HashJoin Semi-Join Pushdown & Residual Static Filter Guard**:
   - Create local `CREATE TEMP TABLE probe_keys (k DECIMAL(10,0)); INSERT INTO probe_keys VALUES (2), (4), (999), (NULL);` (matching `pushdown_opt_probe.id`'s `DECIMAL(10,0)` type with zero implicit cast).
   - Run `SELECT p.id, p.category, p.amount FROM ora_pushdown_on.duckdb_test.pushdown_opt_probe p INNER JOIN probe_keys k ON p.id = k.k ORDER BY p.id;` — assert exact parity with `ora_pushdown_off` (rows 2 and 4 only, NULL key and 999 excluded) and verify `oracle_debug_last_query()` contains pushed dynamic predicate bounds on `"ID"`.
   - Combine join with residual empty-string filter (`WHERE p.category = ''` and `WHERE p.category <> ''`): assert `0` rows for `= ''` and exact non-NULL rows for `<> ''` under `ora_pushdown_on`, proving `filter_pushdown = true` + static `table_filters` lifting never drops residual filters.
   - Drop `probe_keys`, `pushdown_opt_probe`, and `pushdown_empty_probe` during cleanup.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| `LIMIT` / `OFFSET` pushdown & `oracle_query` guard | `LIMIT 2`, `LIMIT 2 OFFSET 1`, `LIMIT 0`, `OFFSET 10`, raw `oracle_query ... LIMIT 2` | Exact rows; `FETCH NEXT`/`OFFSET` pushed on attached/`oracle_scan`, absent on `oracle_query` |
| `TopN` with `NULLS FIRST`/`LAST` & non-pushable fallback | Numeric, nullable text, multi-key, `CLOB`, `oracle_number_as='VARCHAR'` | Exact parity between `ora_pushdown_on` and `ora_pushdown_off`; explicit `NULLS FIRST`/`LAST` in SQL |
| Aggregates & `DISTINCT` pushdown | `COUNT(*)`, `COUNT(col)`, `MIN`, `MAX`, `GROUP BY`, empty table, `DISTINCT`, `SUM`/`COUNT(DISTINCT)` fallback | Exact parity including NULL groups and empty-table `0 / NULL`; pushed SQL verified |
| Recursive `OR`, `NOT IN`, `IN(150)`/`IN(1005)`, `TIMESTAMP_TZ` | Nested `OR`, `OR category = ''`, `NOT IN` with NULL row, 150-item and 1005-item `IN`, `+05:00` `TIMESTAMP WITH TIME ZONE` compared against UTC `TIMESTAMP` literal | Exact parity; `''` never pushed; `NOT IN` excludes NULLs; zero `ORA-01795`; UTC `+00:00` literal pushed |
| Dynamic HashJoin bounds & residual `table_filters` | `INNER JOIN probe_keys` with NULL/missing keys + `WHERE category = ''` | Exact join results; dynamic `"ID"` predicate in `oracle_debug_last_query()`; residual `''` filter enforced |

## Verification

- Offline unit check (safe during parallel Step 1 authoring): `make test-unit`
- Live Oracle verification: executed once at the Chapter 3 recovery checkpoint after `t01`–`t04` finish so parallel workers never race on `duckdb-oracle-test-db`.

## Acceptance Criteria

- [ ] `test/integration_tests/oracle/pushdown.test` verifies `LIMIT`, `TopN`, `COUNT(*)`/`COUNT(col)`/`MIN`/`MAX`/`GROUP BY`/`DISTINCT`, recursive `OR`, `''` guard inside `OR`, NULL-safe `NOT IN`, `IN(150)` + literal `IN(1005)` fallback, UTC `TIMESTAMP_TZ`, and dynamic HashJoin semi-join bounds (with gathered stats on `PUSHDOWN_OPT_PROBE` and `DECIMAL(10,0)` `probe_keys`) with exact `ora_pushdown_on` vs `ora_pushdown_off` parity.
- [ ] All pushed-down SQL shapes are confirmed via `oracle_debug_last_query()` while `oracle_query` raw SQL remains unrewritten.
- [ ] All created temporary and Oracle tables are cleaned up, offline `make test-unit` exits `0`, and live integration passes at the Chapter 3 recovery checkpoint.

## Notes & Discoveries

- **Chapter 2 defect flagged for Chapter 3 recovery checkpoint (`src/oracle_optimizer.cpp::TryPushdownDistinct`)**: In DuckDB v2.0.1 (`duckdb/src/planner/binder/query_node/plan_select_node.cpp:224-230`), `SELECT DISTINCT ...` always inserts a `LogicalProjection` between `LogicalDistinct` and `LogicalGet` (verified via `SET explain_output = 'OPTIMIZED_ONLY'` on local tables, `range()`, `duckdb_tables()`, and `Parquet Scan`). `src/oracle_optimizer.cpp:445` calls `TryGetOracleGet(*distinct.children[0], get, bind)` instead of `TryMatchScanOrProjection(*distinct.children[0], get, bind, proj)`, so `TryPushdownDistinct` never matches `SELECT DISTINCT category FROM ... ORDER BY category NULLS LAST`. Production C++ files are outside `t02` scope (`files: []`), so the regression assertion (`contains(oracle_debug_last_query(), 'SELECT DISTINCT')`) is intentionally preserved in `test/integration_tests/oracle/pushdown.test` to catch and verify the fix at the Chapter 3 recovery checkpoint.
- **Deferred live Oracle check**: Per `t02` Step 1 verification rules, live Oracle 23ai execution against `duckdb-oracle-test-db` is deferred to the consolidated Chapter 3 recovery checkpoint to avoid container contention across parallel Step 1 workers. All 51 added SQL result assertions were validated locally against `./build/release/duckdb` (`v2.0.1`) using matching column types (`DECIMAL(10,0)`, `DECIMAL(10,2)`, `VARCHAR`, UTC `TIMESTAMP`), and `test/integration_tests/oracle/pushdown.test` passed SQLLogicTest syntax/quoting/column-count checks alongside `make lint` and `make test-unit`.
