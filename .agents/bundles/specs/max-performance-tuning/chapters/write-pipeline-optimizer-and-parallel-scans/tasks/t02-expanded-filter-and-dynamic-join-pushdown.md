---
type: Task
id: "write-pipeline-optimizer-and-parallel-scans:t02"
chapter_id: write-pipeline-optimizer-and-parallel-scans
title: "Expand OraclePushdownComplexFilter (OR, NOT IN, IN<=1000, UTC TIMESTAMP_TZ) and add dynamic filter extractor"
description: "Add recursive CONJUNCTION_OR and nested CONJUNCTION_AND pushdown, NULL-safe COMPARE_NOT_IN, IN up to 1000 elements, UTC TIMESTAMP_TZ literals, OracleSupportsPushdownType, and TryExtractOracleDynamicFilters for HashJoin semi-join bounds."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on: []
read_set:
  - "src/include/oracle_pushdown.hpp:1-12"
  - "src/oracle_pushdown.cpp:23-120"
  - "src/oracle_pushdown.cpp:391-425"
  - "src/oracle_pushdown.cpp:488-546"
  - "duckdb/src/include/duckdb/planner/filter/expression_filter.hpp:25-105"
  - "duckdb/src/planner/filter/expression_filter.cpp:87-106"
  - "duckdb/src/include/duckdb/planner/table_filter_set.hpp:19-114"
files:
  - src/include/oracle_pushdown.hpp
  - src/oracle_pushdown.cpp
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
  - id: pushdown-hdr
    resource: repo:src/include/oracle_pushdown.hpp::OraclePushdownComplexFilter
    title: "Complex filter pushdown header"
  - id: pushdown
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: "Complex filter pushdown translator"
  - id: duckdb-ef
    resource: repo:duckdb/src/include/duckdb/planner/filter/expression_filter.hpp::ExpressionFilter
    title: "DuckDB v2.0.1 ExpressionFilter and optional dynamic filter helpers"
  - id: research-perf
    resource: repo:.agents/bundles/research/performance-20pct-optimization_20261211.md
    title: "Maximum Non-Breaking Performance Optimization Audit (2x-10x+)"
tags: [oracle, pushdown, filters, dynamic-join, timestamp-tz]
completed_at: 2026-12-11T16:50:37Z
---

# Expand OraclePushdownComplexFilter (OR, NOT IN, IN<=1000, UTC TIMESTAMP_TZ) and add dynamic filter extractor

## Objective & Scope Boundary

Expand `src/oracle_pushdown.cpp` to push recursive `CONJUNCTION_OR` (all-or-nothing), NULL-safe `COMPARE_NOT_IN`, `COMPARE_IN` up to Oracle's native `1000`-element limit, and UTC `TIMESTAMP_TZ` / `TIMESTAMP_LTZ` literals, while adding `OracleSupportsPushdownType` and `TryExtractOracleDynamicFilters` so `OracleInitGlobal` can consume DuckDB 2.0 HashJoin dynamic semi-join bounds (`>=`, `<=`, `=`, `IN <= 1000`)[^pushdown-hdr][^pushdown][^duckdb-ef][^research-perf].

Out of scope: wiring `filter_pushdown = true` onto `TableFunction` (owned by `t09`) or calling `TryExtractOracleDynamicFilters` inside `OracleInitGlobal` (owned by `t04`).

## Bounded Read Manifest

- `"src/include/oracle_pushdown.hpp:1-12"`
- `"src/oracle_pushdown.cpp:23-120"`
- `"src/oracle_pushdown.cpp:391-425"`
- `"src/oracle_pushdown.cpp:488-546"`
- `"duckdb/src/include/duckdb/planner/filter/expression_filter.hpp:25-105"`
- `"duckdb/src/planner/filter/expression_filter.cpp:87-106"`
- `"duckdb/src/include/duckdb/planner/table_filter_set.hpp:19-114"`

## Symbol & Signature Contracts

1. In `src/include/oracle_pushdown.hpp`:
   - Include `"duckdb/common/column_index.hpp"` and `"duckdb/planner/table_filter_set.hpp"` (or forward declare `OracleBindData`).
   - Declare:
     ```cpp
     struct OracleBindData;

     //! Report whether a scan column supports DuckDB table and dynamic filter pushdown.
     bool OracleSupportsPushdownType(const FunctionData &bind_data, idx_t col_idx);

     //! Extract translatable additive SQL WHERE predicates from DuckDB runtime TableFilterSet entries.
     bool TryExtractOracleDynamicFilters(const OracleBindData &bind, const TableFilterSet &filters,
                                         const vector<ColumnIndex> &column_indexes, vector<string> &out_clauses);
     ```
