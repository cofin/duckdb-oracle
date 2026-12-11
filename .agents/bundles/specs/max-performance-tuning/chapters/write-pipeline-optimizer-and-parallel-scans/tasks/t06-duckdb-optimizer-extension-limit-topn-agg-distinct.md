---
type: Task
id: "write-pipeline-optimizer-and-parallel-scans:t06"
chapter_id: write-pipeline-optimizer-and-parallel-scans
title: "Implement DuckDB 2.0 OracleOptimizerExtension for static filter lifting, LIMIT, TopN, safe aggregates, and DISTINCT"
description: "Create src/include/oracle_optimizer.hpp and src/oracle_optimizer.cpp (added to CMakeLists.txt) to lift non-optional static table_filters into LogicalFilter while retaining dynamic_filters, and push LogicalAggregate (COUNT(*)/COUNT(col)/MIN/MAX), LogicalDistinct, LogicalTopN (explicit NULLS FIRST/LAST), and LogicalLimit on direct Oracle scans."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on:
  - "write-pipeline-optimizer-and-parallel-scans:t04"
read_set:
  - "src/include/oracle_table_function.hpp:17-65"
  - "CMakeLists.txt:20-50"
  - "duckdb/src/include/duckdb/optimizer/optimizer_extension.hpp:15-55"
  - "duckdb/src/include/duckdb/planner/operator/logical_limit.hpp:17-42"
  - "duckdb/src/include/duckdb/planner/operator/logical_top_n.hpp:18-54"
  - "duckdb/src/include/duckdb/planner/operator/logical_aggregate.hpp:21-65"
  - "duckdb/src/include/duckdb/planner/operator/logical_distinct.hpp:17-48"
  - "duckdb/src/include/duckdb/optimizer/column_binding_replacer.hpp:68-115"
files:
  - src/include/oracle_optimizer.hpp
  - src/oracle_optimizer.cpp
  - CMakeLists.txt
tests: []
estimated_loc: 250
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
  - id: duckdb-opt
    resource: repo:duckdb/src/include/duckdb/optimizer/optimizer_extension.hpp::OptimizerExtension
    title: "DuckDB v2.0.1 OptimizerExtension registration and plan hook"
  - id: duckdb-cbr
    resource: repo:duckdb/src/include/duckdb/optimizer/column_binding_replacer.hpp::CorrelatedColumnBindingReplacer
    title: "DuckDB v2.0.1 column binding replacer"
  - id: duckdb-ef
    resource: repo:duckdb/src/include/duckdb/planner/filter/expression_filter.hpp::ExpressionFilter
    title: "DuckDB v2.0.1 ExpressionFilter and optional filter helpers"
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleBindData
    title: "OracleBindData pushdown fields and BuildOracleScanQuery"
  - id: cmake
    resource: repo:CMakeLists.txt
    title: "Extension source file list"
tags: [oracle, optimizer, duckdb, limit, topn, aggregate, distinct]
completed_at: 2026-12-11T17:12:46Z
---

# Implement DuckDB 2.0 OracleOptimizerExtension for static filter lifting, LIMIT, TopN, safe aggregates, and DISTINCT

## Objective & Scope Boundary

Create `src/include/oracle_optimizer.hpp` and `src/oracle_optimizer.cpp` and add `src/oracle_optimizer.cpp` to `CMakeLists.txt`. Implement a two-phase DuckDB `v2.0.1` `OptimizerExtension`: Phase 1 strips internal `OptionalFilter` hints from `LogicalGet::table_filters` and lifts all non-optional static residual filters back into a `LogicalFilter` above `LogicalGet` while keeping `get.dynamic_filters` intact; Phase 2 pushes safe `LogicalAggregate` (`COUNT(*)`, non-distinct `COUNT(col)`, `MIN(col)`, `MAX(col)`), `LogicalDistinct`, `LogicalTopN`, and constant `LogicalLimit` into `OracleBindData` on direct Oracle scans only (`!bind.direct_from_sql.empty() && bind.settings.enable_pushdown`)[^duckdb-opt][^duckdb-cbr][^duckdb-ef][^table-func-hdr][^cmake].

Out of scope: calling `RegisterOracleOptimizerExtension` inside `src/oracle_settings.cpp` (owned by `t09`).

## Bounded Read Manifest

