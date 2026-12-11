---
type: Task
id: "perf-benchmarks-fidelity-and-docs:t07"
chapter_id: perf-benchmarks-fidelity-and-docs
title: "Reproducible 6-Workload Oracle Benchmark Runner"
description: "Author executable scripts/benchmark_oracle.sh measuring median/p95 latency and throughput across all six target workloads against ./build/release/duckdb with optional JSON export and before/after speedup comparison."
status: draft
worksheet_format: compact
state: completed
priority: P1
verification_strategy: integration_acceptance
depends_on:
  - "perf-benchmarks-fidelity-and-docs:t04"
read_set:
  - "scripts/test_integration.sh:20-165"
  - "scripts/test_integration.sh:205-295"
  - "test/integration_tests/init_sql/01_setup.sql:1-22"
files:
  - scripts/benchmark_oracle.sh
tests: []
estimated_loc: 240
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
tags: [oracle, benchmarks, scripts, performance, testing]
sources:
  - id: integration-script
    resource: "repo:scripts/test_integration.sh"
    title: "Containerized Oracle Free 23ai integration test runner"
  - id: init-sql
    resource: "repo:test/integration_tests/init_sql/01_setup.sql"
    title: "Containerized Oracle test user bootstrap script"
  - id: research-perf
    resource: "repo:.agents/bundles/research/performance-20pct-optimization_20261211.md"
    title: "Maximum Non-Breaking Performance Optimization Audit (2x-10x+)"
completed_at: 2026-12-11T18:13:16Z
---

# Reproducible 6-Workload Oracle Benchmark Runner

## Objective & Scope Boundary

Create an executable, self-contained `scripts/benchmark_oracle.sh` benchmark runner that measures repeatable before/after latency and throughput across all six target workloads from the performance audit[^research-perf]. Run queries through `./build/release/duckdb` using either an existing Oracle connection or a disposable Oracle Free 23ai container[^integration-script][^init-sql]. Do not modify C++ code, `Makefile`, or existing scripts.

## Bounded Read Manifest

- `scripts/test_integration.sh:20-165`
- `scripts/test_integration.sh:205-295`
- `test/integration_tests/init_sql/01_setup.sql:1-22`

## Contracts & Edge Cases

1. **Script Hygiene & Lifecycle (`scripts/benchmark_oracle.sh`, executable `chmod +x`)**:
   - Use standard bash shebang, `set -euo pipefail`, and Google Shell Style Guide conventions matching `scripts/test_integration.sh`[^integration-script].
   - CLI flags:
     - `--conn <conn_str>` (optional external Oracle connection string; defaults to auto-starting a disposable `gvenzl/oracle-free:23-slim` container via `podman`/`docker` mounting `test/integration_tests/init_sql` on a free port in `11601..11700` with container name `duckdb-oracle-bench-db`, respecting `ORACLE_IMAGE` and `SKIP_BUILD=1`).
     - `--parallel-conn <conn_str>` (defaults to `duckdb_parallel/duckdb_parallel@//localhost:<port>/FREEPDB1` in disposable container mode or `--conn` in external mode).
     - `--duckdb-bin <path>` (default `./build/release/duckdb`, built via `make release` when missing and `SKIP_BUILD <> 1`).
     - `--iterations <N>` (default `5`), `--warmup <N>` (default `1`), `--rows <N>` (default `100000`, meeting `estimated_rows >= 100000` for parallel scans), `--write-rows <N>` (default `20000`).
     - `--json-out <path>` (write structured JSON metrics with git HEAD SHA, timestamp, row counts, and per-workload median/p95 ms + ops/sec or rows/sec, zero credentials).
     - `--compare <baseline.json>` (read a prior `--json-out` file via `python3` and print a `Speedup` column `baseline_median_ms / current_median_ms` for every workload).
     - `--keep-container`, `--help` / `-h`.
   - Register an `EXIT` trap that drops `bench_part` via `--parallel-conn`, drops `bench_bulk`, `bench_write`, and `bench_meta_01..bench_meta_25` via `--conn`, and stops/removes any disposable container unless `--keep-container` is set.
   - Never print raw connection strings or passwords to stdout, stderr, or `--json-out`.
2. **Fixture Setup (one-time before timed loops)**:
   - Create and populate:
     - `bench_bulk (id NUMBER(10) PRIMARY KEY, category VARCHAR2(16), val_num NUMBER(12,2), val_bdbl BINARY_DOUBLE, val_dt DATE, val_ts TIMESTAMP(6), val_tstz TIMESTAMP(6) WITH TIME ZONE, val_str VARCHAR2(64))` (`STORAGE (INITIAL 64K NEXT 64K)`, `rows` rows, stats gathered via `DBMS_STATS.GATHER_TABLE_STATS`).
     - `bench_part (id NUMBER(10), grp NUMBER(5), val_num NUMBER(12,2)) PARTITION BY HASH (id) PARTITIONS 4` under `--parallel-conn` (`rows` rows, stats gathered).
     - `bench_write (id NUMBER(10), val_num NUMBER(12,2), val_bdbl BINARY_DOUBLE, val_dt DATE, val_ts TIMESTAMP(6), val_str VARCHAR2(64))` (truncated before each timed write iteration).
     - `bench_meta_01` .. `bench_meta_25` (25 tables with 6 typed columns each, including `NOT NULL` constraints) for catalog scan timing.