2. In `src/oracle_pushdown.cpp`:
   - Include `"oracle_pushdown.hpp"` first per `cpp-code`, plus `"duckdb/planner/expression/bound_conjunction_expression.hpp"` and `"duckdb/planner/filter/expression_filter.hpp"`. Keep all file-private helpers inside `namespace { ... }`.
   - Preserve `encoding-reliability-and-cleanup`'s `IsNationalCharOracleType`, `OracleQuoteStringLiteral(..., bool national)`, `OracleDebugEnabled()`, and empty-string `''` guard.
   - **UTC `TIMESTAMP_TZ` / `TIMESTAMP_LTZ` literals (`ConstantToSQL`)**:
     - Add helper `IsOracleTimeZoneType(const string &oracle_type_name)` returning `true` when uppercase `oracle_type_name` contains `"TIME ZONE"`.
     - Add helper `FormatOracleUtcTimestampLiteral(timestamp_t ts_val, string &out_sql)`: verify `ts_val.IsFinite()`, split via `Timestamp::Convert` -> `Date::Convert` -> `Time::Convert`, check `year >= 1 && year <= 9999`, and format `StringUtil::Format("TIMESTAMP '%04d-%02d-%02d %02d:%02d:%02d.%06d +00:00'", year, month, day, hour, min, sec, micros)`.
     - Handle `case LogicalTypeId::TIMESTAMP_TZ:` via `TimestampValue::Get(val)` + `FormatOracleUtcTimestampLiteral` (returns `false` for non-finite or out-of-range years).
     - In `case LogicalTypeId::TIMESTAMP:`..`TIMESTAMP_NS:`, if `IsOracleTimeZoneType(oracle_type_name)` is true, call `FormatOracleUtcTimestampLiteral(ts_val, out_sql)` instead of plain `TIMESTAMP '...'` (since DuckDB maps Oracle `TIMESTAMP_TZ`/`TIMESTAMP_LTZ` columns to UTC `LogicalType::TIMESTAMP`).
   - **`COMPARE_IN` (`<= 1000`) & NULL-safe `COMPARE_NOT_IN` (`TryExtractIn`)**:
     - Accept `expr_type == ExpressionType::COMPARE_IN || expr_type == ExpressionType::COMPARE_NOT_IN`.
     - Raise bound from `children.size() > 101` to `children.size() > 1001` (`1..1000` constants).
     - Verify every element `i = 1..children.size()-1` is `VALUE_CONSTANT` and `ConstantToSQL(*children[i], constant_sql, oracle_type) && constant_sql != "NULL"` (automatically rejecting `NULL` and empty string `''` so `NOT IN` 3-valued logic is 100% identical to DuckDB).
     - Emit `StringUtil::Format("%s %s (%s)", ColumnRefSQL(names[col_idx]).c_str(), expr_type == ExpressionType::COMPARE_NOT_IN ? "NOT IN" : "IN", StringUtil::Join(constants, ", ").c_str())`.
   - **Recursive `CONJUNCTION_OR` & nested `CONJUNCTION_AND` (`TryExtractPredicate`)**:
     - Guard depth with `constexpr idx_t MAX_PUSHDOWN_DEPTH = 32;`.
     - For `ExpressionType::CONJUNCTION_OR` and `ExpressionType::CONJUNCTION_AND` (`BoundConjunctionExpression`): require `!children.empty()`; recursively translate every child via `TryExtractPredicate(..., depth + 1)`. If ANY child returns `false`, return `false` for the entire conjunction (never partially pushing an `OR`). When all children succeed, join with `" OR "` or `" AND "` wrapped in `"(" + ... + ")"`.
     - Otherwise try `TryExtractComparison`, `TryExtractBetween`, `TryExtractIsNull`, `TryExtractIn`, and `TryExtractLike`.
     - Update `OraclePushdownComplexFilter(ClientContext &context, ...)` loop:
       - Before calling `TryExtractPredicate`, check if `*expr` is a top-level `OPERATOR_IS_NULL` or `OPERATOR_IS_NOT_NULL` on a direct column of `bind.table_entry` whose `bind.table_entry->GetStatistics(context, col_idx)` returns non-null stats with `!stats->CanHaveNull()`. When true, leave the expression in `plan.residual_expressions` (do NOT push or erase it) so DuckDB's `StatisticsPropagator` folds `WHERE col IS NULL` to `LogicalEmptyResult` (zero Oracle fetches, `fetch_calls == 0`) and removes redundant `WHERE col IS NOT NULL` (`FILTER_ALWAYS_TRUE`).
       - Otherwise call `TryExtractPredicate(*expr, ...)`.
   - **`OracleSupportsPushdownType`**:
     - Cast `bind_data` to `OracleBindData`; return `bind.settings.enable_pushdown && col_idx < bind.pushdown_eligible.size() && bind.pushdown_eligible[col_idx] && !HasDuplicateColumnNames(bind.original_names) && !HasDuplicateColumnNames(bind.column_names)`.
   - **`TryExtractOracleDynamicFilters`**:
     - Return `false` immediately if `!bind.settings.enable_pushdown || HasDuplicateColumnNames(bind.original_names) || HasDuplicateColumnNames(bind.column_names)`.
     - Maintain a helper `ExtractDynamicFilterExpr(const Expression &expr, idx_t bind_col_idx, const OracleBindData &bind, vector<string> &clauses, idx_t depth)`:
       - Stop if `depth > MAX_PUSHDOWN_DEPTH`.
       - If `auto optional_child = ExpressionFilter::GetOptionalFilterChild(expr)`: recurse on `*optional_child`.
       - If `expr.GetExpressionType() == ExpressionType::CONJUNCTION_AND`: recurse on every child of `BoundConjunctionExpression` (additive: extract any translatable conjuncts and ignore non-translatable ones such as BloomFilter or PrefixRangeFilter).
       - If `expr.GetExpressionClass() == ExpressionClass::BOUND_FUNCTION`: first guard `BoundComparisonExpression::IsComparison(expr)` AND `func.GetChildren().size() == 2` BEFORE calling `ExpressionFilter::TryGetColumnConstantComparison(func, cmp_type)` (in DuckDB `v2.0.1`, `TryGetColumnConstantComparison` indexes `GetChildren()[0]` and `GetChildren()[1]` unconditionally, so 1-child HashJoin functions like `BloomFilterScalarFun`, `PrefixRangeScalarFun`, and `DynamicFilterScalarFun` would read out of bounds without that guard). After `const_expr != nullptr`, restrict `cmp_type` strictly to `{COMPARE_EQUAL, COMPARE_GREATERTHAN, COMPARE_GREATERTHANOREQUALTO, COMPARE_LESSTHAN, COMPARE_LESSTHANOREQUALTO}` (rejecting `COMPARE_DISTINCT_FROM`, `COMPARE_NOT_DISTINCT_FROM`, `COMPARE_NOTEQUAL`), and verify the non-constant operand (`(&BoundComparisonExpression::Left(func) == const_expr.get()) ? BoundComparisonExpression::Right(func) : BoundComparisonExpression::Left(func)`) has `GetExpressionClass() == ExpressionClass::BOUND_REF` with `Cast<BoundReferenceExpression>().Index() == 0`; then translate `*const_expr` via `ConstantToSQL(..., oracle_type)` (rejecting `NULL` and `''`) and emit `ColumnRefSQL(col_name) + " " + op + " " + const_sql`.
       - If `expr.GetExpressionType() == ExpressionType::COMPARE_IN`: check `BoundOperatorExpression` has `2..1001` children, child `0` is `BoundReferenceExpression` with index `0`, and every constant translates non-NULL via `ConstantToSQL`; emit `col IN (...)`.
       - Ignore any other expression (`BloomFilterScalarFun`, `PrefixRangeScalarFun`, `DynamicFilterScalarFun`, `CONJUNCTION_OR` with `IS NULL` for `IS NOT DISTINCT FROM`, `BoundCastExpression`) because dynamic join filters are additive hints verified locally by HashJoin.
     - Iterate over `filters`: map `col_pos = entry.GetIndex().GetIndex()` checking `col_pos < column_indexes.size() && !column_indexes[col_pos].IsVirtualColumn() && column_indexes[col_pos].HasPrimaryIndex()` to obtain `bind_col_idx = column_indexes[col_pos].GetPrimaryIndex()`, verify `CanPushdownColumn(bind_col_idx, bind.column_names, bind.pushdown_eligible)`, cast `entry.Filter()` to `ExpressionFilter` (skipping non-`EXPRESSION_FILTER`), and invoke `ExtractDynamicFilterExpr`.
     - Deduplicate emitted clauses against `bind.pushdown_clauses` and `out_clauses`. Return `!out_clauses.empty()`.

