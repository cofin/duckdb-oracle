---
type: Pattern
title: DuckDB Filter & Projection Pushdown Optimization
description: Translating DuckDB complex filter expressions and column projections into Oracle SQL WHERE clauses and projection lists.
x-scope: pattern
x-domain: duckdb
status: stable
tags: [duckdb, pushdown, complex-filter, query-optimization, sql-generation]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T05:16:06Z
    commit: 293c117
sources:
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::BuildOutputColumnMapping
    title: Projection pushdown and column pruning in OracleInitGlobal
  - id: pushdown-complex
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: Complex filter pushdown extraction and residual expression preservation
  - id: pushdown-const
    resource: repo:src/oracle_pushdown.cpp::ConstantToSQL
    title: Constant SQL formatting, empty-string guard, and NVARCHAR2 N-literal emission
---

# DuckDB Filter & Projection Pushdown Optimization

<!-- truth: start -->
- Defer Oracle `SELECT` query generation and statement preparation via `PrepareOCIStatement` (`OCIStmtPrepare2`) to `OracleInitGlobal` (`src/oracle_scan.cpp`), using `projection_pushdown = true` and `BuildOutputColumnMapping(input.column_ids, input.projection_ids, ...)` so unused columns are omitted from the `SELECT` list and `OCIDefineByPos` buffers[^oracle-scan].
- Set `filter_pushdown = false` and route all `WHERE` predicates through `pushdown_complex_filter = OraclePushdownComplexFilter` (`src/oracle_pushdown.cpp`), which runs `TryExtractComparison`, `TryExtractBetween`, `TryExtractIsNull`, `TryExtractIn`, and `TryExtractLike` (`~~`, `like_escape`, `prefix`, `suffix`, `contains`) and leaves unsupported expressions in `plan.residual_expressions` for DuckDB local evaluation[^pushdown-complex].
- Never push empty string literals (`''`) into Oracle `WHERE` clauses (`ConstantToSQL` and `TryExtractLike` in `src/oracle_pushdown.cpp`), because Oracle treats `''` as `NULL` (`UNKNOWN` in comparisons) whereas DuckDB treats `''` as a non-null zero-length string[^pushdown-const].
- Emit `N'...'` for pure ASCII and `UNISTR('...')` (UTF-16 code units with surrogate pairs for `> U+FFFF`) for non-ASCII national character literals (`NVARCHAR2`, `NCHAR`, `NATIONAL CHAR`, `NATIONAL CHARACTER`) in `ConstantToSQL` and `TryExtractLike`, backed by `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` at session initialization so Oracle predicates preserve all Unicode planes on both `AL32UTF8` and single-byte databases and match DuckDB UTF-8 binary ordering[^pushdown-const].
<!-- truth: end -->

DuckDB Oracle implements both **Projection Pushdown** and **Filter Pushdown** across `src/oracle_scan.cpp` and `src/oracle_pushdown.cpp` so only referenced columns and matching rows cross the network[^oracle-scan][^pushdown-complex].

## 1. Projection Pushdown & Column Pruning (`OracleInitGlobal`)

When a query requests a subset of columns (`SELECT colA FROM ora.table WHERE colB = 10`), DuckDB passes `input.column_ids` and `input.projection_ids` to `OracleInitGlobal` (`src/oracle_scan.cpp`) under `projection_pushdown = true`[^oracle-scan]:

```cpp
// In OracleInitGlobal: map projected output columns back to active bind columns
state->column_mapping = BuildOutputColumnMapping(input.column_ids, input.projection_ids, bind.column_names.size());
```

- When `input.projection_ids` is populated, `BuildOutputColumnMapping` maps each output vector column (`0..projection_ids.size()-1`) to `input.column_ids[input.projection_ids[i]]`.
- Unreferenced columns are excluded from `state->active_bind_cols`, omitting them from both the generated Oracle `SELECT` list and OCI `OCIDefineByPos` buffer allocations.
- Raw `oracle_query` scans with duplicate output column names disable column pruning (`cannot_prune_query_columns`) to avoid ambiguous outer projections.
- Final SQL query construction and statement preparation via `PrepareOCIStatement` (`OCIStmtPrepare2`) are deferred to `OracleInitGlobal` after the optimizer finishes projection and `OraclePushdownComplexFilter`[^oracle-scan].

## 2. Complex Filter Pushdown (`OraclePushdownComplexFilter`)

`oracle_scan`, `oracle_query`, and `OracleTableEntry::GetScanFunction` set `filter_pushdown = false` and register `pushdown_complex_filter = OraclePushdownComplexFilter` (`src/oracle_pushdown.cpp`)[^pushdown-complex]:

