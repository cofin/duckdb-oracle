---
type: Task
id: "perf-benchmarks-fidelity-and-docs:t06"
chapter_id: perf-benchmarks-fidelity-and-docs
title: "OKF Knowledge Sync: DuckDB Architecture, Domain, Pushdown, Write & Type Fidelity"
description: "Synchronize duckdb-extension-architecture.md, domains/duckdb-extension.md, duckdb-pushdown.md, duckdb-write-pipeline.md, and gotchas/type-fidelity-limitations.md with live OptimizerExtension, dynamic HashJoin pushdown, parallel AS OF SCN scans, zero-RTT GetStatistics(), catalog batching, and write commit fusion."
status: draft
worksheet_format: compact
state: completed
priority: P1
verification_strategy: documentation_validation
depends_on: []
read_set:
  - ".agents/bundles/knowledge/architecture/duckdb-extension-architecture.md:1-144"
  - ".agents/bundles/knowledge/domains/duckdb-extension.md:1-140"
  - ".agents/bundles/knowledge/patterns/duckdb-pushdown.md:1-108"
  - ".agents/bundles/knowledge/patterns/duckdb-write-pipeline.md:1-117"
  - ".agents/bundles/knowledge/gotchas/type-fidelity-limitations.md:1-80"
  - "src/oracle_settings.cpp::RegisterOracleExtensionOptions"
  - "src/oracle_pushdown.cpp::OraclePushdownComplexFilter"
  - "src/storage/oracle_write.cpp::OracleWriteFinalize"
  - "src/storage/oracle_table_entry.cpp::OracleTableEntry::GetStatistics"
files:
  - .agents/bundles/knowledge/architecture/duckdb-extension-architecture.md
  - .agents/bundles/knowledge/domains/duckdb-extension.md
  - .agents/bundles/knowledge/patterns/duckdb-pushdown.md
  - .agents/bundles/knowledge/patterns/duckdb-write-pipeline.md
  - .agents/bundles/knowledge/gotchas/type-fidelity-limitations.md
tests: []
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
tags: [okf, knowledge, duckdb, pushdown, write-pipeline]
sources:
  - id: ddb-arch
    resource: "repo:.agents/bundles/knowledge/architecture/duckdb-extension-architecture.md"
    title: "OKF DuckDB extension architecture knowledge"
  - id: ddb-domain
    resource: "repo:.agents/bundles/knowledge/domains/duckdb-extension.md"
    title: "OKF DuckDB extension domain reference"
  - id: ddb-pushdown
    resource: "repo:.agents/bundles/knowledge/patterns/duckdb-pushdown.md"
    title: "OKF DuckDB pushdown optimization knowledge"
  - id: ddb-write
    resource: "repo:.agents/bundles/knowledge/patterns/duckdb-write-pipeline.md"
    title: "OKF DuckDB write pipeline knowledge"
  - id: type-gotchas
    resource: "repo:.agents/bundles/knowledge/gotchas/type-fidelity-limitations.md"
    title: "OKF Oracle type fidelity and limitations knowledge"
  - id: pushdown-cpp
    resource: "repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter"
    title: "Complex filter pushdown translator"
  - id: oracle-write
    resource: "repo:src/storage/oracle_write.cpp::OracleWriteFinalize"
    title: "Batched INSERT array bind and commit pipeline"
  - id: table-entry
    resource: "repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetStatistics"
    title: "Attached table statistics seam"
completed_at: 2026-12-11T18:02:33Z
---

# OKF Knowledge Sync: DuckDB Architecture, Domain, Pushdown, Write & Type Fidelity

## Objective & Scope Boundary

Synchronize the five DuckDB-layer OKF `v0.3` knowledge chapters (`duckdb-extension-architecture.md`, `domains/duckdb-extension.md`, `duckdb-pushdown.md`, `duckdb-write-pipeline.md`, and `gotchas/type-fidelity-limitations.md`) with live post-Chapter-1 and post-Chapter-2 `src/` code, replacing stale `v2.0.0` / `OraclePushdownFilterSet` / `OracleWriteGlobalState::Sink` / `TO_TIMESTAMP` / `filter_prune = true` descriptions with verified behavior and live `repo:` URIs[^ddb-arch][^ddb-domain][^ddb-pushdown][^ddb-write][^type-gotchas][^pushdown-cpp][^oracle-write][^table-entry]. Do not edit C++ source files or other knowledge files.

## Bounded Read Manifest

- `.agents/bundles/knowledge/architecture/duckdb-extension-architecture.md:1-144`
- `.agents/bundles/knowledge/domains/duckdb-extension.md:1-140`
- `.agents/bundles/knowledge/patterns/duckdb-pushdown.md:1-108`
- `.agents/bundles/knowledge/patterns/duckdb-write-pipeline.md:1-117`
- `.agents/bundles/knowledge/gotchas/type-fidelity-limitations.md:1-80`
- `src/oracle_settings.cpp::RegisterOracleExtensionOptions`
- `src/oracle_pushdown.cpp::OraclePushdownComplexFilter`
- `src/storage/oracle_write.cpp::OracleWriteFinalize`
- `src/storage/oracle_table_entry.cpp::OracleTableEntry::GetStatistics`