- `"src/include/oracle_table_function.hpp:17-65"`
- `"CMakeLists.txt:20-50"`
- `"duckdb/src/include/duckdb/optimizer/optimizer_extension.hpp:15-55"`
- `"duckdb/src/include/duckdb/planner/operator/logical_limit.hpp:17-42"`
- `"duckdb/src/include/duckdb/planner/operator/logical_top_n.hpp:18-54"`
- `"duckdb/src/include/duckdb/planner/operator/logical_aggregate.hpp:21-65"`
- `"duckdb/src/include/duckdb/planner/operator/logical_distinct.hpp:17-48"`
- `"duckdb/src/include/duckdb/optimizer/column_binding_replacer.hpp:68-115"`

## Symbol & Signature Contracts

1. In `src/include/oracle_optimizer.hpp`:
   - Start with `#pragma once`, include `"duckdb/main/config.hpp"`.
   - Declare:
     ```cpp
     namespace duckdb {

     //! Register the DuckDB v2.0.1 OptimizerExtension for Oracle scan plan rewrites.
     void RegisterOracleOptimizerExtension(DBConfig &config);

     } // namespace duckdb
     ```
2. In `CMakeLists.txt`:
   - Add `src/oracle_optimizer.cpp` to `EXTENSION_SOURCES` right after `src/oracle_pushdown.cpp`. Keep linker configuration strictly unchanged (only `${CMAKE_DL_LIBS}`).
