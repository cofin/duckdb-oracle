---
type: Spec
flow_id: max-performance-tuning
parent_flow: max-performance-tuning
chapter_id: perf-benchmarks-fidelity-and-docs
title: "Fidelity Regression Tests, 6-Workload Benchmark Runner & OKF Knowledge Synchronization"
description: "Verify binary OCI defines, async prefetch, OptimizerExtension and dynamic pushdown, write commit fusion, zero-RTT pool release, parallel AS OF SCN scans, and catalog batching through canonical tests, a reproducible 6-workload benchmark runner, and synchronized OKF v0.3 knowledge chapters."
status: draft
state: completed
planning_status: complete
depends_on_chapters:
  - zero-rtt-pool-catalog-and-binary-scans
  - write-pipeline-optimizer-and-parallel-scans
replan_trigger: null
current_task: null
planning_quality: standard
planning_degraded_reason: null
kind: Spec
parent_prd: null
plan_revision: 1
plan_commit: db141fb
state_revision: 1
last_reviewed_commit: 66879cd
generated:
  by: "agent:bb-planner"
  at: "2026-12-11T01:58:00Z"
created_at: "2026-12-11T01:58:00Z"
tags: [oracle, performance, testing, benchmarks, okf, fidelity]
sources:
  - id: research-perf
    resource: "repo:.agents/bundles/research/performance-20pct-optimization_20261211.md"
    title: "Maximum Non-Breaking Performance Optimization Audit (2x-10x+)"
  - id: test-rules
    resource: "repo:test/AGENTS.md"
    title: "Canonical SQLLogicTest placement and public-seam testing rules"
  - id: tuning-tests
    resource: "repo:test/unit_tests/oracle/test_tuning_settings.test"
    title: "Pinned default assertions for all nine Oracle tuning settings"
  - id: type-conv-test
    resource: "repo:test/integration_tests/oracle/type_conversion.test"
    title: "Read-path type conversion integration baseline"
  - id: streaming-test
    resource: "repo:test/integration_tests/oracle/streaming.test"
    title: "Streaming fetch and write instrumentation assertions"
  - id: pushdown-test
    resource: "repo:test/integration_tests/oracle/pushdown.test"
    title: "Projection and filter pushdown integration baseline"
  - id: write-test
    resource: "repo:test/integration_tests/oracle/write.test"
    title: "Attached INSERT integration baseline"
  - id: rollback-test
    resource: "repo:test/integration_tests/oracle/write_rollback.test"
    title: "Statement-atomic write rollback integration baseline"
  - id: pool-test
    resource: "repo:test/integration_tests/test_connection_pool_lifecycle.test"
    title: "Connection pool lifecycle and session cleanup baseline"
  - id: init-sql
    resource: "repo:test/integration_tests/init_sql/01_setup.sql"
    title: "Containerized Oracle test user bootstrap script"
  - id: partition-test
    resource: "repo:test/integration_tests/oracle/partition_pruning.test"
    title: "Partition metadata and pruning integration baseline"
  - id: metadata-test
    resource: "repo:test/integration_tests/oracle/metadata.test"
    title: "Catalog metadata, lazy loading, and constraint integration baseline"
  - id: integration-script
    resource: "repo:scripts/test_integration.sh"
    title: "Containerized Oracle Free 23ai integration test runner"
  - id: oci-arch
    resource: "repo:.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md"
    title: "OKF Oracle OCI subsystem architecture knowledge"
  - id: ddb-arch
    resource: "repo:.agents/bundles/knowledge/architecture/duckdb-extension-architecture.md"
    title: "OKF DuckDB extension architecture knowledge"
  - id: oci-batch
    resource: "repo:.agents/bundles/knowledge/patterns/oci-batch-operations.md"
    title: "OKF OCI batch fetch and bind pattern knowledge"
  - id: ddb-pushdown
    resource: "repo:.agents/bundles/knowledge/patterns/duckdb-pushdown.md"
    title: "OKF DuckDB pushdown optimization knowledge"
  - id: ddb-write
    resource: "repo:.agents/bundles/knowledge/patterns/duckdb-write-pipeline.md"
    title: "OKF DuckDB write pipeline knowledge"
  - id: adr-001
    resource: "repo:.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md"
    title: "ADR-001: In-tree OCI C ABI declarations and lazy runtime dynamic loading"
  - id: adr-002
    resource: "repo:.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md"
    title: "ADR-002: Configurable unconstrained NUMBER mapping and decimal text write binding"
  - id: oci-api-cpp
    resource: "repo:src/oracle_oci_api.cpp::EnsureOCILoaded"
    title: "Lazy runtime OCI symbol resolver"
  - id: table-entry
    resource: "repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetStatistics"
    title: "Attached table statistics seam"
  - id: debug-stats
    resource: "repo:src/oracle_debug_stats.cpp::OracleDebugRecordFetch"
    title: "Oracle debug instrumentation counters"
