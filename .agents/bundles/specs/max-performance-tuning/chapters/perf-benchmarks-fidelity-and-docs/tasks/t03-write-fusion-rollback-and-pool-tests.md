---
type: Task
id: "perf-benchmarks-fidelity-and-docs:t03"
chapter_id: perf-benchmarks-fidelity-and-docs
title: "Write Commit Fusion, Cross-Chunk Batching, Rollback & Zero-RTT Pool Release Tests"
description: "Add live Oracle regressions in write.test, write_rollback.test, and test_connection_pool_lifecycle.test covering cached PlanInsert metadata, selective column rebind, binary OCIDateTime writes, cross-chunk batching, final OCI_COMMIT_ON_SUCCESS fusion, async write rollback, and zero-RTT read-only connection release."
status: draft
worksheet_format: compact
state: completed
priority: P1
verification_strategy: integration_acceptance
depends_on: []
read_set:
  - "test/AGENTS.md:1-24"
  - "test/integration_tests/oracle/write.test:125-150"
  - "test/integration_tests/oracle/write.test:295-349"
  - "test/integration_tests/oracle/write_rollback.test:1-82"
  - "test/integration_tests/test_connection_pool_lifecycle.test:55-150"
files: []
tests:
  - test/integration_tests/oracle/write.test
  - test/integration_tests/oracle/write_rollback.test
  - test/integration_tests/test_connection_pool_lifecycle.test
estimated_loc: 210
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
tags: [oracle, write-pipeline, rollback, connection-pool, testing]
sources:
  - id: write-test
    resource: "repo:test/integration_tests/oracle/write.test"
    title: "Attached INSERT integration baseline"
  - id: rollback-test
    resource: "repo:test/integration_tests/oracle/write_rollback.test"
    title: "Statement-atomic write rollback integration baseline"
  - id: pool-test
    resource: "repo:test/integration_tests/test_connection_pool_lifecycle.test"
    title: "Connection pool lifecycle and session cleanup baseline"
  - id: adr-002
    resource: "repo:.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md"
    title: "ADR-002: Decimal text float write binding invariant"
completed_at: 2026-12-11T17:32:56Z
---

# Write Commit Fusion, Cross-Chunk Batching, Rollback & Zero-RTT Pool Release Tests

## Objective & Scope Boundary

Verify Chapter 1's zero-RTT read-only connection release (`transaction_dirty` and `OCI_ATTR_TRANSACTION_IN_PROGRESS`) alongside Chapter 2's write pipeline optimizations[^pool-test][^write-test]. Cover cached `PlanInsert` metadata, selective column rebind, binary `OCIDateTime` writes, local-state formatting, cross-chunk batching, final `OCI_COMMIT_ON_SUCCESS` fusion, and async multi-batch write rollback across the three canonical write and pool test suites[^rollback-test][^adr-002]. Do not create new test files or edit C++ source files.

## Bounded Read Manifest

- `test/AGENTS.md:1-24`
- `test/integration_tests/oracle/write.test:125-150`
- `test/integration_tests/oracle/write.test:295-349`
- `test/integration_tests/oracle/write_rollback.test:1-82`
- `test/integration_tests/test_connection_pool_lifecycle.test:55-150`

## Contracts & Edge Cases

