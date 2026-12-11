---
type: Spec
flow_id: release-and-community-extensions-submission
parent_flow: release-and-community-extensions-submission
chapter_id: release-approval-and-main-v034
title: "Release Approval Environment & Main v0.3.4 Release (DuckDB v2.0.1)"
description: "Coordinate Issue #51 release environment setup and PR #52 merge, bump main to 0.3.4 with updated CHANGELOG.md and docs/COMPATIBILITY.md, and verify the human-approved v0.3.4 GitHub Release and gh-pages distribution artifacts."
status: draft
state: planned
planning_status: complete
depends_on_chapters: []
replan_trigger: null
current_task: "release-approval-and-main-v034:t01"
planning_quality: standard
planning_degraded_reason: null
kind: Spec
parent_prd: null
plan_revision: 1
plan_commit: db141fb
state_revision: 1
last_reviewed_commit: null
created_at: 2026-12-11T02:40:00Z
tags: [release, ci, approval, duckdb, changelog, compatibility]
sources:
  - id: root-spec
    resource: "repo:.agents/bundles/specs/release-and-community-extensions-submission/spec.md"
    title: "Root multi-track release and community extensions specification"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Prerequisite encoding, reliability, performance, and cleanup specification"
  - id: release-wf
    resource: "repo:.github/workflows/release-unsigned.yml"
    title: "Cross-platform release build, GitHub Pages deploy, and GitHub Release workflow"
  - id: autotag-wf
    resource: "repo:.github/workflows/auto-tag.yml"
    title: "Automatic release tag workflow on push to main"
  - id: desc-yml
    resource: "repo:description.yml"
    title: "Canonical extension metadata and version file"
  - id: bump-toml
    resource: "repo:.bumpversion.toml"
    title: "bump-my-version lockstep configuration"
  - id: changelog
    resource: "repo:CHANGELOG.md"
    title: "Extension release changelog on main"
  - id: compat-doc
    resource: "repo:docs/COMPATIBILITY.md"
    title: "DuckDB version compatibility matrix"
  - id: ext-meta-test
    resource: "repo:test/unit_tests/test_extension_metadata.test"
    title: "Runtime extension_version metadata unit test"
  - id: makefile
    resource: "repo:Makefile"
    title: "Canonical build, lint, test-unit, and bump-version targets"
  - id: gh-51
    resource: "https://github.com/cofin/duckdb-oracle/issues/51"
    title: "GitHub Issue #51: require manual approval before publishing releases"
  - id: gh-52
    resource: "https://github.com/cofin/duckdb-oracle/pull/52"
    title: "GitHub PR #52: require approval before publishing Oracle extensions"
---

# Release Approval Environment & Main v0.3.4 Release (DuckDB v2.0.1)