## Contracts & Edge Cases

1. **`.agents/bundles/knowledge/architecture/duckdb-extension-architecture.md`**:
   - Update DuckDB target version from `v2.0.0` to `v2.0.1` (`v0.3.3`) and truth block (`<= 40` lines).
   - Document `RegisterOracleOptimizerExtension(DBConfig &)` (`src/oracle_optimizer.cpp`, registered from `RegisterOracleExtensionOptions`) rewriting `LogicalLimit`, safe `LogicalTopN`, exact `LogicalAggregate` (`COUNT(*)`, `COUNT(col)`, `MIN`, `MAX`), and `LogicalDistinct` over direct Oracle table scans (`direct_from_sql.empty() == false` with `enable_pushdown`, excluding `oracle_query`).
   - Document `OracleCatalogState::InitializeMetadata()` (single-connection `ATTACH` `CURRENT_SCHEMA` + `SESSION_USER` + version detection), `session_user`-gated `user_*` dictionary view routing + exact uppercase predicates, single-connection `LoadPartitionMetadata()`, bulk `OracleSchemaEntry::Scan()` column hydration, zero-RTT `OracleTableEntry::GetScanFunction()` (cached `OracleColumnMetadata` without `OCI_DESCRIBE_ONLY`), and zero-RTT `OracleTableEntry::GetStatistics()` (`StatsInfo::CANNOT_HAVE_NULL_VALUES` when `nullable == false`).
   - Document `OracleInitLocal` + `OracleScanState::MaxThreads()` snapshot-consistent parallel `AS OF SCN` partition (`PARTITION ("P")`) and `USER_EXTENTS`/`DBA_EXTENTS` `ROWID`-range scans (`estimated_rows >= 100000`, `connection_limit >= 2`, capped at `MinValue<idx_t>(connection_limit, 8)`, silent fallback to `1` when privileges are unavailable or pushed `LIMIT`/`TopN`/`AGGREGATE`/`DISTINCT` is active).
   - Update `sources:` with verified live `repo:` URIs (adding the `RegisterOracleOptimizerExtension` symbol in `src/oracle_optimizer.cpp` created in Chapter 2 `t06`) and refresh `verified:`.
2. **`.agents/bundles/knowledge/patterns/duckdb-pushdown.md`**:
   - Remove the retired `OraclePushdownFilterSet` source URI and `filter_prune = true` claims; cite `repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter`, `repo:src/oracle_scan.cpp::OracleInitGlobal`, plus the Chapter 2 symbols `TryExtractOracleDynamicFilters` (in `src/oracle_pushdown.cpp`) and `RegisterOracleOptimizerExtension` (in `src/oracle_optimizer.cpp`).
   - Document the live pushdown architecture:
     - `filter_pushdown = true`, `filter_prune = false`, `supports_pushdown_type = OracleSupportsPushdownType`, and `TableFunctionInitialization::INITIALIZE_ON_EXECUTE` on attached table scans and `oracle_scan`.
     - `OracleOptimizerExtension` lifting residual static `LogicalGet::table_filters` back into `LogicalFilter` (with a fallback `ExpressionExecutor` guard when `OptimizerType::EXTENSION` is disabled) while leaving `dynamic_filters` intact for `OracleInitGlobal` dynamic semi-join bound extraction (`>=`, `<=`, `=`, `IN <= 1000`, HashJoin still verifies exact matches).
     - `OracleOptimizerExtension` rewrites: `LogicalLimit` (`OFFSET m ROWS FETCH NEXT n ROWS ONLY` + capped `OCI_ATTR_PREFETCH_ROWS = MinValue<ub4>(prefetch_rows, limit + 1)`), safe `LogicalTopN` (explicit `NULLS FIRST`/`NULLS LAST` under `NLS_SORT = 'BINARY'`), exact ungrouped/grouped `COUNT(*)`/`COUNT(col)`/`MIN`/`MAX`, and `LogicalDistinct`.
     - Expanded `OraclePushdownComplexFilter`: recursive `CONJUNCTION_OR` (every branch translatable, empty-string `''` guard preserved across every branch), NULL-safe `COMPARE_NOT_IN`, `IN <= 1000`, UTC `TIMESTAMP_TZ` literals (`+00:00`), and `NVARCHAR2` `N'...'` literals.
   - Update `verified:` with `agent:bb-learn`, current UTC timestamp, and live HEAD commit SHA.
