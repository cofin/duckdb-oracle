---
type: Pattern
title: DuckDB Filter, Dynamic Semi-Join, Operator & Projection Pushdown
description: Translating DuckDB complex filters, dynamic HashJoin filters, column projections, and LIMIT/TopN/AGGREGATE/DISTINCT operators into Oracle SQL.
x-scope: pattern
x-domain: duckdb
status: stable
tags: [duckdb, pushdown, complex-filter, dynamic-filter, optimizer-extension, sql-generation]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T19:45:00Z
    commit: 66879cd
sources:
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: Projection pushdown, dynamic filter extraction, fallback ExpressionExecutor, and prefetch capping
  - id: pushdown-complex
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: Complex predicate pushdown including recursive OR, NOT IN, and statistics deferral
  - id: pushdown-dynamic
    resource: repo:src/oracle_pushdown.cpp::TryExtractOracleDynamicFilters
    title: Runtime dynamic HashJoin filter extraction for Oracle WHERE pushdown
  - id: pushdown-const
    resource: repo:src/oracle_pushdown.cpp::ConstantToSQL
    title: Constant SQL formatting, empty-string guard, UTC TIMESTAMP_TZ, and NVARCHAR2 literals
  - id: optimizer-ext
    resource: repo:src/oracle_optimizer.cpp::RegisterOracleOptimizerExtension
    title: OptimizerExtension static table_filter lifting and LIMIT/TopN/AGGREGATE/DISTINCT rewrites
---

# DuckDB Filter, Dynamic Semi-Join, Operator & Projection Pushdown

<!-- truth: start -->
- Attached table scans and `oracle_scan` enable `projection_pushdown = true`, `filter_pushdown = true`, `filter_prune = false`, `supports_pushdown_type = OracleSupportsPushdownType`, `pushdown_complex_filter = OraclePushdownComplexFilter`, and `TableFunctionInitialization::INITIALIZE_ON_EXECUTE`[^oracle-scan][^pushdown-complex].
- `RegisterOracleOptimizerExtension` lifts residual static `LogicalGet::table_filters` back into `LogicalFilter` while preserving `dynamic_filters` for runtime extraction. A fallback `ExpressionExecutor` in `OracleInitGlobal` evaluates any remaining static table filters when `OptimizerType::EXTENSION` is disabled[^optimizer-ext][^oracle-scan].
- `OracleInitGlobal` calls `TryExtractOracleDynamicFilters` at execution start to push HashJoin semi-join bounds (`>=`, `<=`, `>`, `<`, `=`, `IN <= 1000`) into Oracle `WHERE` clauses while DuckDB's HashJoin still verifies exact matches[^oracle-scan][^pushdown-dynamic].
- `RegisterOracleOptimizerExtension` (`OracleOptimizePlan`) rewrites `LogicalLimit` (`OFFSET m ROWS FETCH NEXT n ROWS ONLY` with capped `OCI_ATTR_PREFETCH_ROWS`), safe `LogicalTopN` (explicit `NULLS FIRST`/`NULLS LAST`, excluding `SQLCS_NCHAR` and volatile/throwing projections), exact ungrouped/grouped `COUNT(*)`/`COUNT(col)`/`MIN`/`MAX` (excluding `SQLCS_NCHAR` on `MIN`/`MAX`), and `LogicalDistinct` over direct Oracle scans[^optimizer-ext].
- `OraclePushdownComplexFilter` supports recursive `CONJUNCTION_OR` (every branch translatable with the `''` empty-string guard preserved), NULL-safe `COMPARE_NOT_IN`, `IN <= 1000`, UTC `TIMESTAMP_TZ` (`+00:00`) literals, and `NVARCHAR2` `N'...'` / `UNISTR('...')` literals[^pushdown-complex][^pushdown-const].
<!-- truth: end -->

DuckDB Oracle combines projection pushdown, static complex predicate pushdown, runtime dynamic semi-join pushdown, and `OptimizerExtension` operator rewrites across `src/oracle_scan.cpp`, `src/oracle_pushdown.cpp`, and `src/oracle_optimizer.cpp`[^oracle-scan][^pushdown-complex][^optimizer-ext].

## 1. TableFunction Flags & Projection Pushdown (`OracleInitGlobal`)

Attached catalog scans (`OracleTableEntry::GetScanFunction`) and `oracle_scan` configure `filter_pushdown = true`, `filter_prune = false`, `supports_pushdown_type = OracleSupportsPushdownType`, `pushdown_complex_filter = OraclePushdownComplexFilter`, `projection_pushdown = true`, and `TableFunctionInitialization::INITIALIZE_ON_EXECUTE`[^oracle-scan][^pushdown-complex]. Raw `oracle_query` keeps `filter_pushdown = false` because arbitrary SQL subqueries do not accept table filters or optimizer rewrites.