```
OraclePushdownComplexFilter(expressions)
       |
       +---> TryExtractComparison  (=, !=, <, <=, >, >=)
       +---> TryExtractBetween     (BETWEEN / open or half-open bounds)
       +---> TryExtractIsNull      (IS NULL / IS NOT NULL)
       +---> TryExtractIn          (IN with 1..100 non-NULL constants)
       +---> TryExtractLike        (~~, like_escape, prefix, suffix, contains)
       +---> Fallback              (retained in plan.residual_expressions for DuckDB)
```

### Translating to Oracle SQL (`src/oracle_pushdown.cpp`)

`OraclePushdownComplexFilter` checks `bind.settings.enable_pushdown`, skips pushdown when duplicate column names are present, and evaluates each expression against `bind.pushdown_eligible[col_idx]` and `bind.oracle_type_names[col_idx]`[^pushdown-complex]:

```cpp
OraclePushdownPlan plan;
plan.clauses = bind.pushdown_clauses;
for (auto &expr : expressions) {
	string clause;
	if (TryExtractComparison(*expr, bind.column_names, get.GetColumnIds(), bind.pushdown_eligible,
	                         bind.oracle_type_names, clause) ||
	    TryExtractBetween(*expr, bind.column_names, get.GetColumnIds(), bind.pushdown_eligible,
	                      bind.oracle_type_names, clause) ||
	    TryExtractIsNull(*expr, bind.column_names, get.GetColumnIds(), bind.pushdown_eligible, clause) ||
	    TryExtractIn(*expr, bind.column_names, get.GetColumnIds(), bind.pushdown_eligible, bind.oracle_type_names,
	                 clause) ||
	    TryExtractLike(*expr, bind.column_names, get.GetColumnIds(), bind.pushdown_eligible, bind.oracle_type_names,
	                   clause)) {
		plan.clauses.push_back(std::move(clause));
		continue;
	}
	plan.residual_expressions.push_back(std::move(expr));
}
expressions = std::move(plan.residual_expressions);
```

### Supported Pushdown Predicates

| DuckDB Expression | Generated Oracle SQL | Safe Types & Notes |
| :--- | :--- | :--- |
| `col = 'ABC'` (`TryExtractComparison`) | `"COL" = 'ABC'` (or `N'ABC'` for `NVARCHAR2`) | Numeric (finite), `VARCHAR2`/`NVARCHAR2` (non-empty), `DATE`, `TIMESTAMP` |
| `col BETWEEN 100 AND 200` (`TryExtractBetween`) | `"COL" BETWEEN 100 AND 200` (or `>` / `<` pair) | Finite non-NULL bounds; supports inclusive and exclusive bounds |
| `col IS NULL` / `col IS NOT NULL` (`TryExtractIsNull`) | `"COL" IS NULL` / `"COL" IS NOT NULL` | All pushdown-eligible columns |
| `col IN (1, 2, 3)` (`TryExtractIn`) | `"COL" IN (1, 2, 3)` | 1 to 100 non-NULL constants |
| `col LIKE 'P%'` / `like_escape` / `prefix` / `suffix` / `contains` (`TryExtractLike`) | `"COL" LIKE 'P%' ESCAPE '\'` (or `N'...'` for `NVARCHAR2`) | `VARCHAR2`, `NVARCHAR2`, `VARCHAR` (non-empty patterns) |

### National Character Literals & Binary Collation

- **National character pushdown**: `ConstantToSQL` and `TryExtractLike` inspect `oracle_type_name` via `IsNationalCharOracleType` (`NVARCHAR2`, `NCHAR`, `NATIONAL CHAR`, `NATIONAL CHARACTER`) and format literals via `TryQuoteOracleStringLiteral`: pure ASCII uses `N'...'`, while non-ASCII UTF-8 strings use `UNISTR('...')` with `\XXXX` BMP escapes and UTF-16 surrogate-pair escapes for 4-byte supplementary code points (`> U+FFFF`)[^pushdown-const]. This avoids OCI's client-side `OCI_NCHAR_LITERAL_REPLACE_ON` `ORA-30186` bug on supplementary UTF-8 while remaining lossless even against legacy single-byte database character sets.
- **Binary ordering parity**: Session initialization executes `ALTER SESSION SET ... NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` (`src/oracle_connection_manager.cpp`) so pushed-down string range predicates (`<`, `<=`, `>`, `>=`, `BETWEEN`) follow UTF-8 binary ordering matching DuckDB.

### Fallback Invariant

If an expression contains unsupported functions, dynamic filters, non-finite floats, `TIMESTAMP_TZ`, empty-string literals, or ineligible columns, extraction returns `false`. `OraclePushdownComplexFilter` moves the expression into `plan.residual_expressions` and assigns it back to `expressions`, so DuckDB evaluates the predicate locally on the fetched chunks[^pushdown-complex][^pushdown-const].
