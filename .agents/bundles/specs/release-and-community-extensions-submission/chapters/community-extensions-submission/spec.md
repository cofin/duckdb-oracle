---
type: Spec
flow_id: release-and-community-extensions-submission
parent_flow: release-and-community-extensions-submission
chapter_id: community-extensions-submission
title: "DuckDB Community Extensions Registry Submission & Knowledge Sync"
description: "Prepare a clean duckdb-community-extensions contribution branch updating extensions/oracle/description.yml to version 0.3.4 with exact 40-char repo.ref (v0.3.4) and repo.variegata (v0.2.5) SHAs while omitting disabled andium and ref_next tracks, open the human-approved PR against duckdb/community-extensions, and sync OKF community-extensions knowledge."
status: draft
state: planned
planning_status: complete
depends_on_chapters:
  - release-approval-and-main-v034
  - backport-and-release-v156
replan_trigger: null
current_task: "community-extensions-submission:t01"
planning_quality: standard
planning_degraded_reason: null
kind: Spec
parent_prd: null
plan_revision: 1
plan_commit: db141fb
state_revision: 1
last_reviewed_commit: null
created_at: 2026-12-11T02:40:00Z
tags: [community-extensions, duckdb, release, packaging, okf]
sources:
  - id: root-spec
    resource: "repo:.agents/bundles/specs/release-and-community-extensions-submission/spec.md"
    title: "Root multi-track release and community extensions specification"
  - id: desc-yml
    resource: "repo:description.yml"
    title: "Canonical duckdb-oracle metadata, excluded_platforms, and docs text"
  - id: comm-knowledge
    resource: "repo:.agents/bundles/knowledge/domains/community-extensions.md"
    title: "DuckDB Community Extensions registry knowledge chapter"
  - id: upstream-desc
    resource: "https://github.com/duckdb/community-extensions/blob/main/extensions/oracle/description.yml"
    title: "Upstream duckdb/community-extensions oracle descriptor"
  - id: upstream-build
    resource: "https://github.com/duckdb/community-extensions/blob/main/scripts/build.py"
    title: "Upstream multi-track build selector requiring changed SHAs and single-file PRs"
  - id: upstream-build-wf
    resource: "https://github.com/duckdb/community-extensions/blob/main/.github/workflows/build.yml"
    title: "Upstream active DuckDB v2.0.1 (ref) workflow"
  - id: upstream-variegata
    resource: "https://github.com/duckdb/community-extensions/blob/main/.github/workflows/build_variegata.yml"
    title: "Upstream active DuckDB v1.5.6 (variegata) workflow"
  - id: upstream-andium
    resource: "https://github.com/duckdb/community-extensions/blob/main/.github/workflows/build_andium.yml"
    title: "Upstream disabled DuckDB v1.4.5 (andium) workflow (if: false)"
  - id: upstream-next
    resource: "https://github.com/duckdb/community-extensions/blob/main/.github/workflows/build_next.yml"
    title: "Upstream disabled ref_next workflow (if: false)"
---

# DuckDB Community Extensions Registry Submission & Knowledge Sync

<!-- truth: start -->
- Chapter 3 fulfills root requirements R7 and R8 once Chapters 1 and 2 have published immutable 40-char commit SHAs `V034_SHA` (`v0.3.4` on `main`) and `V025_SHA` (`v0.2.5` on `feat/duckdb-v1.5.6`)[^root-spec].
- Step 1 (`t01`) branches `chore/oracle-0.3.4` cleanly off fresh `upstream/main` in the sibling `duckdb-community-extensions` checkout (removing untracked `env.sh` and never reusing stale `chore/oracle-0.3.2`), edits only `extensions/oracle/description.yml` with `version: 0.3.4`, `repo.ref: <V034_SHA>`, and `repo.variegata: <V025_SHA>`, explicitly keeps `andium` and `ref_next` omitted, and dry-validates `scripts/build.py` for both `v2.0.1` and `v1.5.6`[^upstream-desc][^upstream-build][^upstream-andium][^upstream-next].
- Step 2 (`t02`) pauses for explicit human sign-off to push `chore/oracle-0.3.4` and open the PR against `duckdb/community-extensions:main`, verifies upstream CI (`build.yml`, `build_variegata.yml`, `generate_docs.yml` with zero OCI SDK, and `build_andium.yml`/`build_next.yml` skipped), and updates `.agents/bundles/knowledge/domains/community-extensions.md` in `duckdb-oracle`[^upstream-build-wf][^upstream-variegata][^comm-knowledge].
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 Chapter Scope & Upstream Contract

