---
type: Task
id: "tests-ci-docs-and-knowledge:t04"
chapter_id: tests-ci-docs-and-knowledge
title: "Sync DuckDB Extension, Pushdown Knowledge & Suppression References"
description: "Synchronize drifted DuckDB extension and pushdown OKF knowledge chapters and update FP-DDB-01 suppression wording while preserving FP-DDB-01..FP-DDB-05 and SetChildCardinality invariants."
status: draft
worksheet_format: compact
state: completed
priority: P2
verification_strategy: documentation_validation
depends_on: []
read_set:
  - ".agents/bundles/knowledge/domains/duckdb-extension.md:1-132"
  - ".agents/bundles/knowledge/patterns/duckdb-pushdown.md:1-108"
  - ".agents/skills/review-duckdb-extension/references/false-positive-suppressions.md:1-12"
  - "src/oracle_functions.cpp:203-228"
  - "src/storage/oracle_table_entry.cpp:307-317"
  - "src/oracle_pushdown.cpp::OraclePushdownComplexFilter"
  - "src/oracle_pushdown.cpp::ConstantToSQL"
  - "src/oracle_scan.cpp::BuildOutputColumnMapping"
files:
  - .agents/bundles/knowledge/domains/duckdb-extension.md
  - .agents/bundles/knowledge/patterns/duckdb-pushdown.md
  - .agents/skills/review-duckdb-extension/references/false-positive-suppressions.md
tests: []
estimated_loc: 110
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
  at: "2026-12-11T01:16:07Z"
created_at: "2026-12-11T01:16:07Z"
commit: 304f0bd
tags: [okf, duckdb, pushdown, docs, knowledge]
sources:
  - id: duckdb-ext-kb
    resource: "repo:.agents/bundles/knowledge/domains/duckdb-extension.md"
    title: "DuckDB 2.0 extension APIs knowledge chapter"
  - id: pushdown-kb
    resource: "repo:.agents/bundles/knowledge/patterns/duckdb-pushdown.md"
    title: "DuckDB filter and projection pushdown knowledge chapter"
  - id: fp-ddb
    resource: "repo:.agents/skills/review-duckdb-extension/references/false-positive-suppressions.md"
    title: "FP-DDB-01..FP-DDB-05 suppression rules"
  - id: funcs-cpp
    resource: "repo:src/oracle_functions.cpp::RegisterOracleFunctions"
    title: "Live TableFunction registration flags"
  - id: pushdown-cpp
    resource: "repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter"
    title: "Live complex filter pushdown implementation"
completed_at: 2026-12-11T05:19:48Z
---

# Sync DuckDB Extension, Pushdown Knowledge & Suppression References

## Objective & Scope Boundary

Bring the DuckDB extension domain chapter, pushdown pattern chapter, and `FP-DDB-01` suppression text into exact alignment with live `main` code (`filter_pushdown = false`, `OraclePushdownComplexFilter`, `NVARCHAR2` `N'...'` literals, and `NLS_SORT = 'BINARY'`) while preserving OKF `v0.3` rules, `SetChildCardinality`, and `FP-DDB-01`..`FP-DDB-05`[^duckdb-ext-kb][^pushdown-kb][^fp-ddb].

## Bounded Read Manifest

- `.agents/bundles/knowledge/domains/duckdb-extension.md:1-132`
- `.agents/bundles/knowledge/patterns/duckdb-pushdown.md:1-108`
- `.agents/skills/review-duckdb-extension/references/false-positive-suppressions.md:1-12`
- `src/oracle_functions.cpp:203-228`
- `src/storage/oracle_table_entry.cpp:307-317`
- `src/oracle_pushdown.cpp::OraclePushdownComplexFilter`
- `src/oracle_pushdown.cpp::ConstantToSQL`
- `src/oracle_scan.cpp::BuildOutputColumnMapping`

## Contracts & Edge Cases

1. **`.agents/bundles/knowledge/domains/duckdb-extension.md`**:
   - Update `sources:` to add `repo:src/oracle_functions.cpp::RegisterOracleFunctions` (where `oracle_scan` and `oracle_query` are registered)[^funcs-cpp].
   - Correct the truth block (line 37), code snippet (lines 109-118), and callback table (lines 123-132):
     - Set `filter_pushdown = false` (not `true`) and remove `filter_prune = true` and `OraclePushdownFilterSet` from the registration snippet and table.
     - Document that all `WHERE` predicates route through `pushdown_complex_filter = OraclePushdownComplexFilter` (`src/oracle_pushdown.cpp`), while `projection_pushdown = true` and `BuildOutputColumnMapping` prune unused columns in `OracleInitGlobal`.
     - Preserve the `SetChildCardinality` invariant, DuckDB 2.0 const/mutable vector rules, and `UnifiedVectorFormat` sections intact.
   - Update `verified[]` with `by: agent:bb-learn`, current UTC timestamp (`>= generated.at`), and current `HEAD` short commit SHA.
