---
type: Task
id: "write-pipeline-optimizer-and-parallel-scans:t04"
chapter_id: write-pipeline-optimizer-and-parallel-scans
title: "Add OracleBindData pushdown fields, unified SQL assembly, capped prefetch, dynamic join filter wiring, and fallback ExpressionExecutor"
description: "Extend OracleBindData for LIMIT, OFFSET, ORDER BY, aggregate, DISTINCT, and base-table parallel metadata; centralize Oracle SQL generation in BuildOracleScanQuery; cap OCI_ATTR_PREFETCH_ROWS and fetch_size on pushed LIMIT; extract dynamic HashJoin filters in OracleInitGlobal; and add a defensive fallback ExpressionExecutor for static table_filters."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on:
  - "write-pipeline-optimizer-and-parallel-scans:t02"
read_set:
  - "src/include/oracle_table_function.hpp:17-97"
  - "src/oracle_scan.cpp:64-137"
  - "src/oracle_scan.cpp:370-391"
  - "src/oracle_scan.cpp:453-605"
  - "src/oracle_scan.cpp:666-758"
  - "duckdb/src/include/duckdb/execution/operator/scan/physical_table_scan.hpp:25-60"
files:
  - src/include/oracle_table_function.hpp
  - src/oracle_scan.cpp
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
last_verified_at: null
last_verified_commit: null
verification_evidence: null
created_at: 2026-12-11T01:56:26Z
updated_at: 2026-12-11T01:56:26Z
commit: d90772d
sources:
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleBindData
    title: "Scan bind data and scan state definitions"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: "Scan SQL construction, define setup, and fetch loop"
  - id: pushdown-hdr
    resource: repo:src/include/oracle_pushdown.hpp::OraclePushdownComplexFilter
    title: "Dynamic filter extractor header"
  - id: duckdb-pts
    resource: repo:duckdb/src/include/duckdb/execution/operator/scan/physical_table_scan.hpp::PhysicalTableScan
    title: "PhysicalTableScan static table_filters inspection seam"
tags: [oracle, scan, optimizer, dynamic-join, prefetch]
completed_at: 2026-12-11T17:00:56Z
---

# Add OracleBindData pushdown fields, unified SQL assembly, capped prefetch, dynamic join filter wiring, and fallback ExpressionExecutor

## Objective & Scope Boundary

Prepare `OracleBindData`, `OracleScanState`, `OracleInitGlobal`, and `OracleQueryFunction` for `OracleOptimizerExtension` (`t06`) and dynamic HashJoin filter pushdown (`t09`)[^table-func-hdr][^oracle-scan][^pushdown-hdr][^duckdb-pts]. Add all pushdown and parallel-eligibility fields on `OracleBindData`, centralize SQL assembly in `BuildOracleScanQuery`, and cap `OCI_ATTR_PREFETCH_ROWS` and `fetch_size` on pushed `LIMIT`. Invoke `TryExtractOracleDynamicFilters` on `input.filters` in `OracleInitGlobal`, and add a fallback `ExpressionExecutor` for any non-optional static `PhysicalTableScan::table_filters` when `OptimizerType::EXTENSION` is disabled.

Out of scope: `OracleOptimizerExtension` itself (owned by `t06`), parallel `OracleScanLocalState` / `AS OF SCN` split execution (owned by `t07`), and `TableFunction` flag registration (owned by `t09`).

## Bounded Read Manifest

- `"src/include/oracle_table_function.hpp:17-97"`
- `"src/oracle_scan.cpp:64-137"`
- `"src/oracle_scan.cpp:370-391"`
- `"src/oracle_scan.cpp:453-605"`
- `"src/oracle_scan.cpp:666-758"`
- `"duckdb/src/include/duckdb/execution/operator/scan/physical_table_scan.hpp:25-60"`

## Symbol & Signature Contracts