<!-- truth: start -->
- Chapter 1 fulfills root requirements R1 through R3 on `main` (DuckDB `v2.0.1`, C++17) after `encoding-reliability-and-cleanup` merges into `main`[^root-spec][^encoding-spec].
- Step 1 (`t01`) verifies the protected `release` GitHub Environment (Issue #51) and coordinates human review and merge of PR #52 (`approve-release` in `.github/workflows/release-unsigned.yml`). Keeping `description.yml` at `0.3.3` prevents premature tagging by `.github/workflows/auto-tag.yml`[^release-wf][^autotag-wf][^gh-51][^gh-52].
- Step 2 runs `t02` (`make bump-version bump=patch` lockstep across `description.yml`, `.bumpversion.toml`, and `test/unit_tests/test_extension_metadata.test`) and `t03` (`CHANGELOG.md` backfill for `0.3.3` plus `0.3.4` notes, and `docs/COMPATIBILITY.md` `v2.0.1` / `v0.3.4` row) in parallel on separate files[^desc-yml][^bump-toml][^changelog][^compat-doc][^ext-meta-test].
- Step 3 (`t04`) pauses for human merge of the `v0.3.4` PR into `main` and verifies `release-unsigned.yml` pauses at `approve-release` until `@cofin` approves. It then checks all 9 GitHub Release assets (`latest: true`), all 4 `gh-pages/v2.0.1/` files, and records `V034_SHA` for Chapter 3[^release-wf][^autotag-wf].
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 Chapter Scope & Prerequisites

This chapter coordinates the `main` release line (DuckDB `v2.0.1`) from post-merge state through a verified, human-approved `v0.3.4` publication[^root-spec].

- **External prerequisite**: `encoding-reliability-and-cleanup` is merged into `main` with `description.yml` still at `0.3.3` (tag `v0.3.3` already exists on `origin` at `91fca40e3f86b78ce9a46c4932bad8a8a622e38c`)[^encoding-spec].
- **In scope**:
  - Issue #51 `release` GitHub Environment verification and PR #52 (`ci/release-approval` -> `main`) coordination[^gh-51][^gh-52].
  - `0.3.3` -> `0.3.4` version lockstep bump (`description.yml`, `.bumpversion.toml`, `test/unit_tests/test_extension_metadata.test`)[^makefile][^bump-toml][^ext-meta-test].
  - `CHANGELOG.md` (`[0.3.3]` backfill + `[0.3.4]` release notes) and `docs/COMPATIBILITY.md` (`v2.0.1` / `v0.3.4` row)[^changelog][^compat-doc].
  - Human-approved `v0.3.4` release cut, `release` environment approval verification, GitHub Release asset check, `gh-pages/v2.0.1/` check, clean-host load smoke test, and 40-char `V034_SHA` capture[^release-wf].
- **Out of scope**: Backporting to `feat/duckdb-v1.5.6` (Chapter 2) and submitting the PR to `duckdb/community-extensions` (Chapter 3).

### 1.2 Affected Seams & Task Ownership

| Task | Owned Files & Tests | Primary Seam |
| --- | --- | --- |
| `t01` | `.github/workflows/release-unsigned.yml` | PR #52 `approve-release` job, Issue #51 `release` GitHub Environment, `auto-tag.yml` ordering check[^release-wf][^autotag-wf] |
| `t02` | `description.yml`, `.bumpversion.toml`, `test/unit_tests/test_extension_metadata.test` | `make bump-version bump=patch` version lockstep and runtime `extension_version` assertion[^desc-yml][^bump-toml][^ext-meta-test] |
| `t03` | `CHANGELOG.md`, `docs/COMPATIBILITY.md` | Release changelog (`[0.3.3]` + `[0.3.4]`) and DuckDB `v2.0.1` compatibility row[^changelog][^compat-doc] |
| `t04` | `test/unit_tests/test_extension_metadata.test` (verification only) | Human-approved `v0.3.4` merge/tag, `release` environment pause check, GitHub Release (`latest: true`), `gh-pages/v2.0.1/`, `V034_SHA`[^release-wf] |

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Chapter Requirements (R1–R3)

- **R1 (PR #52 & `release` Environment)**:
  - Verify `release` GitHub Environment exists on `cofin/duckdb-oracle` with required reviewer `@cofin` and `prevent_self_review: false`[^gh-51].
  - Verify PR #52 adds the `approve-release` job (`needs: build-matrix`, `environment: release`, `permissions: {}`) and switches `deploy-gh-pages.needs` and `create-release.needs` to `[validate-version, approve-release]` without altering `build-matrix` or `validate-version`[^release-wf][^gh-52].
  - Confirm PR #52 has zero merge conflicts against updated `main` and green CI, then wait for explicit human merge.
- **R2 (`0.3.4` Version Bump, `CHANGELOG.md`, `docs/COMPATIBILITY.md`)**:
  - Run `make bump-version bump=patch` to move `description.yml`, `.bumpversion.toml`, and `test/unit_tests/test_extension_metadata.test` from `0.3.3` to `0.3.4` atomically[^makefile][^bump-toml].
  - Backfill `## [0.3.3] - 2026-11-26` and prepend `## [0.3.4] - <YYYY-MM-DD>` in `CHANGELOG.md`[^changelog].
  - Append `| v2.0.1 | v0.3.4 | ✅ Compatible | <YYYY-MM-DD> | UTF-8/NCHAR encoding (Issue #50), binary integrity, statement caching, pool and catalog reliability |` to `docs/COMPATIBILITY.md`[^compat-doc].
- **R3 (Human-Approved `v0.3.4` Cut & Verification)**:
  - Verify `make release && make lint && make test-unit` pass before opening the `v0.3.4` release PR.
  - Stop for explicit human merge to `main` (which triggers `.github/workflows/auto-tag.yml` to create and push `v0.3.4`, or explicit human tag creation as fallback)[^autotag-wf].
  - Confirm `release-unsigned.yml` builds all 4 platforms (`linux_amd64`, `linux_arm64`, `osx_arm64`, `windows_amd64`) and pauses at `approve-release` awaiting `@cofin` approval in GitHub Actions UI[^release-wf].
  - Verify GitHub Release `v0.3.4` (`draft: false`, `prerelease: false`, `latest: true`) has all 9 assets (4 binaries, 4 archives, `SHA256SUMS.txt` with 8 entries). Confirm HTTP `200` on all 4 `gh-pages/v2.0.1/` URLs, intact `gh-pages/v1.5.6/`, clean-host DuckDB `v2.0.1` `-unsigned` load reporting `0.3.4`, and peeled 40-char `V034_SHA`.

### 2.2 Concrete Contracts

- **Workflow Approval Seam (`.github/workflows/release-unsigned.yml:295-365`)**:
  - `approve-release` job has `needs: build-matrix`, `runs-on: ubuntu-latest`, `if: startsWith(github.ref, 'refs/tags/') || github.event_name == 'workflow_dispatch'`, `environment: release`, `permissions: {}`, and step `run: echo 'Release approved.'`.
  - `deploy-gh-pages` and `create-release` both declare `needs: [validate-version, approve-release]`.
- **Version Lockstep Seam**:
  - `description.yml:4` -> `  version: 0.3.4`
  - `.bumpversion.toml:15` -> `current_version = "0.3.4"`
  - `test/unit_tests/test_extension_metadata.test:12` -> `0.3.4`
- **Human Sign-Off Stops**:
  - Stop 1 (`t01`): `@cofin` configures/verifies the `release` environment and merges PR #52.
  - Stop 2 (`t04`): `@cofin` merges the `v0.3.4` release PR into `main` (or creates/pushes `v0.3.4` manually if `auto-tag.yml` fails).
  - Stop 3 (`t04`): `@cofin` approves the paused `approve-release` deployment job on the `release` environment.

### 2.3 Non-Goals

- Modifying C++ extension source files (`src/**`), CMake linkage, or `main-distribution-pipeline.yml`.
- Creating or pushing Git tags, merging PRs, or approving GitHub Environments autonomously.
- Updating `feat/duckdb-v1.5.6` or `duckdb/community-extensions` inside Chapter 1.

### 2.4 Failure Modes & Edge-Case Invariants

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| Unapproved `v0.3.4` release published immediately on merge | Merging `0.3.4` version bump before PR #52 lands on `main` or before `release` environment has required reviewers | Complete `t01` (PR #52 merged and `release` environment verified) before starting `t02`/`t03` |
| `validate-version` fails with version mismatch | Manually editing `description.yml` without updating `.bumpversion.toml` or `test_extension_metadata.test`, or tagging wrong version | Use `make bump-version bump=patch` and assert all 3 files read `0.3.4` before merge |
| `auto-tag.yml` fails due to expired `WORKFLOW_UPDATE_TOKEN` | Push to `main` completes without creating `v0.3.4` tag | Check `auto-tag.yml` run status after merge; if failed, ask `@cofin` to create and push annotated tag `v0.3.4` manually on the exact `main` release commit |
| `gh-pages` missing a platform or wiping older DuckDB directories | Incomplete `build-matrix` artifact upload or `keep_files` regression | Verify HTTP `200` on all 4 `v2.0.1/<platform>/oracle.duckdb_extension.gz` URLs and confirm `v1.5.6/` remains present on `gh-pages` |

### 2.5 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Dedicated `approve-release` job in `release-unsigned.yml` merged before `0.3.4` bump** | Merge PR #52 adding `approve-release` (`environment: release`) upstream of both `deploy-gh-pages` and `create-release` in `repo:.github/workflows/release-unsigned.yml`, then bump via `repo:.bumpversion.toml` and `repo:Makefile` | High — one human approval gates both GitHub Pages and GitHub Releases atomically | High — isolates workflow change from release bump so `repo:.github/workflows/auto-tag.yml` never fires early | `2` sequential PRs (PR #52, then `v0.3.4` release PR) | Chosen: matches existing open PR #52, requires a single reviewer click per release, and protects `v0.3.4` end to end |
| **Option 2: Put `environment: release` directly on both `deploy-gh-pages` and `create-release`** | Attach `environment: release` to both publish jobs in `repo:.github/workflows/release-unsigned.yml` without an intermediate `approve-release` job | Medium — avoids one lightweight runner job | Low — forces `@cofin` to approve two separate deployment requests per release and risks partial publish (`gh-pages` deployed while GitHub Release is still pending) | `2` independent approval prompts per release | Rejected: duplicates manual clicks and allows split-brain publishing between `gh-pages` and GitHub Releases |
| **Option 3: Bundle PR #52 and `0.3.4` bump into one combined PR** | Combine `repo:.github/workflows/release-unsigned.yml`, `repo:description.yml`, and `repo:CHANGELOG.md` in one PR | Low — conflates CI governance change with version bump | Low — complicates rollback if `release` environment misconfiguration blocks tagging, and discards existing PR #52 review history | `1` overloaded PR | Rejected: blurs audit trail for Issue #51 / PR #52 and risks `auto-tag.yml` firing before `release` environment verification completes |

## 3. Documentation & OKF Knowledge Plan

- `[0/2 files documented]` `CHANGELOG.md` — backfill `[0.3.3]` (`2026-11-26`) and document `[0.3.4]` in `t03`.
- `[0/2 files documented]` `docs/COMPATIBILITY.md` — append `v2.0.1` / `v0.3.4` row in `t03`.

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Task ID | Verification Strategy | Canonical Test / Check |
| --- | --- | --- | --- |
| R1 (Issue #51 `release` environment + PR #52 approval workflow merge) | `"release-approval-and-main-v034:t01"` | `static_validation` | Inspect PR #52 diff on `.github/workflows/release-unsigned.yml`, verify `release` environment protection, confirm green CI and human merge |
| R2 (`0.3.4` version bump lockstep) | `"release-approval-and-main-v034:t02"` | `static_validation` | `make bump-version bump=patch && make release && make lint && make test-unit` (`test_extension_metadata.test` == `0.3.4`) |
| R2 (`CHANGELOG.md` `[0.3.3]` + `[0.3.4]`, `docs/COMPATIBILITY.md` row) | `"release-approval-and-main-v034:t03"` | `documentation_validation` | `bb design check CHANGELOG.md docs/COMPATIBILITY.md --json` and markdown table parity check |
| R3 (Human-approved `v0.3.4` cut, `approve-release` pause, GitHub Release & `gh-pages` verification) | `"release-approval-and-main-v034:t04"` | `integration_acceptance` | Verify 9 release assets (`latest: true`), 4 `gh-pages/v2.0.1/` URLs, clean-host DuckDB `v2.0.1` `LOAD oracle`, and 40-char `V034_SHA` |

## 5. Implementation Plan

- [ ] t01 — Coordinate Issue #51 release environment and PR #52 manual approval merge (tasks/t01-pr52-release-approval-coordination.md)
- [ ] t02 — Bump main extension version lockstep to 0.3.4 (tasks/t02-bump-main-version-034.md)
- [ ] t03 — Update CHANGELOG.md and docs/COMPATIBILITY.md for v0.3.3 and v0.3.4 (tasks/t03-update-main-changelog-and-compat.md)
- [ ] t04 — Cut v0.3.4 release on main, approve release environment, and verify artifacts (tasks/t04-cut-and-verify-v034-release.md)

**Chapter Recovery Checkpoint**: `make release && make lint && make test-unit` plus verified GitHub Release `v0.3.4` (`latest: true`), `gh-pages/v2.0.1/` (4 platforms), and recorded 40-char `V034_SHA`.

## 6. Current State & Remaining Plan Snapshot

- Active state: `planned` (`status: draft`, `planning_status: complete`, `planning_quality: standard`)
- Current task: `"release-approval-and-main-v034:t01"`
- Execution order: Step 1 (`t01`) -> Step 2 (`t02`, `t03` in parallel on separate files) -> Step 3 (`t04`)
- Completed tasks: `0/4`
- Last reviewed commit: `null`
- Next step: Verify `encoding-reliability-and-cleanup` is merged to `main`, then begin `"release-approval-and-main-v034:t01"`.