Upstream `duckdb/community-extensions` builds and signs `oracle` binaries from source on clean CI runners with zero Oracle libraries installed and publishes them to `https://community-extensions.duckdb.org`[^comm-knowledge].

Live verification against `duckdb/community-extensions/main` confirmed four build rules:

1. **Active tracks**: `build.yml` (`DUCKDB_LATEST_STABLE = 'v2.0.1'`, reading `repo.ref`) and `build_variegata.yml` (`duckdb_version: 'v1.5.6'`, reading `repo.variegata`) are both active with `deploy: 'true'`[^upstream-build-wf][^upstream-variegata].
2. **Disabled tracks**: `build_andium.yml` (`v1.4.5`, reading `repo.andium`) and `build_next.yml` (reading `repo.ref_next`) both declare `if: false` and must stay omitted from `extensions/oracle/description.yml`[^upstream-andium][^upstream-next].
3. **Single-descriptor rule & change detection**: `scripts/build.py` raises `ValueError` if more than one descriptor changes in a PR, and `select_ref()` skips any track whose `repo.<field>` value did not change compared to `upstream/main`[^upstream-build].
4. **Clean-runner `LOAD oracle` invariant**: Upstream `generate_docs.yml` runs `FORCE INSTALL oracle; LOAD oracle;` on a clean runner with zero Oracle Instant Client installed, so both `V034_SHA` and `V025_SHA` must preserve zero compile-time/load-time OCI linkage (`${CMAKE_DL_LIBS}` only)[^comm-knowledge].

### 1.2 Affected Seams & Task Ownership

| Task | Owned Files & Target Repo | Primary Seam |
| --- | --- | --- |
| `t01` | `extensions/oracle/description.yml` (in sibling `duckdb-community-extensions` checkout) | Fresh `chore/oracle-0.3.4` branch off `upstream/main`, dual-SHA update, `scripts/build.py` dry verification[^upstream-desc][^upstream-build][^desc-yml] |
| `t02` | `.agents/bundles/knowledge/domains/community-extensions.md` (in `duckdb-oracle` `main`) | Human-approved PR submission to `duckdb/community-extensions:main`, CI monitoring, OKF knowledge sync[^comm-knowledge] |

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Chapter Requirements (R7–R8)

- **R7 (Clean Contribution Branch, Dual-Track Descriptor & `scripts/build.py` Dry Check — `t01`)**:
  - Verify `V034_SHA` (peeled commit SHA of `v0.3.4` on `main`) and `V025_SHA` (peeled commit SHA of `v0.2.5` on `feat/duckdb-v1.5.6`) are valid 40-char `cofin/duckdb-oracle` commits, distinct from each other, distinct from previous upstream pins (`d872f52f0a46c38c5f17b29b6e06f4a01eef0426` and `30e2c0e4588f7dbff54804666d773e2012ee2c90`), and never `vcpkg_commit` hashes.
  - In sibling `duckdb-community-extensions`: fetch `upstream/main`, create clean branch `chore/oracle-0.3.4` from `upstream/main`, remove untracked `env.sh`, and edit ONLY `extensions/oracle/description.yml`:
    - `extension.version: 0.3.4`
    - `extension.excluded_platforms: "wasm_mvp;wasm_eh;wasm_threads;windows_amd64_mingw;windows_arm64;linux_amd64_musl;linux_arm64_musl;osx_amd64"`
    - `repo.github: cofin/duckdb-oracle`
    - `repo.ref: <V034_SHA>`
    - `repo.variegata: <V025_SHA>`
    - Omit `repo.andium` and `repo.ref_next` explicitly.
    - Keep `docs.hello_world` and `docs.extended_description` matching `duckdb-oracle/description.yml`[^desc-yml].
  - Dry-run `scripts/build.py` locally for both `DUCKDB_VERSION=v2.0.1` and `DUCKDB_VERSION=v1.5.6`, confirming `COMMUNITY_EXTENSION_REF` outputs `<V034_SHA>` and `<V025_SHA>` respectively, then remove generated `env.sh` so working tree stays clean.