1. In `src/include/oracle_table_function.hpp`:
   - Restore forward declaration `class OracleCatalogState;` (retired when unused by `encoding-reliability-and-cleanup:t10`) and include `"duckdb/execution/expression_executor.hpp"` (or store `unique_ptr<ExpressionExecutor>` with forward declaration to keep header light).
   - Extend `OracleBindData` with:
     ```cpp
     optional_idx pushed_limit;
     optional_idx pushed_offset;
     vector<string> pushed_order_by;
     vector<string> pushed_select_exprs;
     vector<string> pushed_group_by;
     bool pushed_distinct = false;
     bool has_pushed_aggregate = false;
     bool is_base_table = false;
     bool owner_is_session_user = false;
     string schema_name;
     string table_name;
     shared_ptr<OracleCatalogState> catalog_state;
     ```
   - Declare shared SQL assembly helper:
     ```cpp
     string BuildOracleScanQuery(const OracleBindData &bind, const vector<idx_t> &active_bind_cols,
                                 const vector<string> &extra_where_clauses = {}, const string &from_override = "");
     ```
   - Add defensive fallback static-filter state on `OracleScanState` (for `disabled_optimizers = 'extension'`; declare `fallback_filter_expr` before `fallback_filter_executor` so the expression outlives its executor on destruction):
     ```cpp
     unique_ptr<Expression> fallback_filter_expr;
     unique_ptr<ExpressionExecutor> fallback_filter_executor;
     SelectionVector fallback_filter_sel;
     ```