3. **Six Timed Workloads (executed via `./build/release/duckdb` + `python3` high-resolution `time.perf_counter()` timing)**:
   1. **`warm_point_lookups`**: attach once, run 50 sequential point lookups (`SELECT id, val_num, val_str FROM ora.bench_bulk WHERE id = <k>`) inside one warm session; report median ms, p95 ms, and lookups/sec.
   2. **`bulk_single_stream_scan`**: `SET oracle_connection_limit = 1; SELECT SUM(id), SUM(val_num), COUNT(val_dt), COUNT(val_ts), COUNT(val_tstz), COUNT(val_str) FROM ora.bench_bulk;` (`SUM` prevents aggregate pushdown); report median ms and rows/sec.
   3. **`parallel_large_table_scan`**: on `--parallel-conn`, run `SELECT SUM(id), SUM(val_num) FROM ora_par.bench_part;` with `SET oracle_connection_limit = 4;` (and compare against `SET oracle_connection_limit = 1;` in a companion `parallel_large_table_scan_1t` metric); report median ms, rows/sec, and parallel speedup ratio.
   4. **`analytical_pushdown_and_join`**: run `LIMIT 50 OFFSET 100`, `TopN` (`ORDER BY val_num DESC NULLS LAST LIMIT 50`), `COUNT(*)`/`MIN`/`MAX` + `GROUP BY category`, `SELECT DISTINCT category`, recursive `OR` + `NOT IN` + `IN(150)` + `val_tstz` UTC `TIMESTAMP` filter, and local-probe `INNER JOIN` (50 keys) with `oracle_enable_pushdown = true` (and companion `analytical_pushdown_off` metric with `oracle_enable_pushdown = false`); report median ms and pushdown speedup ratio.
   5. **`batched_insert_write`**: `TRUNCATE TABLE bench_write` before each iteration, then time `INSERT INTO ora.bench_write SELECT i, (i % 1000) + 0.25, i * 1.5, DATE '2024-01-01', TIMESTAMP '2024-06-15 12:34:56.123456', 'bench-row-' || i::VARCHAR FROM range(1, <write_rows> + 1) t(i);`; report median ms and rows/sec.
   6. **`catalog_attach_and_show_tables`**: time `SELECT oracle_clear_cache(); ATTACH ... AS ora_meta; SELECT COUNT(*) FROM duckdb_tables() WHERE database_name = 'ora_meta'; SELECT COUNT(*) FROM duckdb_columns() WHERE database_name = 'ora_meta'; DETACH ora_meta;`; report median ms.
4. **Output Contract**:
   - Print a clean Markdown summary table (`Workload | Median (ms) | P95 (ms) | Throughput | Notes` plus `Baseline (ms) | Speedup` when `--compare` is provided).
   - Return exit code `0` on full pass and non-zero if any SQL query or DuckDB process fails (never silently ignore query errors).

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Shell syntax & help check | `bash -n scripts/benchmark_oracle.sh && ./scripts/benchmark_oracle.sh --help` | Exit `0`, prints usage and all CLI flags |
| Live 6-workload container smoke run | `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/benchmark_oracle.sh --iterations 2 --warmup 1 --rows 100000 --write-rows 5000 --json-out /tmp/bench_a.json` | Exit `0`, prints all 6 workloads, writes valid JSON with zero credentials, cleans up container |
| Baseline comparison check | `./scripts/benchmark_oracle.sh ... --compare /tmp/bench_a.json` | Exit `0`, prints `Baseline (ms)` and `Speedup` columns |

## Verification

- Syntax and CLI check: `bash -n scripts/benchmark_oracle.sh && test -x scripts/benchmark_oracle.sh && ./scripts/benchmark_oracle.sh --help`
- Live container benchmark check: `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/benchmark_oracle.sh --iterations 2 --warmup 1 --rows 100000 --write-rows 5000`

## Acceptance Criteria

- [x] `scripts/benchmark_oracle.sh` is executable, passes `bash -n`, supports `--conn`, `--parallel-conn`, `--duckdb-bin`, `--iterations`, `--warmup`, `--rows`, `--write-rows`, `--json-out`, `--compare`, `--keep-container`, and `--help`, and never logs credentials.
- [x] All six workloads (`warm_point_lookups`, `bulk_single_stream_scan`, `parallel_large_table_scan`, `analytical_pushdown_and_join`, `batched_insert_write`, `catalog_attach_and_show_tables`) run cleanly against `./build/release/duckdb` with table and container cleanup on `EXIT`.
- [x] Both verification commands exit `0`.

## Notes & Discoveries

- Host checkouts created with restrictive umask (`0750` on `test/integration_tests/init_sql`) prevent the Oracle container user (`uid=54321(oracle)`) from listing a directly bind-mounted `/container-entrypoint-initdb.d`, silently skipping `01_setup.sql` and leaving `duckdb_parallel` uncreated (`ORA-01017`). `scripts/benchmark_oracle.sh` stages `test/integration_tests/init_sql/*.sql` into a `mktemp -d` directory (`0755` dir, `0644` files) mounted read-only and removes the staging directory on `EXIT`. Note that `scripts/test_integration.sh` mounts `test/integration_tests/init_sql` directly and may encounter the same host-umask issue on `0750` checkouts.
- `DBMS_STATS.GATHER_TABLE_STATS(..., estimate_percent => 100)` is used during fixture setup so `bench_part` always records exact `NUM_ROWS = rows`, avoiding `AUTO_SAMPLE_SIZE` estimates falling just below the `100000`-row parallel `AS OF SCN` scan threshold.
- Live smoke verification (`--iterations 2 --warmup 1 --rows 100000 --write-rows 5000` on `gvenzl/oracle-free:23-slim-faststart`) measured `parallel_large_table_scan` at `1.82x-2.06x` (`AS OF SCN`, ~`3.75M-4.05M rows/s`), `analytical_pushdown_and_join` at `4.22x-4.39x` vs `oracle_enable_pushdown = false`, `bulk_single_stream_scan` at `725k-803k rows/s`, and `batched_insert_write` at `237k-250k rows/s`.