3. In `src/oracle_optimizer.cpp`:
   - Include `"oracle_optimizer.hpp"` first per `cpp-code`, followed by `"oracle_table_function.hpp"`, `"oracle_utils.hpp"`, and required DuckDB planner/optimizer headers (`optimizer_extension.hpp`, `column_binding_replacer.hpp`, `logical_aggregate.hpp`, `logical_distinct.hpp`, `logical_filter.hpp`, `logical_get.hpp`, `logical_limit.hpp`, `logical_projection.hpp`, `logical_top_n.hpp`, `bound_aggregate_expression.hpp`, `bound_columnref_expression.hpp`, `bound_conjunction_expression.hpp`, `bound_reference_expression.hpp`, `expression_filter.hpp`, `expression_iterator.hpp`, `keyword_helper.hpp`, `string_util.hpp`, `config.hpp`).
   - Place all internal helpers inside an anonymous `namespace { ... }`:
     - **`TryGetOracleGet(LogicalOperator &op, LogicalGet *&out_get, OracleBindData *&out_bind)`**: checks `op.type == LogicalOperatorType::LOGICAL_GET`, `get.function.function == OracleQueryFunction`, and `get.bind_data != nullptr`.
     - **`IsEligibleDirectOracleScan(const LogicalGet &get, const OracleBindData &bind)`**: returns `true` iff `!bind.direct_from_sql.empty() && bind.settings.enable_pushdown && !HasDuplicateColumnNames(bind.original_names) && !HasDuplicateColumnNames(bind.column_names) && !get.ordinality_idx.IsValid() && !get.extra_info.sample_options && get.children.empty() && !get.table_filters.HasFilters() && !get.table_filters.HasMultiColumnFilters()`.
     - **Phase 1 — `LiftStaticTableFilters(unique_ptr<LogicalOperator> &op)` (bottom-up)**:
       - Recurse on all `op->children` first.
       - If `TryGetOracleGet(*op, get, bind)` succeeds and `(get->table_filters.HasFilters() || get->table_filters.HasMultiColumnFilters())`:
         - Helper `StripOptionalAndCollectStatic(const Expression &expr, vector<unique_ptr<Expression>> &out)`: if `ExpressionFilter::IsOptionalExpression(expr)`, skip it; if `expr.GetExpressionType() == ExpressionType::CONJUNCTION_AND`, recurse on each child; otherwise push `expr.Copy()`.
         - For each single-column entry `(ProjectionIndex proj_idx, TableFilter &filter)` in `get->table_filters`: obtain `col_type = get->GetColumnType(get->GetColumnIds()[proj_idx.GetIndex()])`, build `col_ref = BoundColumnRefExpression(col_type, ColumnBinding(get->table_index, proj_idx))`, convert `full_expr = filter.ToExpression(col_ref)`, and collect non-optional static predicates via `StripOptionalAndCollectStatic`.
         - For each multi-column filter in `get->table_filters.GetMultiColumnFilters()`: cast to `ExpressionFilter`, copy `ef.expr`, replace each `BoundReferenceExpression` index `r` using `ef.column_indexes[r]` -> `BoundColumnRefExpression(col_type, ColumnBinding(get->table_index, ef.column_indexes[r]))`, and collect non-optional static predicates.
         - Call `get->table_filters.ClearFilters();` (leaving `get->dynamic_filters` completely untouched).
         - If collected static predicates are non-empty: construct `auto filter_op = make_uniq<LogicalFilter>();`; if `!get->projection_ids.empty()`, copy each index into `filter_op->projection_map` before clearing `get->projection_ids` and calling `get->ResolveOperatorTypes()` so `filter_op` preserves the exact output bindings and column arity expected by parent operators; move expressions into `filter_op`, call `filter_op->SplitPredicates();`, push `std::move(op)` as child, call `filter_op->ResolveOperatorTypes();`, and set `op = std::move(filter_op);`.
     - **Helper `ResolveDirectScanColumn(const Expression &expr, const LogicalGet &get, const OracleBindData &bind, optional_ptr<const LogicalProjection> proj, idx_t &out_bind_col_idx)`**:
       - Follow at most one `LogicalProjection` step if `proj != nullptr` and `expr` is a `BoundColumnRefExpression` with `Depth() == 0` matching `proj->table_index`.
       - Verify final expression is `BoundColumnRefExpression` with `Depth() == 0` and `Binding().table_index == get.table_index`.
       - Resolve `auto &col_index = get.GetColumnIndex(colref.Binding());` -> check `!col_index.IsVirtualColumn() && col_index.HasPrimaryIndex()`.
       - Set `out_bind_col_idx = col_index.GetPrimaryIndex()` and check `out_bind_col_idx < bind.column_names.size() && out_bind_col_idx < bind.pushdown_eligible.size() && bind.pushdown_eligible[out_bind_col_idx]`.
     - **Phase 2a — `TryPushdownAggregate(unique_ptr<LogicalOperator> &op, CorrelatedColumnBindingReplacer &replacer)`**:
       - Match `LogicalAggregate` (`LOGICAL_AGGREGATE_AND_GROUP_BY`) whose sole child is a bare eligible Oracle `LogicalGet`.
       - Require `!get->dynamic_filters`, `!bind->has_pushed_aggregate`, `!bind->pushed_distinct`, `!bind->pushed_limit.IsValid()`, `!bind->pushed_offset.IsValid()`, `bind->pushed_order_by.empty()`, `aggr.grouping_functions.empty()`, `aggr.grouping_sets.size() <= 1`, `(!aggr.groups.empty() || !aggr.expressions.empty())`.
       - If `aggr.grouping_sets.size() == 1`, require `aggr.grouping_sets[0].size() == aggr.groups.size()`.
       - Validate every group in `aggr.groups` via `ResolveDirectScanColumn(..., nullptr, bind_col_idx)`.
       - Validate every aggregate in `aggr.expressions`: must be `BoundAggregateExpression` with `!IsDistinct()`, `!GetFilter()`, `!GetOrderBys()`, `StateExportMode() == AggregateStateExportMode::NONE`, and `const string fname = StringUtil::Lower(agg.Function().GetName().GetIdentifierName());` in:
         - `"count_star"` (0 children) -> `"COUNT(*)"`, `LogicalType::BIGINT`, `SQLT_INT`, `size = 8`, `"OCI INTEGER"`, `SQLCS_IMPLICIT`.
         - `"count"` (1 child resolving via `ResolveDirectScanColumn`) -> `"COUNT(" + quoted_col + ")"`, `LogicalType::BIGINT`, `SQLT_INT`, `size = 8`, `"OCI INTEGER"`, `SQLCS_IMPLICIT`.
         - `"min"` or `"max"` (1 child resolving via `ResolveDirectScanColumn` with `agg.GetReturnType() == bind->original_types[bind_col_idx]`) -> `("MIN(" / "MAX(") + quoted_col + ")"`, inheriting `oci_type`, `oci_size`, `oracle_type_name`, `charset_form`, `original_type` from `bind_col_idx`.
       - On full validation: save `auto old_bindings = aggr.GetColumnBindings();`, set `bind->has_pushed_aggregate = true`, `bind->table_entry = nullptr`, `bind->is_base_table = false`, and `bind->column_metadata.clear()` (so `tf.statistics` never indexes base-table `column_metadata` with synthetic IDs). Build `bind->pushed_select_exprs` and `bind->pushed_group_by` ordered groups-first (`0..G-1`) then aggregates-second (`G..G+A-1`) matching `aggr.GetColumnBindings()`. Assign unique positional synthetic names (`"__oracle_grp_" + std::to_string(idx)` and `"__oracle_agg_" + std::to_string(idx)`) so duplicate expressions like `SELECT COUNT(*), COUNT(*) ... LIMIT 1` never trip `HasDuplicateColumnNames`. Rebuild `bind->column_names`, `original_names`, `original_types`, `oci_types`, `oci_sizes`, `oracle_type_names`, `charset_forms`, `pushdown_eligible`, and `converted_select_exprs`. Update `get->returned_types`, `get->names` (`Identifier(col_name)`), `get->SetColumnIds(...)` (`ColumnIndex(0)..ColumnIndex(G+A-1)`), `get->projection_ids.clear()`, `get->ResolveOperatorTypes()`, refresh `bind->query = BuildOracleScanQuery(*bind, all_cols)`, record `replacer.AddReplacements(old_bindings, get->GetColumnBindings())`, and replace `op = std::move(aggr.children[0])`.
     - **Phase 2b — `TryPushdownDistinct(unique_ptr<LogicalOperator> &op)`**:
       - Match `LogicalDistinct` with `distinct_type == DistinctType::DISTINCT`, `!order_by`, over bare eligible Oracle `LogicalGet`.
       - Require `!bind->has_pushed_aggregate && !bind->pushed_distinct && !bind->pushed_limit.IsValid() && !bind->pushed_offset.IsValid() && bind->pushed_order_by.empty()`.
       - Verify `distinct.distinct_targets.size() == get->GetColumnBindings().size()` and every target resolves via `ResolveDirectScanColumn` to a `pushdown_eligible` column of `get` covering all emitted columns of `get`.
       - Set `bind->pushed_distinct = true`, refresh `bind->query`, and replace `op = std::move(distinct.children[0])`.
     - **Phase 2c — `TryPushdownTopN(ClientContext &context, unique_ptr<LogicalOperator> &op)`**:
       - Match `LogicalTopN` (`!topn.orders.empty()`) over bare eligible Oracle `LogicalGet` or `LogicalProjection` over bare eligible Oracle `LogicalGet`.
       - Require `!get->dynamic_filters && !bind->has_pushed_aggregate && !bind->pushed_limit.IsValid() && !bind->pushed_offset.IsValid() && bind->pushed_order_by.empty()`.
       - For each `BoundOrderByNode`: resolve `bind_col_idx` via `ResolveDirectScanColumn(..., proj, bind_col_idx)`, resolve `order = DBConfig::GetConfig(context).ResolveOrder(context, node.type)` and `null_order = DBConfig::GetConfig(context).ResolveNullOrder(context, order, node.null_order)`, format `quoted_col + (DESC/ASC) + (NULLS FIRST/NULLS LAST)`.
       - Set `bind->pushed_order_by`, `bind->pushed_limit = topn.limit`, and `bind->pushed_offset = topn.offset` (when `topn.offset > 0`), refresh `bind->query`, and replace `op = std::move(topn.children[0])`.
     - **Phase 2d — `TryPushdownLimit(unique_ptr<LogicalOperator> &op)`**:
       - Match `LogicalLimit` where `limit_val.Type()` and `offset_val.Type()` are each `CONSTANT_VALUE` or `UNSET` (at least one `CONSTANT_VALUE`), over bare eligible Oracle `LogicalGet` or `LogicalProjection` over bare eligible Oracle `LogicalGet`.
       - Require `!get->dynamic_filters && !bind->pushed_limit.IsValid() && !bind->pushed_offset.IsValid()`.
       - Set `bind->pushed_limit` and/or `bind->pushed_offset`, refresh `bind->query`, and replace `op = std::move(limit.children[0])`.
     - **Entrypoint `OracleOptimizePlan(OptimizerExtensionInput &input, unique_ptr<LogicalOperator> &plan)`**:
       - Guard `if (!plan) return;`.
       - Run `LiftStaticTableFilters(plan);`.
       - Run bottom-up `RewriteOracleOperators(input.context, plan, replacer);`.
       - If `!replacer.replacement_bindings.empty()`: call `replacer.BuildIndex(); replacer.VisitOperator(*plan);` and re-resolve operator types.
   - Define `RegisterOracleOptimizerExtension(DBConfig &config)` registering `OracleOptimizePlan` via `OptimizerExtension::Register(config, std::move(extension))`.