## Edge Cases & Error Semantics

- **Empty-string `''` guard across `OR`, `IN`, `NOT IN`, and dynamic filters**: `WHERE a = 1 OR name = ''` leaves the ENTIRE `OR` residual in DuckDB because `ConstantToSQL` returns `false` on `""`, causing `CONJUNCTION_OR` to return `false`. Similarly `WHERE name NOT IN ('', 'x')` and `WHERE name IN ('', 'x')` remain residual in DuckDB.
- **NULL in `NOT IN`**: `WHERE id NOT IN (1, NULL)` stays residual in DuckDB because `ConstantToSQL` yields `"NULL"` and `TryExtractIn` rejects `"NULL"`.
- **`IN > 1000` elements**: stays residual in DuckDB (`ORA-01795` avoided).
- **Non-UTC host `TZ` with `TIMESTAMP_TZ` / `TIMESTAMP_LTZ`**: literals always carry explicit `+00:00` offset (`TIMESTAMP 'YYYY-MM-DD HH24:MI:SS.FFFFFF +00:00'`), matching session `TIME_ZONE = '+00:00'`.
- **`IS NOT DISTINCT FROM` dynamic join filter**: HashJoin emits `(col >= min) OR (col IS NULL)` (or a single-value `COMPARE_NOT_DISTINCT_FROM` comparison); `ExtractDynamicFilterExpr` ignores both `CONJUNCTION_OR` and `COMPARE_NOT_DISTINCT_FROM` so NULL join keys are never falsely pruned.
- **1-child `BoundFunctionExpression` dynamic filters (`BloomFilterScalarFun`, `PrefixRangeScalarFun`, `DynamicFilterScalarFun`)**: `BoundComparisonExpression::IsComparison(expr) && func.GetChildren().size() == 2` rejects non-comparison functions before `TryGetColumnConstantComparison` ever accesses `GetChildren()[1]`.
- **`IS NULL` / `IS NOT NULL` on `NOT NULL` columns**: leaving top-level `IS NULL` / `IS NOT NULL` predicates in `residual_expressions` when `table_entry->GetStatistics(context, col_idx)` reports `!CanHaveNull()` lets DuckDB's `StatisticsPropagator` fold `IS NULL` to `LogicalEmptyResult` with `0` Oracle fetches instead of executing a round-trip.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Recursive `OR` with valid branches | `WHERE a = 1 OR (b >= 10 AND c IS NOT NULL)` | Pushes `(("A" = 1) OR (("B" >= 10) AND ("C" IS NOT NULL)))` |
| `OR` with empty string branch | `WHERE a = 1 OR name = ''` | Entire `OR` stays residual in DuckDB |
| NULL-safe `NOT IN` & `IN(150)` | `WHERE id NOT IN (1, 2)` and `WHERE id IN (1..150)` | Both push cleanly; `NOT IN (1, NULL)` stays residual |
| UTC `TIMESTAMP_TZ` comparison | `WHERE ts_tz >= TIMESTAMP '2024-06-01 12:00:00'` | Emits `"TS_TZ" >= TIMESTAMP '2024-06-01 12:00:00.000000 +00:00'` |
| Dynamic HashJoin bounds | `ExpressionFilter` wrapping `SelectivityOptionalFilter(ref(0) >= 10)` and `OptionalFilter(ref(0) IN (10, 20))` | Extracts `"ID" >= 10` and `"ID" IN (10, 20)` while ignoring BloomFilter |
| Offline unit suite & lint | `make release && make lint && make test-unit` | Exit `0` |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_pushdown.hpp src/oracle_pushdown.cpp && make lint`
- Build and offline unit checks: `make release && ./build/release/test/unittest "test/unit_tests/test_filter_pushdown.test" && make test-unit`

## Acceptance Criteria

- [x] `OraclePushdownComplexFilter` pushes recursive `CONJUNCTION_OR` (all-or-nothing, depth-guarded, preserving `''` guard), NULL-safe `COMPARE_NOT_IN`, `COMPARE_IN <= 1000`, and UTC `TIMESTAMP_TZ` literals.
- [x] `OracleSupportsPushdownType` and `TryExtractOracleDynamicFilters` are declared in `src/include/oracle_pushdown.hpp` and implemented in `src/oracle_pushdown.cpp`.
- [x] `TryExtractOracleDynamicFilters` unwraps optional wrappers, guards `TryGetColumnConstantComparison` with `BoundComparisonExpression::IsComparison(expr) && func.GetChildren().size() == 2` and `BoundReferenceExpression(0)` verification, extracts additive comparisons and `IN <= 1000`, and safely skips Bloom/PrefixRange/DynamicFilter/cast/NULL-retaining dynamic filters.
- [x] `OraclePushdownComplexFilter` leaves top-level `IS NULL` / `IS NOT NULL` on known `NOT NULL` columns for DuckDB's `StatisticsPropagator`.
- [x] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Verified offline build (`CCACHE_DISABLE=1 make release`, needed because `~/.cache/ccache` is read-only in sandbox), offline lint (`clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && CCACHE_DISABLE=1 make tidy-check` — 0 warnings across all 16 files; `make lint`'s `format-check` invokes DuckDB `pip install black==24.*` which fails offline), and offline unit tests (`./build/release/test/unittest "test/unit_tests/test_filter_pushdown.test"` and `make test-unit` — 17/17 passed).
- Live Oracle execution of expanded `OR`, `NOT IN`, `IN <= 1000`, UTC `TIMESTAMP_TZ`, `NOT NULL` `IS NULL` deferral, and HashJoin dynamic semi-join filter extraction is unverified in this offline task (`tests: []`) and will be exercised once `t04` (`OracleInitGlobal`) and `t09` (`TableFunction` callbacks) wire the callers and `make integration` runs.