---

# Fidelity Regression Tests, 6-Workload Benchmark Runner & OKF Knowledge Synchronization

<!-- truth: start -->
- Chapter 3 proves Chapters 1 and 2 end to end through canonical `test/unit_tests/` and `test/integration_tests/` suites without creating standalone audit test files or altering C++ production code[^test-rules][^research-perf].
- Offline unit tests in `test/unit_tests/oracle/test_tuning_settings.test` verify all nine pinned tuning defaults, lock-free atomic `oracle_debug_counter` keys, and non-Oracle `OptimizerExtension` safety with zero Instant Client installed[^tuning-tests][^debug-stats].
- Live Oracle 23ai regressions cover binary `SQLT_INT`/`BFLOAT`/`BDOUBLE`/`DAT`/`NUM` and `OCIDateTime` edge cases (under UTC and `TZ=America/New_York`), direct `VECTOR` reads, async prefetch teardown, and `streaming.test` bounds[^type-conv-test][^streaming-test]. Additional suites cover `OptimizerExtension` (`LIMIT`, `TopN`, aggregates, `DISTINCT`), expanded/dynamic pushdown, write commit fusion, rollback, zero-RTT pool release, zero-RTT `GetStatistics()`, and parallel `AS OF SCN` scans with unprivileged fallback[^pushdown-test][^write-test][^partition-test][^metadata-test].
- `scripts/benchmark_oracle.sh` measures repeatable before/after latency and throughput across all six target workloads using either an active connection or a disposable Oracle Free 23ai container[^integration-script][^research-perf].
- Ten OKF `v0.3` knowledge documents are synchronized with live `main` code so `bb validate --okf --strict --workspace . --json` reports zero errors while preserving ADR-001 and ADR-002 invariants[^oci-arch][^ddb-arch][^oci-batch][^ddb-pushdown][^ddb-write][^adr-001][^adr-002].
- Execution runs in two steps: `t01`..`t06` run in parallel on separate files (using offline `make test-unit` per task to avoid racing on the shared `duckdb-oracle-test-db` container), followed by `t07` and one consolidated UTC + `TZ=America/New_York` `./scripts/test_integration.sh` chapter recovery check[^init-sql].
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 Chapter Scope & Upstream Dependencies

This chapter closes the `max-performance-tuning` flow on `main` (DuckDB `v2.0.1`, C++17) after Chapters 1 (`zero-rtt-pool-catalog-and-binary-scans`) and 2 (`write-pipeline-optimizer-and-parallel-scans`) land on top of `encoding-reliability-and-cleanup`[^research-perf]. It fulfills root requirements **R10** and **R11**:

- **R10 (Fidelity, Concurrency & Regression Verification)**:
  - Strengthen offline unit tests (`test/unit_tests/oracle/test_tuning_settings.test`) for pinned defaults, atomic debug counter reset/read/error behavior, and local DuckDB query safety with `OracleOptimizerExtension` active[^tuning-tests][^debug-stats].
  - Expand `test/integration_tests/oracle/type_conversion.test` and `streaming.test` for native binary defines (`SQLT_INT`, `SQLT_BFLOAT`, `SQLT_BDOUBLE`, `SQLT_DAT`, `SQLT_NUM`, `OCIDateTime`), direct `VECTOR` `ListVector` reads, sustained async prefetch, `OCIStmtExecute(iters)` early teardown, and preserved `streaming.test` instrumentation bounds[^type-conv-test][^streaming-test].
  - Expand `test/integration_tests/oracle/pushdown.test` for `OptimizerExtension` (`LIMIT`, `TopN`, `COUNT(*)`, `COUNT(col)`, `MIN`, `MAX`, `GROUP BY`, `DISTINCT`), recursive `OR` (with `''` guard), NULL-safe `NOT IN`, `IN(150)` / `IN(1005)` fallback, UTC `TIMESTAMP_TZ`, and dynamic HashJoin semi-join bounds[^pushdown-test].
  - Expand `test/integration_tests/oracle/write.test`, `write_rollback.test`, and `test/integration_tests/test_connection_pool_lifecycle.test` for cached `PlanInsert` metadata, selective column rebind, binary `OCIDateTime` writes, cross-chunk batching, final `OCI_COMMIT_ON_SUCCESS` fusion, async multi-batch write rollback, and zero-RTT read-only connection release[^write-test][^rollback-test][^pool-test].
  - Add idempotent secondary user `duckdb_parallel` (with `SELECT ON SYS.V_$DATABASE` and `EXECUTE ON SYS.DBMS_FLASHBACK`, leaving `duckdb_test` unprivileged) in `test/integration_tests/init_sql/01_setup.sql`, verify active parallel `AS OF SCN` partition/`ROWID` parity and unprivileged fallback in `partition_pruning.test`, and verify single-connection `ATTACH`, `user_*`/`all_*` owner routing, bulk `OracleSchemaEntry::Scan()`, and zero-RTT `GetStatistics()` in `metadata.test`[^init-sql][^partition-test][^metadata-test][^table-entry].
- **R11 (Reproducible Benchmark Suite & OKF Knowledge Sync)**:
  - Add executable `scripts/benchmark_oracle.sh` measuring latency and throughput across all six workloads with optional JSON export and baseline comparison[^integration-script][^research-perf].
  - Synchronize the six OKF knowledge documents (`oracle-oci-subsystem.md`, `duckdb-extension-architecture.md`, `oci-batch-operations.md`, `duckdb-pushdown.md`, `duckdb-write-pipeline.md`, `adr-001-in-tree-oci-c-abi-lazy-loading.md`) with live code and valid `repo:` URIs[^oci-arch][^ddb-arch][^oci-batch][^ddb-pushdown][^ddb-write][^adr-001].

### 1.2 Public Seams & Invariants Preserved

- Every test runs exclusively through public SQL seams (`ATTACH`, `CREATE SECRET`, `oracle_scan`, `oracle_query`, `oracle_execute`, `INSERT INTO`, `oracle_clear_cache`, `oracle_debug_*`, `duckdb_tables()`, `duckdb_columns()`)[^test-rules].
- `duckdb_test` remains unprivileged (no DBA, `V$INSTANCE`, `V$DATABASE`, or `DBMS_FLASHBACK` grants) so non-DBA version fallback and parallel single-thread fallback stay verified in CI[^init-sql].
- All nine tuning defaults, `streaming.test` fetch/write bounds, ADR-001 zero-SDK lazy loading, and ADR-002 decimal text float writes remain untouched[^tuning-tests][^streaming-test][^adr-001][^adr-002].
- Every integration test section appends cleanly alongside prerequisite `encoding-reliability-and-cleanup` assertions using unique table names and full cleanup drops.

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Concrete Test, Benchmark & Knowledge Contracts

