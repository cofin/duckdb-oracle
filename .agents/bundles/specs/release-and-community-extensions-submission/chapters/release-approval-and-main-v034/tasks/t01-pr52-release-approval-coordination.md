---
type: Task
id: "release-approval-and-main-v034:t01"
chapter_id: release-approval-and-main-v034
title: "Coordinate Issue #51 release environment and PR #52 manual approval merge"
description: "Verify encoding-reliability-and-cleanup is merged on main at 0.3.3, confirm the protected release GitHub Environment exists per Issue #51, verify PR #52 workflow diff and CI status, and stop for explicit human merge of PR #52."
worksheet_format: full
status: draft
state: pending
priority: P1
verification_strategy: static_validation
depends_on: []
read_set:
  - ".github/workflows/release-unsigned.yml:292-360"
  - ".github/workflows/auto-tag.yml:1-67"
  - "description.yml:1-16"
files:
  - .github/workflows/release-unsigned.yml
tests: []
estimated_loc: 15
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
tags: [release, ci, approval, github-actions]
sources:
  - id: release-wf
    resource: "repo:.github/workflows/release-unsigned.yml"
    title: "Release workflow missing approve-release job on main prior to PR #52"
  - id: autotag-wf
    resource: "repo:.github/workflows/auto-tag.yml"
    title: "Auto-tag workflow triggered on pushes to main"
  - id: desc-yml
    resource: "repo:description.yml"
    title: "Extension version source of truth read by auto-tag.yml"
  - id: gh-51
    resource: "https://github.com/cofin/duckdb-oracle/issues/51"
    title: "GitHub Issue #51: require manual approval before publishing releases"
  - id: gh-52
    resource: "https://github.com/cofin/duckdb-oracle/pull/52"
    title: "GitHub PR #52: require approval before publishing Oracle extensions"
---

# Coordinate Issue #51 release environment and PR #52 manual approval merge

## Objective & Scope Boundary

Ensure manual release approval is active on `main` before bumping `description.yml` to `0.3.4`[^release-wf][^autotag-wf][^gh-51][^gh-52]. Specifically:

1. Confirm `encoding-reliability-and-cleanup` is merged into `main` while `description.yml` remains at `0.3.3` (already tagged `v0.3.3` on `origin`).
2. Confirm the protected `release` GitHub Environment exists on `cofin/duckdb-oracle` with required reviewer `@cofin` and `prevent_self_review: false` per Issue #51[^gh-51].
3. Verify PR #52 (`ci/release-approval` -> `main`) diff, mergeability, and CI checks, then pause for explicit human merge of PR #52[^gh-52].

Out of scope for this task:
- Do not bump `description.yml`, `.bumpversion.toml`, `CHANGELOG.md`, or `docs/COMPATIBILITY.md` (`t02` and `t03`).
- Do not merge PR #52, push commits, or create/push Git tags automatically.
- Do not modify `feat/duckdb-v1.5.6` workflows (handled in Chapter 2 `t14`).

## Bounded Read Manifest

- `.github/workflows/release-unsigned.yml:292-360` — `Upload Artifact`, `deploy-gh-pages`, and `create-release` job dependency graph.
- `.github/workflows/auto-tag.yml:1-67` — auto-tag trigger and existing-tag guard on `main`.
- `description.yml:1-16` — `version: 0.3.3` baseline before release bump.

## Symbol & Signature Contracts

1. **GitHub Environment `release` (Issue #51 prerequisite)**:
   - Repository: `cofin/duckdb-oracle`
   - Environment name: `release`
   - Protection rules: required reviewers includes `@cofin`; `prevent_self_review: false` (so the sole maintainer can approve releases in GitHub Actions UI).
2. **PR #52 `.github/workflows/release-unsigned.yml` exact contract**:
   - Insert `approve-release` job after `build-matrix`:
     ```yaml
       approve-release:
         name: Approve Release
         needs: build-matrix
         runs-on: ubuntu-latest
         if: startsWith(github.ref, 'refs/tags/') || github.event_name == 'workflow_dispatch'
         environment: release
         permissions: {}
         steps:
           - run: echo 'Release approved.'
     ```
   - Update `deploy-gh-pages.needs` from `[validate-version, build-matrix]` to `[validate-version, approve-release]`.
   - Update `create-release.needs` from `[validate-version, build-matrix]` to `[validate-version, approve-release]`.
   - Keep `validate-version`, `build-matrix`, `vcpkgGitCommitId`, `make_latest`, and all artifact validation steps unchanged.
3. **Human Sign-Off Protocol**:
   - Report verified PR #52 diff, CI status, and `release` environment status to `@cofin`.
   - Wait for explicit human merge of PR #52 into `main`, then pull updated `origin/main` so local `main` contains `.github/workflows/release-unsigned.yml` with `approve-release`.

## Edge Cases & Error Semantics

- **Merge conflict on PR #52**: If intervening commits on `main` touched `.github/workflows/release-unsigned.yml`, rebase `ci/release-approval` onto `main` only after confirming with `@cofin`, preserving the exact `approve-release` contract above.
- **Missing `release` environment**: If GitHub Actions runs `environment: release` before required reviewers are configured, GitHub auto-creates an unprotected `release` environment and publishes without pausing. Confirm required reviewers are configured before merging `v0.3.4`.
- **Premature version bump hazard**: Confirm `description.yml` still reads `version: 0.3.3` on `main` before PR #52 merges, ensuring `auto-tag.yml` sees existing tag `v0.3.3` and exits cleanly without cutting a tag.

## Public-Seam Test Blueprint

- **GitHub API / CLI verification**:
  - Inspect PR #52 state, mergeability, checks, and patch via GitHub API or `gh pr view 52`.
  - Inspect `release` environment protection rules via GitHub repository settings or `gh api repos/cofin/duckdb-oracle/environments/release`.
- **Local workflow YAML validation after human merge**:
  - Parse `.github/workflows/release-unsigned.yml` with PyYAML and assert `approve-release` targets `environment: release` with `needs: build-matrix` and both publish jobs require `approve-release`.

## Verification

```bash
python3 -c '
import pathlib, yaml
wf = yaml.safe_load(pathlib.Path(".github/workflows/release-unsigned.yml").read_text())
jobs = wf["jobs"]
assert jobs["approve-release"]["environment"] == "release"
assert jobs["approve-release"]["needs"] == "build-matrix"
assert jobs["deploy-gh-pages"]["needs"] == ["validate-version", "approve-release"]
assert jobs["create-release"]["needs"] == ["validate-version", "approve-release"]
print("release-unsigned.yml approval wiring verified")
'
grep -E '^  version: 0\.3\.3$' description.yml
```

## Acceptance Criteria

- [ ] `encoding-reliability-and-cleanup` is merged into `main` while `description.yml` remains at `0.3.3`.
- [ ] The protected `release` GitHub Environment exists on `cofin/duckdb-oracle` with required reviewer `@cofin` and `prevent_self_review: false`.
- [ ] PR #52 has been explicitly merged into `main` by `@cofin`, and local `main` contains the verified `approve-release` job wiring in `.github/workflows/release-unsigned.yml`.
- [ ] Zero tags were created prematurely and the YAML verification script exits `0`.

## Notes & Discoveries

- GitHub Issue #51's third checkbox ("Verify that a release pauses for manual approval before publishing") is proven during `"release-approval-and-main-v034:t04"` when tag `v0.3.4` pauses at `approve-release`.