1. **`test/integration_tests/oracle/write.test` (live Oracle, UTC and `TZ=America/New_York`)**:
   - Append cleanly at the end of `write.test` (preserving all existing ADR-002 `FLOAT`/`DOUBLE` -> `NUMBER` tests and prerequisite UTF-8 write tests from `encoding-reliability-and-cleanup`), using guarded `IF SQLCODE <> -942 THEN RAISE; END IF;` drops and final cleanup drops.
   - Create `write_fusion_probe (id NUMBER PRIMARY KEY, num_col NUMBER, bdbl_col BINARY_DOUBLE, dt_col DATE, ts_col TIMESTAMP(6), tstz_col TIMESTAMP(6) WITH TIME ZONE, tsltz_col TIMESTAMP(6) WITH LOCAL TIME ZONE, txt_col VARCHAR2(4000), clob_col CLOB)`:
     - **Cached `PlanInsert` metadata**: run `SELECT COUNT(*) FROM ora.write_fusion_probe;` first so `OracleTableEntry::column_metadata` is hydrated, then `INSERT INTO ora.write_fusion_probe` without calling `oracle_clear_cache()`.
     - **Binary `OCIDateTime` writes**: insert pre-1970 (`TIMESTAMP '1969-12-31 23:59:59.999999'`), microsecond (`.123456`, `.000001`), deterministic UTC timestamps (`timezone('UTC', TIMESTAMPTZ '2024-06-15 22:30:00.123456-04:00')` / `TIMESTAMP '2024-06-16 02:30:00.123456'`, avoiding DuckDB's host-`TZ`-dependent implicit `ICUToNaiveTimestamp` cast on bare `TIMESTAMPTZ` literals), and NULL temporal rows; verify server-side UTC instants via `oracle_query` using `TO_CHAR(ts_col, 'YYYY-MM-DD HH24:MI:SS.FF6')` and `TO_CHAR(SYS_EXTRACT_UTC(tstz_col), 'YYYY-MM-DD HH24:MI:SS.FF6')` / `TO_CHAR(SYS_EXTRACT_UTC(tsltz_col), 'YYYY-MM-DD HH24:MI:SS.FF6')`.
     - **Selective column rebind & geometric buffer growth**: with `SET oracle_array_size = 64;`, insert rows across multiple batches where `txt_col` grows from 10 bytes (`id 1..64`) to 300 bytes (`id 65..128`) and `clob_col` grows to 5000 bytes (`id 129..192`) while `num_col`, `bdbl_col`, `dt_col`, and `ts_col` keep fixed widths; verify exact read-back of `LENGTH(txt_col)`, `LENGTH(clob_col)`, `num_col`, and `ts_col` on rows from every growth phase (proves selective rebind never corrupts unchanged columns).
     - **Cross-chunk partial buffering & final `OCI_COMMIT_ON_SUCCESS` fusion**:
       - Reset stats (`oracle_debug_reset_stats()`) with `SET oracle_array_size = 64;`.
       - Insert 3 small partial chunks via `UNION ALL` (e.g., 10 rows + 15 rows + 20 rows = 45 rows `<= 64`): assert `COUNT(*) = 45`, `oracle_debug_counter('write_execute_calls') = 1`, and `oracle_debug_counter('max_write_iters') = 45` (proves partial chunks accumulated across `Sink()` calls and flushed in one fused `OCI_COMMIT_ON_SUCCESS` round-trip in `OracleWriteFinalize`).
       - Reset stats and insert 1024 rows (`range(1000, 2024)` at `oracle_array_size = 64` -> `16` batches, exercising sustained double-buffered async writes): assert `COUNT(*) = 1024`, `oracle_debug_counter('write_execute_calls') = 16`, and `oracle_debug_counter('max_write_iters') <= 64`.
       - Insert 0 rows (`INSERT INTO ora.write_fusion_probe (id) SELECT 99999 WHERE 1 = 0;`): assert clean success (`0` inserted) and unchanged row count.
     - Restore `SET oracle_array_size = 256;` and drop `write_fusion_probe`.
2. **`test/integration_tests/oracle/write_rollback.test` (live Oracle)**:
   - Before final `DROP TABLE write_rollback_behavior`, add two regression blocks:
     - **Single-batch `OCI_COMMIT_ON_SUCCESS` failure**: insert 5 rows including duplicate PK `1` (single batch `<= oracle_array_size`): assert `ORA-00001`, verify `COUNT(*) = 2` (only pre-existing rows `1` and `5000`), and verify a follow-up insert `(5001, 5001)` succeeds on the pooled session.
     - **Multi-batch async write rollback**: set `SET oracle_array_size = 64;` and insert 512 rows (`range(6000, 6512)`) where row `i = 6450` collides with PK `1` (`>= 8` batches activating the async write worker). Assert `ORA-00001` and verify `SELECT * FROM oracle_query(..., 'SELECT COUNT(*) FROM write_rollback_behavior WHERE id >= 6000')` returns `0` (matching `write_rollback.test:54`). Restore `SET oracle_array_size = 256;` and confirm a follow-up `INSERT INTO ora_rollback.write_rollback_behavior VALUES (7000, 7000)` and `SELECT` succeed.
3. **`test/integration_tests/test_connection_pool_lifecycle.test` (live Oracle)**:
   - Before final cleanup drops, add a zero-RTT read-only release check under `SET oracle_connection_cache = true; SET oracle_connection_limit = 1;`:
     - Insert marker row `10` into `pool_cache_state` (`ON COMMIT PRESERVE ROWS` GTT) via `oracle_execute` (which commits immediately and clears `transaction_dirty`).
     - Run 5 consecutive read-only queries alternating `oracle_query('ora', 'SELECT COUNT(*) FROM pool_cache_state')` and `SELECT COUNT(*) FROM ora.pool_failed_write;` — assert `pool_cache_state` retains its committed session row (`COUNT(*) >= 1`) and every read succeeds cleanly on the single pooled connection.
     - Trigger a failed `INSERT` into `ora.pool_failed_write` (duplicate PK) followed by a clean read (`SELECT COUNT(*) FROM ora.pool_failed_write` -> `0`) and a clean write (`INSERT INTO ora.pool_failed_write VALUES (42)` -> `COUNT(*) = 1`), proving `transaction_dirty` triggers rollback on failed DML while read-only releases leave the pooled session healthy.
     - Restore `SET oracle_connection_limit = 8;` before dropping test tables.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Cached `PlanInsert` + selective rebind | Pre-warmed table, strings growing `10B -> 300B -> 5000B` across `64`-row batches | Exact values on rebound text and unchanged numeric/date/timestamp columns |
| Binary `OCIDateTime` writes | Pre-1970, microsecond `.123456`/`.000001`, `timezone('UTC', TIMESTAMPTZ '2024-06-15 22:30:00.123456-04:00')`, NULLs | Exact Oracle `SYS_EXTRACT_UTC` instants under both UTC and `TZ=America/New_York` |
| Cross-chunk batching & commit fusion | 3 partial chunks totaling 45 rows (`oracle_array_size = 64`), 1024-row sustained write, 0-row insert | `write_execute_calls = 1` for 45 rows; `write_execute_calls = 16`, `max_write_iters <= 64` for 1024 rows; 0-row insert succeeds |
| Single-batch & async multi-batch rollback | PK collision in single batch and at row 450 of 512 (`oracle_array_size = 64`) | `ORA-00001` propagates; 0 partial rows committed; pooled session remains reusable |
| Zero-RTT read-only connection release | Repeated read checkouts + failed DML under `oracle_connection_limit = 1` | GTT session state stays intact across reads; failed write rolls back and pool stays healthy |

## Verification

- Offline unit check (safe during parallel Step 1 authoring): `make test-unit`
- Live Oracle verification (UTC + `TZ=America/New_York`): executed once at the Chapter 3 recovery checkpoint after `t01`–`t04` finish so parallel workers never race on `duckdb-oracle-test-db`.

## Acceptance Criteria

- [ ] `test/integration_tests/oracle/write.test` verifies cached `PlanInsert` metadata, geometric selective column rebind, binary `OCIDateTime` writes (deterministic UTC inputs), cross-chunk buffering (`write_execute_calls = 1` on 45-row multi-chunk insert), 1024-row sustained async write, and 0-row insert.
- [ ] `test/integration_tests/oracle/write_rollback.test` verifies single-batch `OCI_COMMIT_ON_SUCCESS` rollback and 512-row async multi-batch rollback (`SELECT * FROM oracle_query(...)`) with zero leaked rows and clean session reuse.
- [ ] `test/integration_tests/test_connection_pool_lifecycle.test` verifies read-only pooled checkouts preserve session health under `oracle_connection_limit = 1` and dirty writes roll back cleanly.
- [ ] Offline `make test-unit` exits `0`, and live UTC + `TZ=America/New_York` suites pass at the Chapter 3 recovery checkpoint.