1. **Binary Scan Defines, `OCIDateTime`, `VECTOR`, Async Prefetch & Offline Defaults (`t01`)**:
   - `test/unit_tests/oracle/test_tuning_settings.test`: keep the nine pinned default assertions (`true, 1024, 0, 256, true, true, 8, 30000, 20`) and `oracle_number_as = 'DOUBLE'`. Add offline assertions for `oracle_debug_reset_stats()`, all 11 atomic `oracle_debug_counter(...)` keys returning `0`, unknown counter `Invalid Input Error`, and `oracle_debug_last_query() = ''`. Run local `range(20)` queries covering `LIMIT`/`OFFSET`, `ORDER BY ... LIMIT`, `COUNT(*)`/`MIN`/`MAX`/`GROUP BY`, `SELECT DISTINCT`, `OR`, `NOT IN`, and `INNER JOIN` with `LOAD oracle` active[^tuning-tests][^debug-stats].
   - `test/integration_tests/oracle/type_conversion.test`: add tables `bin_num_fidelity`, `bin_dt_fidelity`, and `bin_vec_batch`. Test `SQLT_INT` (64-bit extremes, all-valid `memcpy` batch, mixed NULL batch), `SQLT_BFLOAT`/`SQLT_BDOUBLE` (`NaN`, `Infinity`, `-Infinity`, `-0.0`), and `SQLT_DAT` (`1900-01-01`, `1969-12-31 23:59:59`, `2024-02-29`, `9999-12-31`, NULLs). Test `SQLT_NUM` (zero, `-0.0`, `DECIMAL(4,2)`, `DECIMAL(9,2)`, `DECIMAL(18,4)`, 38-digit positive and 21-byte negative `DECIMAL(38,0)` omitting trailing `0x66`, negative scale `NUMBER(10,-2)`, `scale > precision` `NUMBER(2,5)`, overflow error, all `oracle_number_as` modes). Also test `OCIDateTime` `TIMESTAMP`/`TZ`/`LTZ` (pre-1970, microseconds `.000001`/`.123456`/`.999999`, offsets `+05:30`/`-04:00`/`+14:00`, mixed NULLs) and multi-row `VECTOR` `ListVector` reads[^type-conv-test][^adr-002].
   - `test/integration_tests/oracle/streaming.test`: preserve all existing fetch/write counter assertions (`write_execute_calls >= 4`, `max_write_iters <= 3`, `fetch_calls >= 4`, `max_rows_per_fetch <= 3`). Add sustained multi-batch (`>= 25` rows at `oracle_array_size = 3`, activating async prefetch after `full_batches >= 2`) and early-termination `LIMIT 7` scans over `oracle_query(...)` (stopping mid-stream while background prefetch is in flight). Verify worker thread join, subsequent pooled connection reuse, and zero `OptimizerExtension` rewrites on raw `oracle_query` SQL[^streaming-test].
2. **`OptimizerExtension`, Expanded Filter & Dynamic HashJoin Pushdown (`t02`)**:
   - `test/integration_tests/oracle/pushdown.test`: add parity assertions (`ora_pushdown_on` vs `ora_pushdown_off`) and `oracle_debug_last_query()` SQL checks covering:
     - `LogicalLimit` (`LIMIT 2`, `LIMIT 2 OFFSET 1`, `LIMIT 0`, `OFFSET 10`) on attached tables and `oracle_scan`, leaving `oracle_query` raw SQL unmodified.
     - `LogicalTopN` (`ASC NULLS FIRST`, `ASC NULLS LAST`, `DESC NULLS FIRST`, `DESC NULLS LAST`, multi-key `ORDER BY`, plus `CLOB` / `oracle_number_as = 'VARCHAR'` fallback).
     - `LogicalAggregate` & `LogicalDistinct` (`COUNT(*)`, `COUNT(note)`, `MIN`, `MAX`, `GROUP BY`, empty-table aggregates, `SELECT DISTINCT` with NULL, plus `SUM` and `COUNT(DISTINCT)` fallback).
     - Recursive `CONJUNCTION_OR` with `''` guard (`category = 'alpha' OR category = ''`), NULL-safe `COMPARE_NOT_IN` excluding NULL rows, `IN(150)` pushed and `IN(1005)` fallback, UTC `TIMESTAMP_TZ` comparison pushdown, and local temp-table `INNER JOIN` dynamic semi-join bounds while preserving residual `WHERE category = ''` filtering under `filter_pushdown = true`[^pushdown-test].
3. **Write Fusion, Cross-Chunk Batching, Rollback & Zero-RTT Pool Release (`t03`)**:
   - `test/integration_tests/oracle/write.test`: verify cached `PlanInsert` metadata and geometric buffer growth (`10B` -> `200B` -> `5000B`) with selective column rebind alongside unchanged numeric, date, and vector columns. Verify binary `OCIDateTime` `TIMESTAMP`/`TZ`/`LTZ` writes (pre-1970, microseconds, non-UTC offsets, NULLs) through Oracle `SYS_EXTRACT_UTC`. Also verify cross-chunk partial buffering with `oracle_array_size = 64` (`max_write_iters <= 64`), single-batch `OCI_COMMIT_ON_SUCCESS` fusion, sustained `1024`-row multi-batch async writes, and 0-row empty `INSERT`[^write-test][^adr-002].
   - `test/integration_tests/oracle/write_rollback.test`: add single-batch `OCI_COMMIT_ON_SUCCESS` `ORA-00001` failure check and sustained `512`-row (`oracle_array_size = 64`, `>= 8` batches activating async write worker) late-batch `ORA-00001` failure check proving zero partial commits and full session reusability[^rollback-test].
   - `test/integration_tests/test_connection_pool_lifecycle.test`: verify repeated read-only `oracle_query` and attached scans under `oracle_connection_limit = 1` keep `pool_cache_state` GTT (`ON COMMIT PRESERVE ROWS`) intact without spurious rollbacks, while uncommitted/failed writes mark `transaction_dirty` and roll back cleanly[^pool-test].