- **R8 (Human-Approved PR Submission, CI Monitoring & OKF Sync — `t02`)**:
  - Stop for explicit human sign-off before pushing `chore/oracle-0.3.4` to `origin` and opening the PR against `duckdb/community-extensions:main`.
  - Confirm upstream PR checks pass on `build.yml` (`v2.0.1`), `build_variegata.yml` (`v1.5.6`), and `generate_docs.yml`, and confirm `build_andium.yml` and `build_next.yml` remain disabled/skipped.
  - Update `.agents/bundles/knowledge/domains/community-extensions.md` in `duckdb-oracle` with `version: 0.3.4`, `0.2.5`, exact `V034_SHA` and `V025_SHA`, and refreshed `verified[]` commit/UTC timestamp, then run `bb validate --okf --strict --workspace . --json` and `bb design check`.

### 2.2 Concrete Descriptor Contract (`extensions/oracle/description.yml`)

```yaml
extension:
  name: oracle
  description: Connect DuckDB directly to Oracle databases for reading and writing tables, with catalog integration, pushdown, spatial geometry, and vector support
  version: 0.3.4
  language: C++
  build: cmake
  license: MIT
  excluded_platforms: "wasm_mvp;wasm_eh;wasm_threads;windows_amd64_mingw;windows_arm64;linux_amd64_musl;linux_arm64_musl;osx_amd64"
  maintainers:
    - cofin

repo:
  github: cofin/duckdb-oracle
  ref: <40-char V034_SHA>
  variegata: <40-char V025_SHA>
```

### 2.3 Non-Goals

- Adding `repo.andium` (`v1.4.5`) or `repo.ref_next` entries to `extensions/oracle/description.yml`.
- Modifying any other extension descriptor, workflow, or script inside `duckdb-community-extensions`.
- Pushing branches or opening upstream PRs without explicit human sign-off.

### 2.4 Failure Modes & Edge-Case Invariants

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| `scripts/build.py` fails with `cannot have multiple descriptors changed` or commits scratch file | Committing untracked `env.sh` or editing another file on a stale branch (`chore/oracle-0.3.2`) | Branch cleanly from fresh `upstream/main`, delete `env.sh` after dry validation, and assert `git diff --name-only upstream/main` equals `extensions/oracle/description.yml` |
| `build_variegata.yml` skips rebuilding `v1.5.6` | Leaving `repo.variegata` equal to `30e2c0e4588f7dbff54804666d773e2012ee2c90` | Assert `V025_SHA != "30e2c0e4588f7dbff54804666d773e2012ee2c90"` and verify `scripts/build.py` emits `COMMUNITY_EXTENSION_REF=<V025_SHA>` |
| Community CI `git checkout` fails | Writing an annotated tag object SHA or a `vcpkg_commit` hash into `repo.ref` or `repo.variegata` | Verify both SHAs via `git cat-file -t <sha> == commit` in `cofin/duckdb-oracle` and verify neither equals `cd61e1e2...` or `84bab45d...` |
| Upstream `generate_docs.yml` crashes on `LOAD oracle` | Accidental load-time `libclntsh` dependency | Confirmed absent in Chapters 1 and 2 (`make test-unit` + clean-host `LOAD oracle` without OCI SDK) |