2. **`.agents/bundles/knowledge/patterns/duckdb-pushdown.md`**:
   - Replace the dead `OraclePushdownFilterSet` source URI on line 24 with `repo:src/oracle_pushdown.cpp::ConstantToSQL` (rename `id: pushdown-set` to `pushdown-const` and update every inline footnote reference so zero dangling citations remain).
   - Remove retired `TableFilterSet`, `OraclePushdownFilterSet`, `filter_prune = true`, and `OCIStmtPrepare` references; document:
     - `filter_pushdown = false` + `pushdown_complex_filter = OraclePushdownComplexFilter` extracting `TryExtractComparison`, `TryExtractBetween`, `TryExtractIsNull`, `TryExtractIn`, and `TryExtractLike` (`~~`, `like_escape`, `prefix`, `suffix`, `contains`) while leaving unsupported expressions in `plan.residual_expressions` for DuckDB local evaluation[^pushdown-cpp].
     - `NVARCHAR2` string literal pushdown emitting `N'...'` (enabled by `OCI_NCHAR_LITERAL_REPLACE_ON`) and `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` ensuring Oracle range comparisons match DuckDB UTF-8 binary ordering.
     - Statement preparation via `PrepareOCIStatement` / `PrepareSharedOCIStatement` (`OCIStmtPrepare2`) deferred to `OracleInitGlobal`.
   - Keep `<!-- truth: start --> ... <!-- truth: end -->` under 40 lines, zero standalone `---` body rules, and update `verified[]` (`agent:bb-learn`, UTC `at >= generated.at`, `commit`).
3. **`.agents/skills/review-duckdb-extension/references/false-positive-suppressions.md`**:
   - Preserve all five suppression IDs (`FP-DDB-01` through `FP-DDB-05`) and keep `FP-DDB-02`..`FP-DDB-05` intact.
   - Update `FP-DDB-01` to drop the retired `FilterToSQL` and `TableFilterSet` references. Document that `oracle_scan`, `oracle_query`, and `OracleTableEntry::GetScanFunction` set `filter_pushdown = false` and route pushdown through `OraclePushdownComplexFilter` (`src/oracle_pushdown.cpp`), leaving unsupported expressions, empty-string comparisons, and dynamic filters in `residual_expressions`.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| OKF strict validation | `bb validate --okf --strict --workspace . --json` | `"valid": true` and zero `findings` |
| Retired symbol check | `grep -rn "OraclePushdownFilterSet\|FilterToSQL\|filter_prune" .agents/bundles/knowledge/domains/duckdb-extension.md .agents/bundles/knowledge/patterns/duckdb-pushdown.md .agents/skills/review-duckdb-extension/references/false-positive-suppressions.md` | Zero matches |
| Suppression preservation | Inspect `false-positive-suppressions.md` | All five IDs `FP-DDB-01`..`FP-DDB-05` present |
| Prose lint | `bb design check .agents/bundles/knowledge/domains/duckdb-extension.md .agents/bundles/knowledge/patterns/duckdb-pushdown.md --json` | Zero errors |

## Verification

- OKF bundle validation: `bb validate --okf --strict --workspace . --json`
- Prose lint: `bb design check .agents/bundles/knowledge/domains/duckdb-extension.md .agents/bundles/knowledge/patterns/duckdb-pushdown.md .agents/skills/review-duckdb-extension/references/false-positive-suppressions.md --json`
- Retired symbol check: `python3 -c 'import pathlib, re; pat = re.compile(r"OraclePushdownFilterSet|FilterToSQL|filter_prune"); hits = [f"{p}:{i}" for p in [".agents/bundles/knowledge/domains/duckdb-extension.md", ".agents/bundles/knowledge/patterns/duckdb-pushdown.md", ".agents/skills/review-duckdb-extension/references/false-positive-suppressions.md"] for i, l in enumerate(pathlib.Path(p).read_text().splitlines(), 1) if pat.search(l)]; assert not hits, hits'`

## Acceptance Criteria

- [ ] `domains/duckdb-extension.md` accurately documents `filter_pushdown = false`, `pushdown_complex_filter = OraclePushdownComplexFilter`, `SetChildCardinality`, and refreshed `verified[]`.
- [ ] `patterns/duckdb-pushdown.md` removes retired `OraclePushdownFilterSet` / `TableFilterSet` / `OCIStmtPrepare` references, documents `NVARCHAR2` `N'...'` pushdown and `NLS_SORT = 'BINARY'`, and uses only valid `repo:` URIs.
- [ ] `review-duckdb-extension/references/false-positive-suppressions.md` preserves `FP-DDB-01`..`FP-DDB-05` with updated `FP-DDB-01` wording citing `OraclePushdownComplexFilter` and `filter_pushdown = false`.
- [ ] `bb validate --okf --strict --workspace . --json` reports `"valid": true` with zero errors.
