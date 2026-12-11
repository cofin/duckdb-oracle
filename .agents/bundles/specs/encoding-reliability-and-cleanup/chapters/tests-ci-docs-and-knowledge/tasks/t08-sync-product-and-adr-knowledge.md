---
type: Task
id: "tests-ci-docs-and-knowledge:t08"
chapter_id: tests-ci-docs-and-knowledge
title: "Sync Product Docs, Extension Architecture & ADR-001 URIs"
description: "Fix dead OCIInitClient URIs and stale filter_prune or OCIEnvCreate claims in product.md, duckdb-extension-architecture.md, and adr-001-in-tree-oci-c-abi-lazy-loading.md."
status: draft
worksheet_format: compact
state: completed
priority: P2
verification_strategy: documentation_validation
depends_on: []
read_set:
  - ".agents/bundles/product/product.md:1-60"
  - ".agents/bundles/knowledge/architecture/duckdb-extension-architecture.md:1-80"
  - ".agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md:1-70"
files:
  - .agents/bundles/product/product.md
  - .agents/bundles/knowledge/architecture/duckdb-extension-architecture.md
  - .agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md
tests: []
estimated_loc: 60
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
  at: "2026-12-11T02:35:00Z"
created_at: "2026-12-11T02:35:00Z"
commit: 304f0bd
tags: [okf, docs, architecture, adr]
sources:
  - id: product-doc
    resource: "repo:.agents/bundles/product/product.md"
    title: "Product overview OKF document"
  - id: ddb-arch-kb
    resource: "repo:.agents/bundles/knowledge/architecture/duckdb-extension-architecture.md"
    title: "DuckDB extension architecture OKF chapter"
  - id: adr-001
    resource: "repo:.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md"
    title: "ADR-001 in-tree OCI C ABI lazy loading"
completed_at: 2026-12-11T05:28:22Z
---

# Sync Product Docs, Extension Architecture & ADR-001 URIs

## Objective & Scope Boundary

Fix remaining dead `repo:` URIs and drifted claims in `.agents/bundles/product/product.md`, `.agents/bundles/knowledge/architecture/duckdb-extension-architecture.md`, and `.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md` so the entire OKF `v0.3` bundle stays consistent with live `main` code[^product-doc][^ddb-arch-kb][^adr-001].

## Bounded Read Manifest

- `.agents/bundles/product/product.md:1-60`
- `.agents/bundles/knowledge/architecture/duckdb-extension-architecture.md:1-80`
- `.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md:1-70`

## Contracts & Edge Cases

1. **`.agents/bundles/product/product.md`**:
   - Replace dead `repo:src/oracle_oci_api.cpp::OCIInitClient` URI and mentions with `repo:src/oracle_oci_api.cpp::EnsureOCILoaded` and refresh `verified[]`.
2. **`.agents/bundles/knowledge/architecture/duckdb-extension-architecture.md`**:
   - Remove stale `filter_prune` wiring claims (aligning with `t04`'s `duckdb-extension.md` update: `projection_pushdown = true`, `filter_pushdown = false`, `pushdown_complex_filter = OraclePushdownComplexFilter`) and refresh `verified[]`.
3. **`.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md`**:
   - Replace dead `repo:src/oracle_oci_api.cpp::OCIInitClient` URI with `repo:src/oracle_oci_api.cpp::EnsureOCILoaded`, update `22` functions / `OCIEnvCreate` / `ResolveSymbols` / `std::call_once` prose to `23` functions / `OCIEnvNlsCreate` / `EnsureOCILoaded`, and refresh `verified[]`.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| OKF strict validation | `bb validate --okf --strict --workspace . --json` | `"valid": true` and zero `findings` |
| Dead URI check | Check all 3 files for `OCIInitClient`, `OCIEnvCreate`, `filter_prune` | Zero stale matches |
| Prose lint | `bb design check` on the 3 files | Zero errors |

## Verification

- OKF bundle validation: `bb validate --okf --strict --workspace . --json`
- Prose lint: `bb design check .agents/bundles/product/product.md .agents/bundles/knowledge/architecture/duckdb-extension-architecture.md .agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md --json`

## Acceptance Criteria

- [ ] `product/product.md`, `architecture/duckdb-extension-architecture.md`, and `decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md` contain zero dead `OCIInitClient`, `OCIEnvCreate`, or `filter_prune` references and refresh `verified[]`.
- [ ] `bb validate --okf --strict --workspace . --json` and `bb design check` exit `0`.