2. In `src/oracle_scan.cpp`:
   - Include `"oracle_table_function.hpp"` first per `cpp-code`, plus `"oracle_pushdown.hpp"`, `"duckdb/execution/expression_executor.hpp"`, `"duckdb/execution/operator/scan/physical_table_scan.hpp"`, `"duckdb/planner/expression/bound_reference_expression.hpp"`, and `"duckdb/planner/filter/expression_filter.hpp"`.
   - Update `OracleBindData::Copy()` and `OracleBindData::Equals()` to copy and compare every new field (`pushed_limit`, `pushed_offset`, `pushed_order_by`, `pushed_select_exprs`, `pushed_group_by`, `pushed_distinct`, `has_pushed_aggregate`, `is_base_table`, `owner_is_session_user`, `schema_name`, `table_name`), and copy `catalog_state` in `Copy()`.
   - In `OracleScanBind`: record `bind.schema_name = schema_name;` and `bind.table_name = table_name;`.
   - **Unified SQL assembly (`BuildOracleScanQuery`)**:
     - Combine `bind.pushdown_clauses` and `extra_where_clauses` into `where_sql` (`WHERE c1 AND c2 ...`).
     - Determine `from_sql = from_override.empty() ? bind.direct_from_sql : from_override`.
     - For direct scans (`!from_sql.empty()`):
       - Prefix `"SELECT DISTINCT "` when `bind.pushed_distinct`, else `"SELECT "`.
       - Select list:
         - When `bind.has_pushed_aggregate`: select `bind.pushed_select_exprs[bind_col_idx]` for each `bind_col_idx` in `active_bind_cols`; when `active_bind_cols.empty()`, emit `"1"` if `!bind.pushed_group_by.empty()` (`SELECT 1 FROM ... GROUP BY ...`) and `"COUNT(*)"` if `bind.pushed_group_by.empty()` (`SELECT COUNT(*) FROM ...`), guaranteeing a single integer column matching `OracleInitGlobal`'s `SQLT_INT` dummy define while preserving grouped and ungrouped row counts.
         - Else when `active_bind_cols.empty()`: `"1"`.
         - Else: select `col_select_exprs[bind_col_idx]` for each `bind_col_idx` in `active_bind_cols`.
       - Append `" FROM " + from_sql + where_sql`.
       - If `!bind.pushed_group_by.empty()`: append `" GROUP BY " + StringUtil::Join(bind.pushed_group_by, ", ")`.
       - If `!bind.pushed_order_by.empty()`: append `" ORDER BY " + StringUtil::Join(bind.pushed_order_by, ", ")`.
       - If `bind.pushed_offset.IsValid() && bind.pushed_offset.GetIndex() > 0`: append `" OFFSET " + std::to_string(bind.pushed_offset.GetIndex()) + " ROWS"`.
       - If `bind.pushed_limit.IsValid()`: append `" FETCH NEXT " + std::to_string(bind.pushed_limit.GetIndex()) + " ROWS ONLY"`.
     - For raw `oracle_query` (`from_sql.empty()`): keep existing passthrough/subquery wrapper behavior completely unchanged (never adding `DISTINCT`, `GROUP BY`, `ORDER BY`, or `FETCH NEXT`).
   - **Dynamic HashJoin bounds in `OracleInitGlobal`**:
     - Extract additive clauses:
       ```cpp
       vector<string> dynamic_where_clauses;
       if (input.filters && (input.filters->HasFilters() || input.filters->HasMultiColumnFilters())) {
           TryExtractOracleDynamicFilters(bind, *input.filters, input.column_indexes, dynamic_where_clauses);
       }
       ```
     - Pass `dynamic_where_clauses` into `BuildOracleScanQuery(bind, state->active_bind_cols, dynamic_where_clauses)`.
   - **Capped `OCI_ATTR_PREFETCH_ROWS` and `fetch_size` on pushed `LIMIT`**:
     - Compute `idx_t effective_prefetch = OracleEffectivePrefetchRows(bind.settings);` and `idx_t effective_array = OracleEffectiveArraySize(bind.settings);`.
     - When `bind.pushed_limit.IsValid()`:
       - `idx_t limit_rows = bind.pushed_limit.GetIndex();`
       - `idx_t limit_plus_one = (limit_rows < NumericLimits<idx_t>::Maximum()) ? (limit_rows + 1) : limit_rows;`
       - `prefetch_rows = static_cast<ub4>(MaxValue<idx_t>(1, MinValue<idx_t>(effective_prefetch, limit_plus_one)));`
       - `state->fetch_size = MinValue<idx_t>(effective_array, MaxValue<idx_t>(1, limit_rows));`
     - Ensure `fetch_size >= 1` always (including `LIMIT 0`, where Oracle returns `0` rows on `OCIStmtExecute(..., iters = 1)` -> `OCI_NO_DATA`).
   - **Defensive fallback static-filter `ExpressionExecutor`**:
     - In `OracleInitGlobal`, if `input.op` is non-null and `input.op->type == PhysicalOperatorType::TABLE_SCAN`: inspect `const auto &scan = input.op->Cast<PhysicalTableScan>();`.
     - If `scan.table_filters && (scan.table_filters->HasFilters() || scan.table_filters->HasMultiColumnFilters())`:
       - Collect non-optional filter expressions by recursively stripping `ExpressionFilter::IsOptionalExpression` branches through `CONJUNCTION_AND` (matching `t06`'s `StripOptionalAndCollectStatic`):
         - For single-column filters `(proj_idx, filter)`: call `filter.ToExpression(make_uniq<BoundReferenceExpression>(col_type, output_col_idx))` where `output_col_idx` is `proj_idx.GetIndex()` (`input.projection_ids` is empty because `filter_prune == false`), then strip optional branches.
         - For multi-column filters in `scan.table_filters->GetMultiColumnFilters()`: cast to `ExpressionFilter`, copy `ef.expr`, and remap each `BoundReferenceExpression` index `r` to `ef.column_indexes[r].GetIndex()` (never calling `ExpressionFilter::ToExpression()`, which asserts `column_indexes.empty()`), then strip optional branches.
       - Combine collected expressions into ONE `state->fallback_filter_expr` (a single expression directly, or a `BoundConjunctionExpression(ExpressionType::CONJUNCTION_AND)` when `> 1` expressions exist, satisfying `ExpressionExecutor::SelectExpression`'s `D_ASSERT(expressions.size() == 1)` invariant in `duckdb/src/execution/expression_executor.cpp:123`), then initialize `state->fallback_filter_executor = make_uniq<ExpressionExecutor>(context, *state->fallback_filter_expr);` and `state->fallback_filter_sel.Initialize(STANDARD_VECTOR_SIZE)`.
     - In `OracleQueryFunction`: if `gstate.fallback_filter_executor` is non-null, loop fetching batches: set `output.SetChildCardinality(rows_fetched)` before calling `SelectExpression(output, gstate.fallback_filter_sel)`. When `selected_count > 0`, call `output.Slice(gstate.fallback_filter_sel, selected_count)` (which sets chunk cardinality directly without calling `SetChildCardinality` on dictionary-sliced vectors) and return. When `selected_count == 0` and `!gstate.finished`, call `output.Reset()` before fetching the next batch so stale NULL validity bits never leak into subsequent `all_valid == true` batches; when `gstate.finished`, call `output.SetChildCardinality(0)` and return.

## Edge Cases & Error Semantics

- **`LIMIT 0`**: `FETCH NEXT 0 ROWS ONLY` runs with `fetch_size = 1` and `prefetch_rows = 1`; `OCIStmtExecute(..., iters = 1)` returns `OCI_NO_DATA` with `rows_fetched = 0`, emitting an empty result without division-by-zero or zero-sized OCI buffers.
- **`OFFSET m` without `LIMIT`**: emits `OFFSET m ROWS` without `FETCH NEXT`; keeps normal `effective_prefetch` and `effective_array`.
- **`oracle_query` raw SQL passthrough**: `direct_from_sql` is empty, so `BuildOracleScanQuery` preserves exact existing behavior and `streaming.test` `fetch_calls >= 4` / `max_rows_per_fetch <= 3` remain unchanged.
- **Disabled optimizer fallback (`SET disabled_optimizers = 'extension'`)**: if static `WHERE name = ''` reaches `PhysicalTableScan::table_filters`, `fallback_filter_executor` evaluates it locally in DuckDB and loops past 0-row filtered batches so rows are neither falsely emitted nor truncated.
- **Chapter 1 binary define compatibility**: keep Chapter 1's binary OCI defines (`SQLT_INT` for `COUNT(*)`/`COUNT(col)` returning `BIGINT`, native binary defines for `MIN`/`MAX` columns), `OCIStmtExecute(iters = fetch_size)` + `OracleDebugRecordFetch`, and double-buffered async prefetch intact.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| `OracleBindData::Copy` & `Equals` | Two bind structs differing only in `pushed_limit` or `pushed_distinct` | `Equals()` returns `false`; `Copy()` preserves all new fields |
| `BuildOracleScanQuery` formatting | Direct scan with `pushed_distinct`, `pushed_group_by`, `pushed_order_by`, `pushed_offset`, `pushed_limit`, `extra_where` | Valid Oracle 19c/21c/23ai SQL clause order (`SELECT [DISTINCT] ... FROM ... WHERE ... GROUP BY ... ORDER BY ... OFFSET ... FETCH NEXT ...`) |
| `LIMIT 5` prefetch capping | `pushed_limit = 5`, `prefetch_rows = 1024`, `array_size = 256` | `OCI_ATTR_PREFETCH_ROWS = 6`, `fetch_size = 5` |
| Offline build, lint & unit tests | `make release && make lint && make test-unit` | Exit `0` |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_table_function.hpp src/oracle_scan.cpp && make lint`
- Build and offline unit checks: `make release && make test-unit`

## Acceptance Criteria

- [ ] `OracleBindData` carries all pushdown and parallel-eligibility fields and copies/compares them in `Copy()` and `Equals()`.
- [ ] `BuildOracleScanQuery` generates valid Oracle SQL for direct scans (with `DISTINCT`, aggregates, `GROUP BY`, `ORDER BY`, `OFFSET`, `FETCH NEXT`, and extra `WHERE` clauses) without altering `oracle_query` raw SQL passthrough.
- [ ] `OracleInitGlobal` caps `OCI_ATTR_PREFETCH_ROWS` to `MinValue(prefetch_rows, limit + 1)` and `fetch_size` to `MinValue(array_size, MaxValue(1, limit))` on pushed `LIMIT`, extracts dynamic HashJoin bounds via `TryExtractOracleDynamicFilters`, and initializes `fallback_filter_executor` when static non-optional `table_filters` are present.
- [ ] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Verification environment notes:
  - `make format-check` (`make lint`) attempts to create DuckDB's `format_venv` via `pip install black==24.*`, which fails in the offline sandbox; verified formatting directly with `clang-format --dry-run --Werror src/include/oracle_table_function.hpp src/oracle_scan.cpp` (exit `0`).
  - `make tidy-check` failed on an unrelated concurrent-worker file (`src/storage/oracle_write.cpp:1688:1: null character ignored`); verified owned files directly with `clang-tidy -header-filter='.../src/.*' -p=build/tidy src/oracle_scan.cpp` (exit `0`, zero warnings/errors).
  - `CCACHE_DISABLE=1 make release` and `make test-unit` (17 passed, 0 skipped) both exited `0`.
  - Live Oracle end-to-end verification of pushed `LIMIT`/`OFFSET`/`ORDER BY`/`DISTINCT`/aggregate SQL, dynamic HashJoin filter extraction, and `disabled_optimizers = 'extension'` fallback filtering is deferred to downstream tasks (`t06`, `t09`) and the end-of-chapter `make integration` pass.