4. **Parallel `AS OF SCN` Scans, Unprivileged Fallback & Catalog Statistics (`t04`)**:
   - `test/integration_tests/init_sql/01_setup.sql`: add idempotent user `duckdb_parallel` (`CREATE SESSION`, `CREATE TABLE`, `QUOTA UNLIMITED ON USERS`, `GRANT SELECT ON SYS.V_$DATABASE`, `GRANT EXECUTE ON SYS.DBMS_FLASHBACK`) while leaving `duckdb_test` unprivileged[^init-sql].
   - `test/integration_tests/oracle/partition_pruning.test`: create `100000`-row 4-partition `parallel_part_probe` and multi-extent `parallel_rowid_probe` with `DBMS_STATS.GATHER_TABLE_STATS` under `duckdb_parallel`, run `SELECT SUM(id), COUNT(id), MIN(id), MAX(id)` (`SUM` keeps aggregate local so parallel scan activates) comparing `oracle_connection_limit = 4` vs `1` and asserting `AS OF SCN` with `PARTITION (` and `ROWID BETWEEN CHARTOROWID(` in `oracle_debug_last_query()`; run an identical `100000`-row partitioned table query as unprivileged `duckdb_test` proving silent single-thread fallback with zero errors; confirm `LIMIT` / `ORDER BY` stays single-threaded and exact[^partition-test].
   - `test/integration_tests/oracle/metadata.test`: test single-connection `ATTACH` with `user_*` (`DUCKDB_TEST`) vs `all_*` (`current_schema 'SYS'`), bulk `OracleSchemaEntry::Scan()` across normal + `NOT NULL` + `VECTOR` + mixed-case `"MixedCaseMeta"` tables, and zero-RTT `OracleTableEntry::GetStatistics()` (`WHERE id IS NULL` on `NOT NULL` column returns `0` with `oracle_debug_counter('fetch_calls') = 0` while nullable `label IS NULL` scans Oracle and returns `1`)[^metadata-test][^table-entry].
5. **OKF `v0.3` Knowledge Synchronization (`t05`, `t06`)**:
   - `t05` updates `architecture/oracle-oci-subsystem.md`, `patterns/oci-batch-operations.md`, `domains/oracle-oci.md`, `decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md`, and `decisions/adr-002-oracle-number-mapping.md`. Document `29` lazy OCI symbols, `OCI_ATTR_TRANSACTION_IN_PROGRESS` (`484`, 4-byte `ub4`), `transaction_dirty`, `OCIDateTimeArray`, binary defines (`SQLT_INT`/`BFLOAT`/`BDOUBLE`/`DAT`/`NUM`), OR-reduction `memcpy`, direct `VECTOR` decoding, `OCIStmtExecute(iters = fetch_size)`, double-buffered async prefetch/write, final-batch `OCI_COMMIT_ON_SUCCESS`, 256-row metadata fetch, atomic stats, valid `repo:` URIs, and updated `verified[]`[^oci-arch][^oci-batch][^adr-001][^oci-api-cpp].
   - `t06` updates `architecture/duckdb-extension-architecture.md`, `domains/duckdb-extension.md`, `patterns/duckdb-pushdown.md`, `patterns/duckdb-write-pipeline.md`, and `gotchas/type-fidelity-limitations.md` for DuckDB `v2.0.1` (`v0.3.3`). Document `OracleOptimizerExtension`, `filter_pushdown = true` with static filter lifting and dynamic HashJoin bounds, and expanded `OR`/`NOT IN`/`IN <= 1000`/`TIMESTAMP_TZ` pushdown. Cover `OracleInitLocal` parallel `AS OF SCN` scans, zero-RTT `GetStatistics()`, `InitializeMetadata()`, `user_*` routing, and bulk schema scans. Also document cached `PlanInsert`, selective rebind, binary `OCIDateTime` writes, off-lock formatting, cross-chunk batching, final `OCI_COMMIT_ON_SUCCESS` fusion, async writes, updated `SinkFormatted` URIs, and refreshed `verified[]`[^ddb-arch][^ddb-pushdown][^ddb-write].
