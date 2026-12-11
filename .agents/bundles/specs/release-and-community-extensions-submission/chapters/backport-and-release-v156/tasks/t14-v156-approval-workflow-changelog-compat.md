---
type: Task
id: "backport-and-release-v156:t14"
chapter_id: backport-and-release-v156
title: "Port approve-release workflow job and update CHANGELOG.md and docs/COMPATIBILITY.md for v0.2.5"
description: "Add the PR #52 approve-release job to feat/duckdb-v1.5.6/.github/workflows/release-unsigned.yml while preserving v1.5.6 vcpkgGitCommitId, smoke CLI flags, and make_latest: false, and document v0.2.5 in CHANGELOG.md and docs/COMPATIBILITY.md."
worksheet_format: compact
status: draft
state: pending
priority: P1
verification_strategy: documentation_validation
depends_on:
  - "backport-and-release-v156:t06"
  - "backport-and-release-v156:t07"
  - "backport-and-release-v156:t08"
read_set:
  - ".github/workflows/release-unsigned.yml:164-230"
  - ".github/workflows/release-unsigned.yml:292-360"
  - ".github/workflows/release-unsigned.yml:465-479"
  - "CHANGELOG.md:1-40"
  - "docs/COMPATIBILITY.md:1-39"
files:
  - .github/workflows/release-unsigned.yml
  - CHANGELOG.md
  - docs/COMPATIBILITY.md
tests: []
estimated_loc: 55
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
tags: [backport, release, approval, changelog, compatibility]
sources:
  - id: release-wf
    resource: "repo:.github/workflows/release-unsigned.yml"
    title: "Release workflow requiring v1.5.6-safe approve-release wiring"
  - id: changelog
    resource: "repo:CHANGELOG.md"
    title: "Extension changelog"
  - id: compat-doc
    resource: "repo:docs/COMPATIBILITY.md"
    title: "DuckDB version compatibility matrix"
  - id: gh-52
    resource: "https://github.com/cofin/duckdb-oracle/pull/52"
    title: "GitHub PR #52: approve-release workflow patch"
---

# Port approve-release workflow job and update CHANGELOG.md and docs/COMPATIBILITY.md for v0.2.5

## Objective & Scope Boundary

Port the manual `approve-release` job from PR #52 onto `feat/duckdb-v1.5.6`'s `.github/workflows/release-unsigned.yml` without disturbing DuckDB `v1.5.6`-specific settings, and update `CHANGELOG.md` and `docs/COMPATIBILITY.md` for `v0.2.5`[^release-wf][^changelog][^compat-doc][^gh-52]. Do not edit `description.yml`, `.bumpversion.toml`, or `test_extension_metadata.test` (`t13`).

## Bounded Read Manifest

- `.github/workflows/release-unsigned.yml:164-230`
- `.github/workflows/release-unsigned.yml:292-360`
- `.github/workflows/release-unsigned.yml:465-479`
- `CHANGELOG.md:1-40`
- `docs/COMPATIBILITY.md:1-39`

## Contracts & Edge Cases

1. **`.github/workflows/release-unsigned.yml` (`feat/duckdb-v1.5.6` surgical edit)**:
   - Insert `approve-release` (`needs: build-matrix`, `runs-on: ubuntu-latest`, `if: startsWith(github.ref, 'refs/tags/') || github.event_name == 'workflow_dispatch'`, `environment: release`, `permissions: {}`, `run: echo 'Release approved.'`) and update both `deploy-gh-pages.needs` and `create-release.needs` to `[validate-version, approve-release]`.
   - **Mandatory `v1.5.6` preservations** (never overwrite from `main`):
     - `vcpkgGitCommitId: 84bab45d415d22042bd0b9081aea57f362da3f35`
     - Smoke test invokes `./build/release/duckdb -unsigned -csv -noheader` (no `-light-mode` flag)
     - `create-release` keeps `make_latest: false`
2. **`CHANGELOG.md` (`feat/duckdb-v1.5.6`)**:
   - Prepend `## [0.2.5] - <YYYY-MM-DD>` above `## [0.2.4] - 2026-11-15` documenting the backported Issue #50 UTF-8/NCHAR encoding, binary `BLOB`/`RAW`/`LONG RAW` trailing-`0x00` preservation, catalog `V$INSTANCE` fallback and `current_schema` cache-clear fix, atomic pool state and checkout sync, `OCI_STMT_CACHE` + `OCIStmtPrepare2`/`OCIStmtRelease`, scan/write performance improvements, and `release` environment approval.
3. **`docs/COMPATIBILITY.md` (`feat/duckdb-v1.5.6`)**:
   - Append `| v1.5.6 | v0.2.5 | ✅ Compatible | <YYYY-MM-DD> | Backport UTF-8/NCHAR encoding (Issue #50), binary integrity, statement caching, pool and catalog fixes |` below the `v0.2.4` row.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| `release-unsigned.yml` v1.5.6 invariants | Parse YAML + inspect text | `approve-release` targets `release`; `vcpkgGitCommitId == 84bab45d...`; `-light-mode` absent; `make_latest is False` |
| `CHANGELOG.md` + `docs/COMPATIBILITY.md` | Parse headings and table tail | `## [0.2.5]` precedes `## [0.2.4]`; `| v1.5.6 | v0.2.5 |` present; `bb design check` exits `0` |

## Verification

```bash
python3 -c '
import pathlib, yaml
txt = pathlib.Path(".github/workflows/release-unsigned.yml").read_text()
wf = yaml.safe_load(txt)
jobs = wf["jobs"]
assert jobs["approve-release"]["environment"] == "release"
assert jobs["deploy-gh-pages"]["needs"] == ["validate-version", "approve-release"]
assert jobs["create-release"]["needs"] == ["validate-version", "approve-release"]
assert "84bab45d415d22042bd0b9081aea57f362da3f35" in txt
assert "-light-mode" not in txt
assert jobs["create-release"]["steps"][-1]["with"]["make_latest"] is False
cl = pathlib.Path("CHANGELOG.md").read_text()
assert "## [0.2.5]" in cl and cl.index("## [0.2.5]") < cl.index("## [0.2.4]")
assert "| v1.5.6 | v0.2.5 |" in pathlib.Path("docs/COMPATIBILITY.md").read_text()
print("v1.5.6 workflow, CHANGELOG, and COMPATIBILITY verified")
'
bb design check CHANGELOG.md docs/COMPATIBILITY.md --json
```

## Acceptance Criteria

- [ ] `feat/duckdb-v1.5.6` `.github/workflows/release-unsigned.yml` adds `approve-release` (`environment: release`) while preserving `vcpkgGitCommitId: 84bab45d...`, no `-light-mode`, and `make_latest: false`.
- [ ] `CHANGELOG.md` and `docs/COMPATIBILITY.md` document `v0.2.5` for DuckDB `v1.5.6`.
- [ ] Verification script and `bb design check` exit `0`.
