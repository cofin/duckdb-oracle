---
type: Task
id: "community-extensions-submission:t02"
chapter_id: community-extensions-submission
title: "Submit human-approved community-extensions PR, verify upstream CI, and sync OKF knowledge"
description: "Pause for explicit human sign-off to push chore/oracle-0.3.4 and open the PR against duckdb/community-extensions:main, verify upstream v2.0.1, v1.5.6, and docs-generation CI checks, and sync .agents/bundles/knowledge/domains/community-extensions.md in duckdb-oracle."
worksheet_format: full
status: draft
state: pending
priority: P1
verification_strategy: documentation_validation
depends_on:
  - "community-extensions-submission:t01"
read_set:
  - ".agents/bundles/knowledge/domains/community-extensions.md:1-122"
  - "description.yml:1-16"
files:
  - .agents/bundles/knowledge/domains/community-extensions.md
tests: []
estimated_loc: 35
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
created_at: 2026-12-11T02:40:00Z
commit: null
tags: [community-extensions, pr, ci, okf, knowledge]
sources:
  - id: comm-knowledge
    resource: "repo:.agents/bundles/knowledge/domains/community-extensions.md"
    title: "OKF knowledge chapter tracking published community-extensions pins"
  - id: desc-yml
    resource: "repo:description.yml"
    title: "Canonical duckdb-oracle extension descriptor"
  - id: upstream-build-wf
    resource: "https://github.com/duckdb/community-extensions/blob/main/.github/workflows/build.yml"
    title: "Upstream DuckDB v2.0.1 CI workflow"
  - id: upstream-variegata
    resource: "https://github.com/duckdb/community-extensions/blob/main/.github/workflows/build_variegata.yml"
    title: "Upstream DuckDB v1.5.6 CI workflow"
---

# Submit human-approved community-extensions PR, verify upstream CI, and sync OKF knowledge

## Objective & Scope Boundary

Coordinate human sign-off to push `chore/oracle-0.3.4` and open the PR against `duckdb/community-extensions:main`. Confirm upstream CI passes across `v2.0.1`, `v1.5.6`, and doc generation, then update `.agents/bundles/knowledge/domains/community-extensions.md` with the verified versions and SHAs[^comm-knowledge][^desc-yml][^upstream-build-wf][^upstream-variegata].

Out of scope for this task:
- Never push to `origin` or open/merge the `duckdb/community-extensions` PR without explicit human instruction from `@cofin`.
- Never stamp `human:<id>` verification on open specs (`W127`); refresh `verified[]` on `.agents/bundles/knowledge/domains/community-extensions.md` using `agent:bb-learn` with UTC timestamp `>= generated.at` and current `main` commit SHA.

## Bounded Read Manifest

- `.agents/bundles/knowledge/domains/community-extensions.md:1-122`
- `description.yml:1-16`

## Symbol & Signature Contracts

1. **Human Sign-Off Stop (Push & PR Submission against `duckdb/community-extensions`)**:
   - Present the exact single-file `git diff upstream/main -- extensions/oracle/description.yml`, `V034_SHA`, `V025_SHA`, and `scripts/build.py` validation summary to `@cofin`.
   - Wait for `@cofin` to push `chore/oracle-0.3.4` and open the PR against `duckdb/community-extensions:main` (title: `chore(oracle): update to v0.3.4 (DuckDB v2.0.1) and v0.2.5 (DuckDB v1.5.6)`), referencing `cofin/duckdb-oracle` releases `v0.3.4` and `v0.2.5` and noting why disabled tracks `andium` and `ref_next` stay omitted.
2. **Upstream CI Verification Contract**:
   - Confirm `Community Extension Build` (`build.yml`, DuckDB `v2.0.1` using `repo.ref = V034_SHA`) passes on all non-excluded platforms.
   - Confirm `Community Extension with DuckDB on Variegata` (`build_variegata.yml`, DuckDB `v1.5.6` using `repo.variegata = V025_SHA`) passes on all non-excluded platforms.
   - Confirm `build_andium.yml` and `build_next.yml` remain skipped (`if: false`).
   - Confirm `generate_docs.yml` (`FORCE INSTALL oracle; LOAD oracle;` on a clean runner without Oracle libraries) passes.
3. **OKF Knowledge Sync (`.agents/bundles/knowledge/domains/community-extensions.md` in `duckdb-oracle`)**:
   - Ensure `duckdb-oracle` is back on `main` (and if any local builds run afterward, remember `git submodule update --init --recursive && make clean-all && rm -rf build/tidy`).
   - Update `.agents/bundles/knowledge/domains/community-extensions.md`:
     - Truth block and example YAML snippet: `version: 0.3.4` on `main`, `0.2.5` on `feat/duckdb-v1.5.6`, `repo.ref: <V034_SHA>`, `repo.variegata: <V025_SHA>`, noting disabled `andium`/`ref_next`.
     - Refresh `generated.at` / `verified[0].at` (UTC `Z`, `verified[0].at >= generated.at`) and `verified[0].commit` to the live `main` 7-char SHA.
   - Validate with `bb validate --okf --strict --workspace . --json` and `bb design check .agents/bundles/knowledge/domains/community-extensions.md --json`.

## Edge Cases & Error Semantics

- **Upstream CI runner failure on one platform**: Inspect logs for upstream toolchain vs `duckdb-oracle` issue; never modify `repo.ref` or `repo.variegata` to point to untagged commits without cutting a matching patch release first.
- **OKF trust currency (`§5.3`)**: Keep `verified[].at >= generated.at` with explicit UTC `Z` offset, keep `<scheme>:<id>` actor (`agent:bb-learn`), keep inline source citations resolving to `sources[].id` without trailing footnote definition lines, and never add a `content_hash:` frontmatter key.

## Public-Seam Test Blueprint

- Upstream community CI workflows (`build.yml`, `build_variegata.yml`, `generate_docs.yml`) prove end-to-end zero-SDK build and load across all non-excluded platforms for both DuckDB `v2.0.1` and `v1.5.6`.
- Local OKF bundle validation: `bb validate --okf --strict --workspace . --json` and `bb design check .agents/bundles/knowledge/domains/community-extensions.md --json`.

## Verification

```bash
bb validate --okf --strict --workspace . --json
bb design check .agents/bundles/knowledge/domains/community-extensions.md --json
```

## Acceptance Criteria

- [ ] `@cofin` explicitly approved, pushed `chore/oracle-0.3.4`, and opened the PR against `duckdb/community-extensions:main`.
- [ ] Upstream `build.yml` (`v2.0.1`), `build_variegata.yml` (`v1.5.6`), and `generate_docs.yml` pass while `build_andium.yml` and `build_next.yml` remain skipped.
- [ ] `.agents/bundles/knowledge/domains/community-extensions.md` reflects `0.3.4`, `0.2.5`, exact `V034_SHA`, and exact `V025_SHA` with valid `§5.3` `verified[]` metadata.
- [ ] `bb validate --okf --strict --workspace . --json` and `bb design check` exit `0`.

## Notes & Discoveries

- After the upstream `duckdb/community-extensions` PR merges and deploys, both DuckDB `v2.0.1` and `v1.5.6` users receive the Issue #50 encoding and binary integrity fixes via `FORCE INSTALL oracle FROM community; LOAD oracle;`.