6. **Reproducible 6-Workload Benchmark Runner (`t07`)**:
   - Author executable `scripts/benchmark_oracle.sh` following Google Shell Style Guide and `scripts/test_integration.sh` container lifecycle conventions[^integration-script]. Run all six workloads (`warm_point_lookups`, `bulk_single_stream_scan`, `parallel_large_table_scan`, `analytical_pushdown_and_join`, `batched_insert_write`, `catalog_attach_and_show_tables`) against `./build/release/duckdb`. Emit a Markdown summary table with optional JSON export (`--json-out`) and baseline comparison (`--compare <baseline.json>`), clean up tables and containers on `EXIT`, and never log credentials[^research-perf].

### 2.2 Non-Goals

- Editing any C++ production source files under `src/` or `CMakeLists.txt` (owned by Chapters 1 and 2).
- Creating standalone remediation or audit test files outside canonical `test/unit_tests/` and `test/integration_tests/` suites[^test-rules].
- Adding Python test frameworks (`pytest`, `pytest-databases`) or third-party benchmark dependencies.
- Modifying `description.yml`, creating Git tags, or mutating `.clang-format` / `.clang-tidy` / `.editorconfig` symlinks.
- Editing project-local skills under `.agents/skills/` (refreshed during closeout `/black_belt_studio:learn` after implementation commits land).

### 2.3 Failure Modes & Edge-Case Invariants

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| Aggregate pushdown suppresses parallel scan in `partition_pruning.test` or `benchmark_oracle.sh` | Running `SELECT COUNT(*)` alone triggers `OptimizerExtension` aggregate pushdown (`MaxThreads() = 1`) | Use `SELECT SUM(id), COUNT(id), MIN(id), MAX(id)` (`SUM` is not pushed by `OptimizerExtension`) so DuckDB runs a full parallel `AS OF SCN` scan |
| Granting `V$DATABASE` / `DBMS_FLASHBACK` to `duckdb_test` breaks unprivileged fallback coverage | Elevating the primary test user in `01_setup.sql` | Keep `duckdb_test` unprivileged and add a dedicated `duckdb_parallel` user in `01_setup.sql` so both privileged parallel scans and unprivileged fallback execute in every CI run |
| `GetStatistics()` test passes even if `NOT NULL` statistics are ignored | Checking only `SELECT COUNT(*) ... WHERE id IS NULL = 0` | Reset stats (`oracle_debug_reset_stats()`) before `WHERE id IS NULL` and assert `oracle_debug_counter('fetch_calls') = 0`, proving `StatisticsPropagator` folded `EMPTY_RESULT` with zero Oracle fetches |
| Non-UTC timezone bugs escape UTC CI runners | Running `OCIDateTime` tests only under default `TZ=UTC` | Require `TZ=America/New_York` verification pass in `t01` and `t03` alongside default `make integration` |
| Stale `repo:` URIs or mismatched OCI counts fail `bb validate --okf --strict` | Keeping dead `OCIInitClient` / `OraclePushdownFilterSet` URIs or outdated symbol counts (`22` instead of `29`) | Verify every `repo:` URI against live `src/` files and run `bb validate --okf --strict --workspace . --json` in `t05` and `t06` |
| Benchmark script leaves tables, containers, or plaintext passwords behind | Script exits mid-run or logs raw connection strings | Register an `EXIT` trap dropping `bench_*` tables and stopping disposable containers; redact credentials from stdout and `--json-out` |