### 2.5 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Fresh branch off `upstream/main` updating both `repo.ref` and `repo.variegata` atomically** | Branch `chore/oracle-0.3.4` from `upstream/main` updating `extensions/oracle/description.yml` in parity with `repo:description.yml` and syncing `repo:.agents/bundles/knowledge/domains/community-extensions.md` | High — delivers both `v2.0.1` and `v1.5.6` builds in one clean reviewable PR | High — exact 1-file upstream diff matching `scripts/build.py` invariants | `1` upstream PR + `1` local OKF sync | Chosen: minimal upstream review overhead, triggers both active community CI tracks (`build.yml` + `build_variegata.yml`), and keeps disabled `andium`/`ref_next` omitted |
| **Option 2: Reuse existing `chore/oracle-0.3.2` branch in sibling checkout** | Append commits onto stale `chore/oracle-0.3.2` (branched before upstream `v2.0.1` updates) | Low — carries unrelated history and stale branch naming | Low — risks merge conflicts against `upstream/main` and accidental inclusion of untracked `env.sh` | `1` rebase + cleanup | Rejected: branching fresh from `upstream/main` guarantees a clean 1-commit, 1-file diff |
| **Option 3: Add `repo.andium` and `repo.ref_next` proactively in `extensions/oracle/description.yml`** | Populate `andium` (`v1.4.5`) and `ref_next` alongside `ref` and `variegata` | Low — adds unmaintained/untested commit pins | Low — both upstream workflows (`build_andium.yml`, `build_next.yml`) are disabled (`if: false`) | `2` dead track pins | Rejected: violates upstream workflow reality and creates unverified stale SHA maintenance burden |

## 3. Documentation & OKF Knowledge Plan

- `[0/1 files documented]` `.agents/bundles/knowledge/domains/community-extensions.md` — update published `version` (`0.3.4` / `0.2.5`), exact 40-char `repo.ref` (`V034_SHA`) and `repo.variegata` (`V025_SHA`), and refreshed `verified[]` record in `t02`.

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Task ID | Verification Strategy | Canonical Test / Check |
| --- | --- | --- | --- |
| R7 (fresh branch, dual-SHA `extensions/oracle/description.yml`, `scripts/build.py` dry check) | `"community-extensions-submission:t01"` | `static_validation` | `scripts/build.py` dry check for `v2.0.1` + `v1.5.6`, YAML schema/SHA/single-file diff assertions |
| R8 (human-approved PR submission, CI check monitoring, OKF `community-extensions.md` sync) | `"community-extensions-submission:t02"` | `documentation_validation` | Upstream `build.yml` + `build_variegata.yml` + `generate_docs.yml` green; `bb validate --okf --strict --workspace . --json` |

## 5. Implementation Plan

- [ ] t01 — Prepare duckdb-community-extensions branch and validate dual-track oracle description.yml (tasks/t01-prepare-and-validate-community-descriptor.md)
- [ ] t02 — Submit human-approved community-extensions PR, verify upstream CI, and sync OKF knowledge (tasks/t02-submit-community-pr-and-sync-knowledge.md)

**Chapter Recovery Checkpoint**: `scripts/build.py` dual-track check + human-approved upstream PR passing `build.yml`, `build_variegata.yml`, and `generate_docs.yml` + `bb validate --okf --strict --workspace . --json`.

## 6. Current State & Remaining Plan Snapshot

- Active state: `planned` (`status: draft`, `planning_status: complete`, `planning_quality: standard`)
- Current task: `"community-extensions-submission:t01"`
- Execution order: Step 1 (`t01`) -> Step 2 (`t02`)
- Completed tasks: `0/2`
- Last reviewed commit: `null`
- Next step: Begin `"community-extensions-submission:t01"` once both Chapter 1 (`V034_SHA`) and Chapter 2 (`V025_SHA`) complete.