3. **`.agents/bundles/knowledge/patterns/duckdb-write-pipeline.md`**:
   - Update the truth block (`<= 40` lines), pipeline diagram, and prose to document:
     - Cached `OracleTableEntry::GetColumnMetadata()` passed from `OracleCatalog::PlanInsert` into `PhysicalOracleInsert` and `OracleWriteBindData`, skipping per-`INSERT` `all_tab_columns`/`all_vec_columns` RTTs.
     - Pre-computed `OracleWriteColumnPlan` on `OracleWriteBindData`, zero-copy `query.data()` to `PrepareOCIStatement`, geometric `64B..65535B` buffer growth with column-selective `OCIBindByPos`/`OCIBindArrayOfStruct` rebind, hoisted `BindColumn` type switches, and direct `UnifiedVectorFormat` reads (`LIST`/`ARRAY` `VECTOR`, ADR-002 shortest decimal text `SQLT_CHR` via `duckdb_fmt::format` rejecting `NaN`/`Infinity` for `FLOAT`/`DOUBLE` -> `NUMBER`, and pre-allocated `OCIDateTimeArray` + `OCIDateTimeConstruct` binary `TIMESTAMP`/`TZ`/`LTZ` binds removing the `TO_TIMESTAMP(...)` SQL wrapper).
     - Off-lock row formatting in `OracleInsertLocalState`, cross-chunk partial buffering across `Sink()` calls up to `max_batch_size` (`oracle_array_size`), final-batch `OCI_COMMIT_ON_SUCCESS` fusion in `OracleWriteFinalize` (-1 RTT per `INSERT`), and double-buffered async multi-batch execution (`write_batches >= 2`) with dedicated worker `OCIError` joined and error-checked before commit/rollback/teardown.
     - `PhysicalOracleInsert::GetDataInternal` preserving `chunk.SetChildCardinality(1)`.
   - Verify all `sources:` URIs resolve to live symbols and refresh `verified:`.
4. **`.agents/bundles/knowledge/domains/duckdb-extension.md`**:
   - Replace the retired `OracleWriteGlobalState::Sink` source URI with `OracleWriteFinalize` / `OracleWriteSinkFormatted`, update `filter_pushdown = true` (`filter_prune = false`, `INITIALIZE_ON_EXECUTE`), document `RegisterOracleOptimizerExtension` and `OracleInitLocal`, and refresh `verified:`.
5. **`.agents/bundles/knowledge/gotchas/type-fidelity-limitations.md`**:
   - Update scan/write fidelity notes for native binary `SQLT_NUM`/`SQLT_DAT`/`OCIDateTime` paths, UTC `TIMESTAMP_TZ`/`TIMESTAMP_LTZ` pushdown (`pushdown_eligible = true`), and ICU `TIMESTAMPTZ -> TIMESTAMP` session-timezone behavior, and refresh `sources:` and `verified:`.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| OKF `v0.3` strict bundle validation | `bb validate --okf --strict --workspace . --json` | `"valid": true`, zero broken `repo:` URIs, zero `BUNDLE_*` errors |
| Knowledge prose & link lint | `bb design check .agents/bundles/knowledge` | Zero findings, zero retired vocabulary words, zero standalone `---` rules |
| Retired symbol check | `grep -E 'OraclePushdownFilterSet\|TO_TIMESTAMP\(:b\|v2\.0\.0' <3 files>` | Zero matches |

## Verification

- Retired symbol check: `grep -nE 'OraclePushdownFilterSet|TO_TIMESTAMP\(:b|v2\.0\.0' .agents/bundles/knowledge/architecture/duckdb-extension-architecture.md .agents/bundles/knowledge/patterns/duckdb-pushdown.md .agents/bundles/knowledge/patterns/duckdb-write-pipeline.md || true`
- OKF strict validation: `bb validate --okf --strict --workspace . --json`
- Knowledge prose check: `bb design check .agents/bundles/knowledge`

## Acceptance Criteria

- [ ] `.agents/bundles/knowledge/architecture/duckdb-extension-architecture.md`, `.agents/bundles/knowledge/domains/duckdb-extension.md`, `.agents/bundles/knowledge/patterns/duckdb-pushdown.md`, `.agents/bundles/knowledge/patterns/duckdb-write-pipeline.md`, and `.agents/bundles/knowledge/gotchas/type-fidelity-limitations.md` accurately document all Chapter 1 and Chapter 2 DuckDB/pushdown/write/parallel/fidelity changes with live `repo:` URIs and refreshed `verified[]`.
- [ ] Zero retired `OraclePushdownFilterSet`, `OracleWriteGlobalState::Sink`, `filter_prune = true`, `TO_TIMESTAMP(:b, ...)` write wrapper, or `v2.0.0` drift remains across the five files.
- [ ] `bb validate --okf --strict --workspace . --json` reports `"valid": true` and `bb design check .agents/bundles/knowledge` reports zero findings.