### 2.4 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Canonical SQLLogicTest suites + secondary `duckdb_parallel` bootstrap user + bash/DuckDB-CLI benchmark runner** | Extend existing `repo:test/unit_tests/oracle/test_tuning_settings.test` and `repo:test/integration_tests/oracle/{type_conversion,streaming,pushdown,write,write_rollback,partition_pruning,metadata}.test` plus `repo:test/integration_tests/test_connection_pool_lifecycle.test`; add `duckdb_parallel` in `repo:test/integration_tests/init_sql/01_setup.sql`; build standalone `scripts/benchmark_oracle.sh` modeled on `repo:scripts/test_integration.sh` | High — exercises real DuckDB plans, OCI wire transport, parallel snapshots, and unprivileged fallback through public SQL surfaces | High — each test lives in its owning subsystem file with zero shared files across `t01`..`t06` and zero new dependencies | `1` new shell script (`scripts/benchmark_oracle.sh`) | Chosen: follows `test/AGENTS.md`, preserves unprivileged `duckdb_test` coverage, runs both parallel and fallback paths in one container, and keeps benchmarks reproducible with `./build/release/duckdb` |
| **Option 2: Standalone C++ Catch2 / GoogleTest harness + Python `pytest` benchmark suite** | Add C++ unit-test binaries calling internal `src/oracle_type_conversion.cpp` / `src/oracle_optimizer.cpp` helpers directly plus a Python benchmark script using `duckdb` Python bindings | Medium — reaches internal helpers directly but adds CMake targets and Python environment drift | Low — duplicates test execution infrastructure outside `repo:test/AGENTS.md` and `repo:scripts/test_integration.sh` | `3+` adapters (CMake test target, Python venv, custom SQL fixture loader) | Rejected: violates `test/AGENTS.md` public-seam SQLLogicTest convention and introduces Python packaging dependencies |
| **Option 3: Grant `V$DATABASE` / `DBMS_FLASHBACK` directly to `duckdb_test` and omit dedicated benchmark script** | Modify `duckdb_test` grants in `repo:test/integration_tests/init_sql/01_setup.sql` and embed ad hoc timing queries in `repo:test/integration_tests/oracle/streaming.test` | Low — collapses privileged and unprivileged identities and mixes timing noise into pass/fail CI tests | Low — silently drops unprivileged fallback coverage and risks flaky CI timing failures | `0` new scripts, but degrades test isolation | Rejected: breaks non-DBA fallback verification and fails R11's reproducible 6-workload benchmark requirement |

## 3. Documentation & OKF Knowledge Plan

- `[0/10 files documented]` `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md`, `patterns/oci-batch-operations.md`, `decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md`, `domains/oracle-oci.md`, and `decisions/adr-002-oracle-number-mapping.md` (`t05`) — document `29` lazy OCI symbols, `OCI_ATTR_TRANSACTION_IN_PROGRESS` (`484`), `transaction_dirty`, `OCIDateTimeArray`, binary defines (`SQLT_INT`/`BFLOAT`/`BDOUBLE`/`DAT`/`NUM`), OR-reduction `memcpy`, direct `VECTOR` decoding, `OCIStmtExecute(iters = fetch_size)`, double-buffered async prefetch/write, final-batch `OCI_COMMIT_ON_SUCCESS`, 256-row metadata fetch, and atomic stats.
- `[0/10 files documented]` `.agents/bundles/knowledge/architecture/duckdb-extension-architecture.md`, `patterns/duckdb-pushdown.md`, `patterns/duckdb-write-pipeline.md`, `domains/duckdb-extension.md`, and `gotchas/type-fidelity-limitations.md` (`t06`) — document `OracleOptimizerExtension` (`LIMIT`, `TopN`, aggregates, `DISTINCT`), `filter_pushdown = true` with static filter lifting and dynamic join bounds, and `OracleInitLocal` parallel `AS OF SCN` scans. Also cover zero-RTT `GetStatistics()`, `InitializeMetadata()`, `user_*` routing, bulk schema scans, cached `PlanInsert` metadata, selective rebind, binary `OCIDateTime` writes, off-lock formatting, cross-chunk batching, final `OCI_COMMIT_ON_SUCCESS` fusion, async multi-batch writes, and updated `SinkFormatted` URIs.
- Note: project-local skills under `.agents/skills/` (including `review-duckdb-extension/references/false-positive-suppressions.md` `FP-DDB-01`) are refreshed during closeout `/black_belt_studio:learn` once implementation commits land.

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Task | Verification Strategy | Canonical Check |
| --- | --- | --- | --- |
| R10 (Binary `SQLT_INT`/`BFLOAT`/`BDOUBLE`/`DAT`/`NUM`, `OCIDateTime`, `VECTOR`, async prefetch, `streaming.test` bounds, pinned offline defaults) | `perf-benchmarks-fidelity-and-docs:t01` | `integration_acceptance` | `make test-unit` and `TZ=America/New_York SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh` |
| R10 (`LIMIT`, `TopN`, `COUNT`/`MIN`/`MAX`/`DISTINCT`, recursive `OR`, NULL-safe `NOT IN`, `IN(150)`, UTC `TIMESTAMP_TZ`, dynamic HashJoin bounds) | `perf-benchmarks-fidelity-and-docs:t02` | `integration_acceptance` | `make test-unit` and `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh` |
| R10 (Write commit fusion, cross-chunk batching, cached `PlanInsert`, selective rebind, binary `OCIDateTime` writes, async rollback, zero-RTT pool release) | `perf-benchmarks-fidelity-and-docs:t03` | `integration_acceptance` | `make test-unit` and `TZ=America/New_York SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh` |
| R10 (Parallel `AS OF SCN` partition/`ROWID` parity, unprivileged fallback, single-connection `ATTACH`, `user_*` routing, bulk scan, zero-RTT `GetStatistics()`) | `perf-benchmarks-fidelity-and-docs:t04` | `integration_acceptance` | `make test-unit` and `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh` |
| R11 (OKF OCI architecture, batch operations, domain, ADR-001, and ADR-002 synchronization) | `perf-benchmarks-fidelity-and-docs:t05` | `documentation_validation` | `bb validate --okf --strict --workspace . --json` and `bb design check .agents/bundles/knowledge` |
| R11 (OKF DuckDB extension architecture, domain, pushdown, write pipeline, and fidelity synchronization) | `perf-benchmarks-fidelity-and-docs:t06` | `documentation_validation` | `bb validate --okf --strict --workspace . --json` and `bb design check .agents/bundles/knowledge` |
| R11 (Reproducible 6-workload benchmark runner with JSON export and baseline comparison) | `perf-benchmarks-fidelity-and-docs:t07` | `integration_acceptance` | `bash -n scripts/benchmark_oracle.sh`, `./scripts/benchmark_oracle.sh --help`, and live container run |