- **Column Pruning**: `OracleInitGlobal` runs `BuildOutputColumnMapping(input.column_ids, input.projection_ids, bind.column_names.size())` so unreferenced columns stay out of the Oracle `SELECT` list and `OCIDefineByPos` buffers[^oracle-scan].
- **Duplicate Column Guard**: Raw `oracle_query` scans with duplicate output names disable column pruning (`cannot_prune_query_columns`) and filter pushdown to prevent ambiguous outer references[^oracle-scan][^pushdown-complex].
- **Deferred Statement Prepare**: Final SQL assembly (`BuildOracleScanQuery`) and `PrepareOCIStatement` (`OCIStmtPrepare2`) run in `OracleInitGlobal` (or per parallel split) after optimizer rewrites and dynamic filter extraction finish[^oracle-scan].

## 2. Static Filter Lifting & Dynamic Semi-Join Pushdown

Enabling `filter_pushdown = true` with `filter_prune = false` and `INITIALIZE_ON_EXECUTE` allows DuckDB's join planner to attach runtime `dynamic_filters` to Oracle scans while keeping filter evaluation exact[^oracle-scan][^optimizer-ext]:

1. **Static `table_filters` Lifting**: During logical optimization, `LiftStaticTableFilters` in `OracleOptimizePlan` moves residual static `LogicalGet::table_filters` back into a `LogicalFilter` operator above the scan and clears `get->table_filters`[^optimizer-ext].
2. **Fallback `ExpressionExecutor` Guard**: If a session disables `OptimizerType::EXTENSION`, `OracleInitGlobal` inspects `PhysicalTableScan::table_filters` via `InitializeFallbackFilterExpression` and filters fetched chunks locally with `ExpressionExecutor` (per worker in parallel mode)[^oracle-scan].
3. **Runtime Dynamic Filter Extraction**: Because `INITIALIZE_ON_EXECUTE` defers `OracleInitGlobal` until the HashJoin build side completes, `TryExtractOracleDynamicFilters` reads populated `dynamic_filters` (`>=`, `<=`, `>`, `<`, `=`, and `IN <= 1000` constants) and appends them to `state->dynamic_where_clauses`[^oracle-scan][^pushdown-dynamic]. DuckDB's HashJoin still performs exact match verification over the returned probe rows.

## 3. OptimizerExtension Rewrites (`RegisterOracleOptimizerExtension`)

`OracleOptimizePlan` rewrites operators directly above eligible Oracle table scans (`!bind.direct_from_sql.empty()` with `enable_pushdown`, no duplicate column names, no remaining `table_filters`, and excluding `oracle_query`)[^optimizer-ext]:

| DuckDB Operator | Oracle SQL Rewrite | Guardrails & Execution Behavior |
| :--- | :--- | :--- |
| `LogicalLimit` | `OFFSET m ROWS FETCH NEXT n ROWS ONLY` | Constant `LIMIT`/`OFFSET` only; skips volatile or throwing projections; caps `OCI_ATTR_PREFETCH_ROWS = MinValue<ub4>(prefetch_rows, limit + 1)` and `fetch_size` in `OracleInitGlobal`[^oracle-scan][^optimizer-ext]. |
| `LogicalTopN` | `ORDER BY "C" ASC\|DESC NULLS FIRST\|LAST OFFSET m ROWS FETCH NEXT n ROWS ONLY` | Direct pushdown-eligible columns excluding `SQLCS_NCHAR` (`NVARCHAR2`) and volatile/throwing projections; explicit `NULLS FIRST`/`NULLS LAST` under `NLS_SORT = 'BINARY'`[^optimizer-ext]. |
| `LogicalAggregate` | `SELECT ["G", ...] COUNT(*) \| COUNT("C") \| MIN("C") \| MAX("C") ... [GROUP BY ...]` | Exact ungrouped and grouped aggregates without `DISTINCT`, `FILTER`, `ORDER BY`, or multiple grouping sets (excluding `SQLCS_NCHAR` on `MIN`/`MAX`); rewires column bindings with `CorrelatedColumnBindingReplacer`[^optimizer-ext]. |
| `LogicalDistinct` | `SELECT DISTINCT ...` | Direct `DistinctType::DISTINCT` without `ORDER BY` when distinct targets match all emitted pushdown-eligible columns[^optimizer-ext]. |

## 4. Complex Filter Pushdown (`OraclePushdownComplexFilter`)

`OraclePushdownComplexFilter` evaluates `WHERE` predicates recursively via `TryExtractPredicate` (up to depth `32`) against `bind.pushdown_eligible` and `bind.oracle_type_names`[^pushdown-complex]:

```
OraclePushdownComplexFilter(expressions)
       |
       +---> ShouldDeferNullCheckToStats (leave NOT NULL column IS [NOT] NULL to stats)
       +---> TryExtractPredicate (recursive up to depth 32)
       |       +---> CONJUNCTION_OR / CONJUNCTION_AND (every branch must translate)
       |       +---> TryExtractComparison  (=, !=, <, <=, >, >=)
       |       +---> TryExtractBetween     (BETWEEN / open or half-open bounds)
       |       +---> TryExtractIsNull      (IS NULL / IS NOT NULL)
       |       +---> TryExtractIn          (IN / NULL-safe NOT IN, 1..1000 constants)
       |       +---> TryExtractLike        (~~, like_escape, prefix, suffix, contains)
       +---> Fallback                      (kept in plan.residual_expressions for DuckDB)
```

### Supported Pushdown Predicates

| DuckDB Expression | Generated Oracle SQL | Safe Types & Guardrails |
| :--- | :--- | :--- |
| `CONJUNCTION_OR` / `CONJUNCTION_AND` | `((...) OR (...))` | Recursive across all child branches; if any branch fails (such as an empty string `''`), the whole `OR` stays residual[^pushdown-complex]. |
| `col = 'ABC'` (`TryExtractComparison`) | `"COL" = 'ABC'` (or `N'ABC'` / `UNISTR(...)`) | Finite numerics, non-empty `VARCHAR2`/`NVARCHAR2`, `DATE`, `TIMESTAMP`, and UTC `TIMESTAMP_TZ` / `TIMESTAMP_LTZ`[^pushdown-const]. |
| `col BETWEEN a AND b` (`TryExtractBetween`) | `"COL" BETWEEN a AND b` | Finite non-NULL bounds; supports inclusive and exclusive bounds[^pushdown-complex]. |
| `col IS [NOT] NULL` (`TryExtractIsNull`) | `"COL" IS [NOT] NULL` | Deferred to DuckDB statistics propagator when `OracleTableEntry::GetStatistics()` guarantees `NOT NULL`[^pushdown-complex]. |
| `col [NOT] IN (...)` (`TryExtractIn`) | `"COL" IN (...)` / `"COL" NOT IN (...)` | Handles `COMPARE_IN`, `COMPARE_NOT_IN`, and DuckDB 2.0 `OPERATOR_NOT(COMPARE_IN)` for `1` to `1000` (`MAX_ORACLE_IN_ELEMENTS`) non-NULL constants; any `NULL` constant blocks pushdown to preserve SQL three-valued logic[^pushdown-complex]. |
| `col LIKE 'P%'` / `prefix` / `suffix` / `contains` (`TryExtractLike`) | `"COL" LIKE 'P%' ESCAPE '\'` | Non-empty patterns on `VARCHAR2`, `NVARCHAR2`, and `VARCHAR`[^pushdown-complex][^pushdown-const]. |

### Empty-String Guard, UTC Timestamps & National Literals (`ConstantToSQL`)

- **Empty-String Guard**: `ConstantToSQL` and `TryExtractLike` reject empty string literals (`''`) across every predicate and every `CONJUNCTION_OR` branch[^pushdown-const]. Oracle treats `''` as `NULL`, whereas DuckDB treats `''` as a non-null empty string.
- **UTC `TIMESTAMP_TZ` Literals**: `FormatOracleUtcTimestampLiteral` formats finite `TIMESTAMP_TZ` constants (and `TIMESTAMP` constants targeting Oracle `TIME ZONE` columns) as `TIMESTAMP 'YYYY-MM-DD HH:MM:SS.ffffff +00:00'`[^pushdown-const].
- **National Character Literals**: For `NVARCHAR2`, `NCHAR`, `NATIONAL CHAR`, and `NATIONAL CHARACTER`, `TryQuoteOracleStringLiteral` emits `N'...'` for pure ASCII and `UNISTR('...')` with UTF-16 escapes (including surrogate pairs above `U+FFFF`) for non-ASCII UTF-8[^pushdown-const].
- **Binary Collation Parity**: Session initialization sets `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` (`src/oracle_connection_manager.cpp`) so pushed string comparisons and `TopN` ordering match DuckDB UTF-8 binary order.

### Fallback Invariant

When an expression contains unsupported functions, casts, non-finite floats, empty-string literals, `NULL` inside `IN`/`NOT IN`, or ineligible columns, extraction returns `false`[^pushdown-complex][^pushdown-const]. `OraclePushdownComplexFilter` keeps that expression in `plan.residual_expressions` so DuckDB evaluates it locally.