## Edge Cases & Error Semantics

- **Residual `WHERE col = ''` beneath `LIMIT`/`TopN`/`COUNT(*)`/`DISTINCT`**: Phase 1 lifts `col = ''` into a `LogicalFilter` directly above `LogicalGet`, so Phase 2 sees `LogicalFilter` (not a bare `LogicalGet`) and refuses to push `LIMIT`/`TopN`/`COUNT(*)`/`DISTINCT` past the residual DuckDB filter.
- **DuckDB `TopN` internal `OptionalFilter`**: Phase 1 strips `ExpressionFilter::IsOptionalExpression` branches instead of lifting them into `LogicalFilter`, allowing `SELECT * FROM ora.t ORDER BY id LIMIT 10` to push cleanly into Oracle.
- **`oracle_query(...)` raw SQL**: `bind.direct_from_sql` is empty, so Phase 2 never rewrites `oracle_query` plans, preserving `streaming.test` `SELECT COUNT(*) FROM oracle_query(...)` fetch-count assertions.
- **`ORDER BY` NULL ordering**: `DBConfig::ResolveOrder` + `DBConfig::ResolveNullOrder` explicitly emit `NULLS FIRST` / `NULLS LAST` so DuckDB `DESC` (default `NULLS LAST`) does not inherit Oracle's `DESC` default (`NULLS FIRST`).
- **Grouped aggregate + outer `LIMIT`**: Because Phase 2 recurses bottom-up, `LogicalAggregate` rewrites first into `LogicalGet(has_pushed_aggregate = true)`, and an enclosing `LogicalLimit` can then push `FETCH NEXT n ROWS ONLY` on top of the grouped aggregate.
- **Unsupported aggregates (`SUM`, `AVG`, `COUNT(DISTINCT col)`, `FILTER (WHERE ...)`, `GROUPING SETS`, `MIN(clob_col)`)**: cleanly skipped, leaving `LogicalAggregate` in DuckDB.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | `src/oracle_optimizer.cpp` compiles cleanly into static and loadable extensions with zero `clang-tidy` warnings |
| Offline unit suite | `make test-unit` | All unit tests pass without Instant Client installed |
| `LIMIT`, `TopN`, `COUNT(*)`, `MIN`/`MAX`, `DISTINCT` pushdown | SQL queries against attached Oracle tables after `t09` registers the extension | `oracle_debug_last_query()` shows pushed `FETCH NEXT`, `ORDER BY ... NULLS LAST`, `COUNT(*)`/`MIN`/`MAX`/`GROUP BY`, `SELECT DISTINCT` (live in Chapter 3) |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_optimizer.hpp src/oracle_optimizer.cpp && make lint`
- Build and offline unit checks: `make release && make test-unit`

## Acceptance Criteria

- [ ] `src/include/oracle_optimizer.hpp` and `src/oracle_optimizer.cpp` compile in `CMakeLists.txt` with zero additional link libraries beyond `${CMAKE_DL_LIBS}`.
- [ ] Phase 1 strips `OptionalFilter` hints, lifts non-optional static `LogicalGet::table_filters` into `LogicalFilter`, clears `get.table_filters`, and keeps `get.dynamic_filters` intact.
- [ ] Phase 2 pushes `LogicalAggregate` (`COUNT(*)`, non-distinct `COUNT(col)`, `MIN`, `MAX`), `LogicalDistinct`, `LogicalTopN` (explicit `NULLS FIRST`/`LAST`), and constant `LogicalLimit` strictly on direct Oracle scans (`!direct_from_sql.empty() && enable_pushdown`), remapping aggregate bindings via `CorrelatedColumnBindingReplacer`.
- [ ] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- `OracleBindData` does not carry a `column_metadata` field (column metadata lives on `OracleTableEntry`); clearing `bind->table_entry = nullptr` in `TryPushdownAggregate` ensures `OracleTableScanStatistics` returns `nullptr` without indexing base-table metadata with synthetic aggregate IDs.
- `KeywordHelper::WriteQuoted` is `[[deprecated]]` in DuckDB v2.0.1; `src/oracle_optimizer.cpp` uses `KeywordHelper::WriteQuotedAndEscaped(name, '"')` matching `src/oracle_scan.cpp`.
- `make lint` (`format-check`) fails in this offline sandbox because DuckDB's `format_venv` attempts to install `black==24.*` from PyPI. Verified directly with `clang-format --dry-run --Werror src/include/oracle_optimizer.hpp src/oracle_optimizer.cpp`, `make tidy-check`, and `clang-tidy -p build/tidy src/oracle_optimizer.cpp` (0 warnings).
- Live SQL pushdown (`LIMIT`, `TopN`, `COUNT(*)`/`COUNT(col)`/`MIN`/`MAX`, `DISTINCT`) activates once `t09` registers `RegisterOracleOptimizerExtension` in `src/oracle_settings.cpp` and is verified against live Oracle in Chapter 3.