## 5. Implementation Plan

- [x] [f2d9284] t01 — Binary Scan Defines, OCIDateTime, VECTOR, Async Prefetch & Offline Pinned Defaults (tasks/t01-binary-scan-async-and-offline-tests.md)
- [x] [f2d9284] t02 — OptimizerExtension, Expanded Filter & Dynamic HashJoin Pushdown Regression Tests (tasks/t02-optimizer-and-pushdown-tests.md)
- [x] [f2d9284] t03 — Write Commit Fusion, Cross-Chunk Batching, Rollback & Zero-RTT Pool Release Tests (tasks/t03-write-fusion-rollback-and-pool-tests.md)
- [x] [f2d9284] t04 — Parallel AS OF SCN Scan Parity, Unprivileged Fallback & Catalog Metadata/Statistics Tests (tasks/t04-parallel-scn-and-catalog-metadata-tests.md)
- [x] [f2d9284] t05 — OKF Knowledge Sync: OCI Subsystem, Batch Operations, Domain & ADRs (tasks/t05-sync-oci-batch-and-adr-knowledge.md)
- [x] [f2d9284] t06 — OKF Knowledge Sync: DuckDB Architecture, Domain, Pushdown, Write & Type Fidelity (tasks/t06-sync-duckdb-pushdown-and-write-knowledge.md)
- [x] [f2d9284] t07 — Reproducible 6-Workload Oracle Benchmark Runner (tasks/t07-six-workload-benchmark-runner.md)

## 6. Current State & Remaining Plan Snapshot

- Active state: `planned` (`status: draft`, `planning_status: complete`, `planning_quality: standard`)
- Depends on chapters: `zero-rtt-pool-catalog-and-binary-scans`, `write-pipeline-optimizer-and-parallel-scans`
- Step 1 ready tasks (separate files and tests): `t01`, `t02`, `t03`, `t04`, `t05`, `t06`
- Step 2 task: `t07` (depends on `"perf-benchmarks-fidelity-and-docs:t04"`)
- Completed tasks: `0/7`
- Chapter recovery check: `make release && make lint && make test-unit && TZ=America/New_York SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh && bash -n scripts/benchmark_oracle.sh && bb validate --okf --strict --workspace . --json`
