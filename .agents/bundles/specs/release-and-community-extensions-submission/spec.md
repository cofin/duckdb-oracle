---
type: Spec
flow_id: release-and-community-extensions-submission
title: "Multi-Track Release Coordination & DuckDB Community Extensions Submission"
description: "Coordinate manual release approval (PR #52 / Issue #51), cut and verify v0.3.4 on main (DuckDB v2.0.1) and v0.2.5 on feat/duckdb-v1.5.6 (DuckDB v1.5.6) after encoding-reliability-and-cleanup merges, and submit the dual-track update to duckdb/community-extensions."
status: draft
state: planned
has_chapters: true
chapters:
  - release-approval-and-main-v034
  - backport-and-release-v156
  - community-extensions-submission
current_chapter: release-approval-and-main-v034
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
tags: [release, duckdb, community-extensions, backport, ci, packaging]
sources:
  - id: research-audit
    resource: "repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md"
    title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Prerequisite specification for encoding, reliability, performance, and cleanup on main"
  - id: comm-knowledge
    resource: "repo:.agents/bundles/knowledge/domains/community-extensions.md"
    title: "DuckDB Community Extensions registry and multi-track routing knowledge"
  - id: release-wf
    resource: "repo:.github/workflows/release-unsigned.yml"
    title: "Cross-platform release build, GitHub Pages deploy, and GitHub Release workflow"
  - id: autotag-wf
    resource: "repo:.github/workflows/auto-tag.yml"
    title: "Automatic version tagging workflow watching main and feat/duckdb-v1.5.6"
  - id: dist-wf
    resource: "repo:.github/workflows/main-distribution-pipeline.yml"
    title: "Main extension distribution and code quality workflow"
  - id: desc-yml
    resource: "repo:description.yml"
    title: "Canonical extension metadata, version, and excluded platforms"
  - id: bump-toml
    resource: "repo:.bumpversion.toml"
    title: "Extension version bump lockstep configuration"
  - id: changelog
    resource: "repo:CHANGELOG.md"
    title: "Release changelog on main"
  - id: compat-doc
    resource: "repo:docs/COMPATIBILITY.md"
    title: "DuckDB version compatibility matrix and OCI runtime search order"
  - id: makefile
    resource: "repo:Makefile"
    title: "Canonical build, lint, test, clean-all, and bump-version targets"
  - id: cmake-lists
    resource: "repo:CMakeLists.txt"
    title: "Zero-SDK CMake build linking only against CMAKE_DL_LIBS"
  - id: ext-meta-test
    resource: "repo:test/unit_tests/test_extension_metadata.test"
    title: "Runtime extension_version metadata unit test"
  - id: gh-51
    resource: "https://github.com/cofin/duckdb-oracle/issues/51"
    title: "GitHub Issue #51: require manual approval before publishing releases"
  - id: gh-52
    resource: "https://github.com/cofin/duckdb-oracle/pull/52"
    title: "GitHub PR #52: require approval before publishing Oracle extensions"
  - id: upstream-desc
    resource: "https://github.com/duckdb/community-extensions/blob/main/extensions/oracle/description.yml"
    title: "Upstream duckdb/community-extensions oracle descriptor"
  - id: upstream-build
    resource: "https://github.com/duckdb/community-extensions/blob/main/scripts/build.py"
    title: "Upstream multi-track ref/variegata build selection script"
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

# Multi-Track Release Coordination & DuckDB Community Extensions Submission

<!-- truth: start -->
- This flow runs after `encoding-reliability-and-cleanup` merges into `main` (`v2.0.1`) and coordinates four deliverables across three sequential checkpoints: `release-approval-and-main-v034` -> `backport-and-release-v156` -> `community-extensions-submission`[^research-audit][^encoding-spec].
- PR #52 (`approve-release` job targeting protected GitHub Environment `release` in `.github/workflows/release-unsigned.yml`) and the `release` environment configuration (Issue #51) must land on `main` before bumping `description.yml` from `0.3.3` to `0.3.4`, because `.github/workflows/auto-tag.yml` automatically tags any new `description.yml` version pushed to `main`[^release-wf][^autotag-wf][^gh-51][^gh-52].
- Both `v0.3.4` (`main`, DuckDB `v2.0.1`, C++17) and `v0.2.5` (`feat/duckdb-v1.5.6` off `30e2c0e`, DuckDB `v1.5.6`, C++11 after `make clean-all && rm -rf build/tidy`) ship the core Issue #50 encoding, binary integrity, catalog/pool reliability, statement caching, and performance fixes. Both preserve zero compile-time or load-time OCI SDK linkage[^comm-knowledge][^cmake-lists][^makefile].
- Upstream `duckdb/community-extensions` actively builds and deploys `ref` (`v2.0.1`) and `variegata` (`v1.5.6`), while `andium` (`v1.4.5`, `build_andium.yml`) and `ref_next` (`build_next.yml`) are disabled (`if: false`)[^upstream-variegata][^upstream-andium][^upstream-next]. The registry update sets `version: 0.3.4`, exact 40-char `repo.ref` (`v0.3.4`), and exact 40-char `repo.variegata` (`v0.2.5`) while keeping `andium` and `ref_next` omitted[^upstream-desc][^upstream-build].
- Safety invariant: automated workers never merge PRs, push branches, create or push Git tags, or approve deployment environments. Every merge, tag, approval, and upstream PR submission stops for explicit human sign-off.
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 Problem Statement & Release Context

Once `encoding-reliability-and-cleanup` merges into `main`, both supported DuckDB release lines need verified binaries and an updated `duckdb/community-extensions` descriptor. Only then will `INSTALL oracle FROM community;` deliver the Issue #50 UTF-8/NCHAR, `BLOB`/`RAW`, catalog/pool, and performance fixes[^research-audit][^encoding-spec].

Live repository and upstream audit established the exact starting baseline:

- **`main` (DuckDB `v2.0.1`, C++17)**: Commit `91fca40` bumped `description.yml`, `.bumpversion.toml`, `test/unit_tests/test_extension_metadata.test`, and `docs/COMPATIBILITY.md` to `0.3.3`, and GitHub tag/release `v0.3.3` was published on `2026-11-26` without a `[0.3.3]` entry in `CHANGELOG.md`[^desc-yml][^bump-toml][^changelog][^compat-doc][^ext-meta-test].
- **Issue #51 & PR #52**: Open PR #52 (`ci/release-approval` -> `main`) inserts an `approve-release` job (`environment: release`) between `build-matrix` and both `deploy-gh-pages` and `create-release` in `.github/workflows/release-unsigned.yml`[^release-wf][^gh-51][^gh-52]. Because `.github/workflows/auto-tag.yml` creates and pushes `v{version}` whenever `description.yml` changes to an untagged version on `main` (or `feat/duckdb-v1.5.6`), PR #52 and the `release` environment must be active before merging `0.3.4`[^autotag-wf].
- **`feat/duckdb-v1.5.6` (DuckDB `v1.5.6`, C++11)**: Remote `origin/feat/duckdb-v1.5.6` sits at `30e2c0e4588f7dbff54804666d773e2012ee2c90` (`tag: v0.2.4`, carrying PRs `#42`, `#46`, `#48`, `auto-tag.yml` for `feat/duckdb-v1.5.6`, `make_latest: false`, `vcpkgGitCommitId: 84bab45d415d22042bd0b9081aea57f362da3f35`, and no `-light-mode` CLI flag). Local branch `feat/duckdb-v1.5.6` lags at `51b09bd` and must be synchronized to `origin/feat/duckdb-v1.5.6` before backporting.
- **Upstream `duckdb/community-extensions`**: Upstream `main` targets `DUCKDB_LATEST_STABLE = 'v2.0.1'` (`build.yml`) and active `v1.5.6` (`build_variegata.yml`), while `build_andium.yml` (`v1.4.5`) and `build_next.yml` (`ref_next`) have `if: false`[^upstream-variegata][^upstream-andium][^upstream-next]. Current `extensions/oracle/description.yml` is pinned at `version: 0.3.2`, `repo.ref: d872f52f0a46c38c5f17b29b6e06f4a01eef0426`, and `repo.variegata: 30e2c0e4588f7dbff54804666d773e2012ee2c90`[^upstream-desc]. Upstream `scripts/build.py` skips any track whose SHA does not change relative to `upstream/main` and rejects PRs modifying more than one descriptor file[^upstream-build].

### 1.2 Upstream Execution Baseline

- Prerequisite flow: `encoding-reliability-and-cleanup` merged into `main` while `description.yml` remains at `0.3.3`.
- Fast offline verification (both branches, zero OCI SDK required): `make release && make lint && make test-unit`[^makefile].
- Cross-branch build cache reset (required whenever switching between C++17 `main` and C++11 `feat/duckdb-v1.5.6`): `git submodule update --init --recursive && make clean-all && rm -rf build/tidy`[^makefile].
- Live Oracle 23ai verification: `make integration` under both `env -u NLS_LANG` and `NLS_LANG=POLISH_POLAND.EE8MSWIN1250`.
- Bundle verification: `bb validate --okf --strict --workspace . --json` and `bb design check`.

### 1.3 Code Analysis & Seam Summary

| Chapter | Target Branch / Repo & Files | Primary Seam & Checkpoint Artifact |
| --- | --- | --- |
| `release-approval-and-main-v034` | `duckdb-oracle` `main`: `.github/workflows/release-unsigned.yml`, `description.yml`, `.bumpversion.toml`, `test/unit_tests/test_extension_metadata.test`, `CHANGELOG.md`, `docs/COMPATIBILITY.md` | PR #52 `approve-release` job, `make bump-version bump=patch`, `auto-tag.yml`, GitHub Release `v0.3.4` (`latest: true`), `gh-pages/v2.0.1/`, immutable 40-char `V034_SHA`[^release-wf][^autotag-wf][^desc-yml][^changelog][^compat-doc] |
| `backport-and-release-v156` | `duckdb-oracle` `feat/duckdb-v1.5.6`: `src/**`, `test/integration_tests/**`, `description.yml`, `.bumpversion.toml`, `test/unit_tests/test_extension_metadata.test`, `.github/workflows/release-unsigned.yml`, `CHANGELOG.md`, `docs/COMPATIBILITY.md` | C++11 + DuckDB `v1.5.6` backport (`FlatVector::GetData`, `output.SetCardinality`, `KeywordHelper::WriteQuoted`, `Date::IsFinite`/`Timestamp::IsFinite`), `make integration` dual-`NLS_LANG` pass, GitHub Release `v0.2.5` (`latest: false`), `gh-pages/v1.5.6/`, immutable 40-char `V025_SHA`[^encoding-spec][^makefile][^cmake-lists] |
| `community-extensions-submission` | Sibling `duckdb-community-extensions` (`chore/oracle-0.3.4` off `upstream/main`): `extensions/oracle/description.yml`; `duckdb-oracle` `main`: `.agents/bundles/knowledge/domains/community-extensions.md` | Single-file descriptor diff validated by `scripts/build.py` for `v2.0.1` (`ref`) and `v1.5.6` (`variegata`), upstream PR against `duckdb/community-extensions`, synced OKF knowledge[^upstream-desc][^upstream-build][^comm-knowledge] |

### 1.4 Relevant OKF Knowledge Chapters & Skills

- `.agents/bundles/knowledge/domains/community-extensions.md`
- `.agents/bundles/knowledge/workflow.md`
- `.agents/bundles/knowledge/standards/development-discipline.md`
- `.agents/bundles/knowledge/standards/project-management.md`
- `.agents/skills/oracle-oci/SKILL.md` and `.agents/skills/duckdb-extension/SKILL.md`
- `.agents/skills/cpp-code/SKILL.md`

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Functional & Operational Requirements

#### Chapter 1: `release-approval-and-main-v034`

- **R1 (Manual Release Approval — Issue #51 & PR #52)**: Confirm `encoding-reliability-and-cleanup` is merged into `main` while `description.yml` stays at `0.3.3` (already tagged `v0.3.3`, preventing premature auto-tagging)[^autotag-wf][^desc-yml]. Confirm the protected `release` GitHub Environment exists on `cofin/duckdb-oracle` with required reviewer `@cofin` and `prevent_self_review: false`[^gh-51]. Verify PR #52 (`ci/release-approval` -> `main`) adds the `approve-release` job (`environment: release`, `permissions: {}`) and rewires `deploy-gh-pages` and `create-release` to depend on `[validate-version, approve-release]` with clean CI[^release-wf][^gh-52]. Pause for explicit human merge of PR #52 before preparing `v0.3.4`.
- **R2 (Main `v0.3.4` Version Lockstep, Changelog & Compatibility Matrix)**: Bump `main` from `0.3.3` to `0.3.4` via `make bump-version bump=patch` so `description.yml`, `.bumpversion.toml`, and `test/unit_tests/test_extension_metadata.test` move in lockstep[^makefile][^bump-toml][^ext-meta-test]. Update `CHANGELOG.md` by backfilling `## [0.3.3] - 2026-11-26` (commit `91fca40` DuckDB `v2.0.1` upgrade) and prepending `## [0.3.4]` covering all merged encoding, reliability, performance, and release-approval changes[^changelog]. Append the `v2.0.1` / `v0.3.4` row to `docs/COMPATIBILITY.md` while keeping existing rows and the 3-step `EnsureOCILoaded` search order intact[^compat-doc].
- **R3 (Human-Approved `v0.3.4` Release Cut & Distribution Verification)**: After `make release && make lint && make test-unit` pass, pause for explicit human merge to `main` (triggering `auto-tag.yml` for `v0.3.4`). Then pause for explicit human approval on the `release` GitHub Environment at `approve-release`[^autotag-wf][^release-wf]. Verify the 40-char peeled commit SHA `V034_SHA`, all 9 GitHub Release assets (`latest: true`), and all 4 `gh-pages/v2.0.1/<platform>/oracle.duckdb_extension.gz` files. Confirm `gh-pages/v1.5.6/` stays intact and clean-host DuckDB `v2.0.1` (`-unsigned`) loads `0.3.4`.

#### Chapter 2: `backport-and-release-v156`

- **R4 (Clean C++11 / DuckDB `v1.5.6` Branch Reset & Core Encoding/Reliability Backport)**: Branch from `origin/feat/duckdb-v1.5.6` (`30e2c0e4588f7dbff54804666d773e2012ee2c90`, never stale local `51b09bd`), align submodules (`duckdb` at `069cc9f`, `extension-ci-tools` at `3fd6109`), and run `make clean-all && rm -rf build/tidy` before building[^makefile]. Backport core `encoding-reliability-and-cleanup` fixes: `OCIEnvNlsCreate(873, 873, OCI_NCHAR_LITERAL_REPLACE_ON)`, `OCI_STMT_CACHE` + `OCIStmtPrepare2`/`OCIStmtRelease`, `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'`, atomic `pool->stale`, `OracleDebugEnabled()`, 30s idle `OCIPing`, and checkout attr sync. Also backport `SQLT_CHR` + `SQLCS_NCHAR`, `ComputeOracleFetchBufferSize`, trailing-`0x00` `BLOB`/`RAW` preservation, hoisted `PopulateOracleOutputColumn`, direct `TryDecimalStringCast`, zero-RTT attached bind, 64-row metadata fetch, `NVARCHAR2` `N'...'` pushdown, `SQLT_ODT` `Timestamp::IsFinite`, `duckdb_fmt` vector formatting, `V$INSTANCE` fallback, and `configured_current_schema` persistence[^encoding-spec]. Adapt all code strictly to C++11 and DuckDB `v1.5.6` APIs (`FlatVector::GetData`, `FlatVector::Validity`, `output.SetCardinality`, `KeywordHelper::WriteQuoted`, `Date::IsFinite`, `Timestamp::IsFinite`, `expr.type`, `c.value`, `BoundComparisonExpression`, `time_part.micros`, `col.Name()`, no v2.0 `get_bind_info`/`get_table_entry`).
- **R5 (`v1.5.6` Regression Tests, Release Approval Parity, `v0.2.5` Bump & Docs)**: Backport the UTF-8 Polish diacritics, 4-byte emoji, `NCHAR`/`NVARCHAR2`/`NCLOB`, trailing-`0x00` `BLOB`/`RAW`/`LONG RAW`, `NLS_SORT = 'BINARY'` pushdown, 64KB JSON streaming, and `current_schema` cache-clear integration tests onto `feat/duckdb-v1.5.6`. Bump `feat/duckdb-v1.5.6` from `0.2.4` to `0.2.5` via `make bump-version bump=patch` (`description.yml`, `.bumpversion.toml`, `test/unit_tests/test_extension_metadata.test`). Port the PR #52 `approve-release` job to `feat/duckdb-v1.5.6`'s `.github/workflows/release-unsigned.yml` while preserving v1.5.6 invariants (`vcpkgGitCommitId: 84bab45d415d22042bd0b9081aea57f362da3f35`, no `-light-mode` flag, `make_latest: false`). Update `CHANGELOG.md` and `docs/COMPATIBILITY.md` on `feat/duckdb-v1.5.6` for `v0.2.5`.
- **R6 (Dual-`NLS_LANG` Integration Pass & Human-Approved `v0.2.5` Release Cut)**: Run `make clean-all && rm -rf build/tidy && make release && make lint && make test-unit` and full Oracle 23ai `make integration` under both `env -u NLS_LANG` and `NLS_LANG=POLISH_POLAND.EE8MSWIN1250` on `feat/duckdb-v1.5.6`. Pause for explicit human PR merge into `feat/duckdb-v1.5.6` (triggering `auto-tag.yml` for `v0.2.5`) and explicit human approval on the `release` environment. Verify immutable 40-char `V025_SHA`, all 9 GitHub Release assets with `latest: false` (preserving `v0.3.4` as GitHub Latest), all 4 `gh-pages/v1.5.6/<platform>/oracle.duckdb_extension.gz` files, preserved `gh-pages/v2.0.1/` artifacts, and clean-host DuckDB `v1.5.6` `LOAD oracle` reporting `0.2.5`.

#### Chapter 3: `community-extensions-submission`

- **R7 (Dual-Track `duckdb/community-extensions` Descriptor Preparation & Dry Validation)**: In the sibling `duckdb-community-extensions` clone, fetch fresh `upstream/main` (do not reuse stale `chore/oracle-0.3.2` and remove untracked `env.sh`), create branch `chore/oracle-0.3.4`, and modify only `extensions/oracle/description.yml` with the following fields[^upstream-desc][^upstream-build].
  - `extension.version: 0.3.4`
  - `extension.excluded_platforms: "wasm_mvp;wasm_eh;wasm_threads;windows_amd64_mingw;windows_arm64;linux_amd64_musl;linux_arm64_musl;osx_amd64"`
  - `repo.github: cofin/duckdb-oracle`
  - `repo.ref: <40-char V034_SHA>`
  - `repo.variegata: <40-char V025_SHA>`
  - Explicitly omit `repo.andium` (`v1.4.5`, `build_andium.yml` `if: false`) and `repo.ref_next` (`build_next.yml` `if: false`)[^upstream-andium][^upstream-next].
  - Validate locally against `scripts/build.py` for both `DUCKDB_VERSION=v2.0.1` (`ref`) and `DUCKDB_VERSION=v1.5.6` (`variegata`), verifying both SHAs are real `cofin/duckdb-oracle` commits (never `vcpkg_commit` hashes) and both differ from previous upstream pins[^comm-knowledge][^upstream-build].
- **R8 (Human-Approved Upstream PR Submission, CI Monitoring & OKF Sync)**: Pause for explicit human sign-off before pushing `chore/oracle-0.3.4` and opening the PR against `duckdb/community-extensions:main`. Monitor `build.yml` (`v2.0.1`), `build_variegata.yml` (`v1.5.6`), and `generate_docs.yml` (clean runner `FORCE INSTALL oracle; LOAD oracle;` with zero OCI SDK) while verifying `build_andium.yml` and `build_next.yml` remain skipped. Synchronize `.agents/bundles/knowledge/domains/community-extensions.md` in `duckdb-oracle` with `0.3.4`, `0.2.5`, and the verified published SHAs[^comm-knowledge].

### 2.2 Public Release, Workflow & Descriptor Contracts

- **Approval Job Contract (`.github/workflows/release-unsigned.yml`, both `main` and `feat/duckdb-v1.5.6`)**:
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
  Both `deploy-gh-pages` and `create-release` set `needs: [validate-version, approve-release]`.
- **Branch-Specific `release-unsigned.yml` Preservations on `feat/duckdb-v1.5.6`**:
  - `vcpkgGitCommitId: 84bab45d415d22042bd0b9081aea57f362da3f35` (never overwritten with `main`'s `cd61e1e...`)
  - Smoke test command uses `./build/release/duckdb -unsigned -csv -noheader` (no `-light-mode` flag)
  - `create-release` sets `make_latest: false` (so `v0.2.5` never displaces `v0.3.4` as GitHub Latest)
- **Version Lockstep Contract (`.bumpversion.toml`)**:
  - `description.yml` `version: <X.Y.Z>`, `.bumpversion.toml` `current_version = "<X.Y.Z>"`, and `test/unit_tests/test_extension_metadata.test` expected output `<X.Y.Z>` must always agree (`0.3.4` on `main`, `0.2.5` on `feat/duckdb-v1.5.6`).
- **Community Extensions Descriptor Contract (`extensions/oracle/description.yml`)**:
  - Single modified file in PR; exact 40-char lowercase hex commit SHAs for `repo.ref` and `repo.variegata`; `repo.andium` and `repo.ref_next` absent; zero `vcpkg_commit` values written to `repo.*`; `CMakeLists.txt` links only `${CMAKE_DL_LIBS}` at both pinned SHAs.

### 2.3 Non-Goals

- Implementing new C++ features on `main` (covered by `encoding-reliability-and-cleanup`) or bundling `max-performance-tuning` into `v0.3.4` / `v0.2.5`.
- Adding DuckDB `v1.4.5` (`andium`) or `ref_next` support (both disabled upstream in `duckdb/community-extensions` with `if: false`)[^upstream-andium][^upstream-next].
- Automatically merging PRs, pushing branches, creating or pushing Git tags, or approving GitHub Environments without explicit human sign-off.
- Rewriting `.clang-format`, `.clang-tidy`, or `.editorconfig` symlinks or adding Python test tooling.

### 2.4 Failure Modes & Edge-Case Invariants

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| Premature unapproved `v0.3.4` publish | Bumping `description.yml` to `0.3.4` on `main` before PR #52 merges and `release` environment exists | Merge PR #52 and verify `release` environment in `release-approval-and-main-v034:t01` before starting `t02`/`t03`; keep `main` at `0.3.3` until release PR merges |
| Backport missing PRs `#42`, `#46`, `#48` | Branching from stale local `feat/duckdb-v1.5.6` (`51b09bd`) instead of `origin/feat/duckdb-v1.5.6` (`30e2c0e`) | Hard check in `backport-and-release-v156:t01` verifying base commit is `30e2c0e4588f7dbff54804666d773e2012ee2c90` (`tag: v0.2.4`) |
| Stale C++17 / DuckDB `v2.0.1` CMake or clang-tidy cache breaking `v1.5.6` build | Switching branches without purging build artifacts or syncing submodules | Run `git submodule update --init --recursive && make clean-all && rm -rf build/tidy` before compiling on `feat/duckdb-v1.5.6` |
| `v0.2.5` stealing GitHub Latest release or failing Windows/smoke CI | Copying `main`'s `release-unsigned.yml` wholesale onto `feat/duckdb-v1.5.6` | Edit only the `approve-release` block on `feat/duckdb-v1.5.6`, preserving `vcpkgGitCommitId: 84bab45...`, no `-light-mode`, and `make_latest: false` |
| `duckdb/community-extensions` skipping a track or failing `git checkout` | Leaving `repo.variegata` unchanged, writing a `vcpkg_commit` hash into `repo.variegata`, or editing >1 descriptor file / committing untracked `env.sh` | Verify both `repo.ref` and `repo.variegata` against `cofin/duckdb-oracle` peeled tag SHAs, dry-run `scripts/build.py` for both `v2.0.1` and `v1.5.6`, delete `env.sh`, and assert `git diff --name-only upstream/main` equals `extensions/oracle/description.yml` |
| Upstream `generate_docs.yml` failing on clean runner | Any accidental compile-time or load-time linkage to `libclntsh` on either `v0.3.4` or `v0.2.5` | Verify `CMakeLists.txt` links only `${CMAKE_DL_LIBS}` and `make test-unit` plus `LOAD oracle` succeed with zero Oracle libraries on host |

### 2.5 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Staged dual-track release + single atomic `community-extensions` PR** | Land PR #52 (`repo:.github/workflows/release-unsigned.yml`) first, cut `v0.3.4` on `main` (`repo:description.yml` + `repo:.github/workflows/auto-tag.yml`), surgically backport C++11 fixes + `approve-release` to `feat/duckdb-v1.5.6` for `v0.2.5`, then submit one dual-SHA PR (`repo.ref` + `repo.variegata`) to `duckdb/community-extensions` | High — separates release-line risks while keeping registry submission atomic | High — each release line keeps its own DuckDB/C++ toolchain contract and CI triggers; one upstream PR triggers both `build.yml` and `build_variegata.yml` together | `3` checkpoints (`main` release, `v1.5.6` backport/release, single upstream descriptor PR) | Chosen: guarantees PR #52 protects both `v0.3.4` and `v0.2.5`, avoids double upstream review rounds, and delivers Issue #50 fixes to both active DuckDB tracks |
| **Option 2: Release `v0.3.4` (`main`) only and leave `variegata` at `v0.2.4`** | Cut `v0.3.4` (`repo:description.yml`) and submit `repo.ref` only without updating `feat/duckdb-v1.5.6` or `repo.variegata` | Medium — avoids C++11 backport work | Medium — touches only `main` and one descriptor field | `2` checkpoints (`main` release + upstream `ref`-only PR) | Rejected: leaves active DuckDB `v1.5.6` users exposed to Issue #50 Polish diacritic corruption and silent `BLOB`/`RAW` trailing-`0x00` truncation even though `build_variegata.yml` is actively deployed upstream |
| **Option 3: Cherry-pick `main` onto `feat/duckdb-v1.5.6` via merge/rebase and open two separate upstream PRs** | Attempt automated git merge/cherry-pick across DuckDB `v2.0.1` (C++17) and `v1.5.6` (C++11) seams (`repo:src/oracle_scan.cpp::OracleInitGlobal`, `repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter`) and open separate `community-extensions` PRs for `ref` and `variegata` | Low — conflates C++17/v2.0.1 API deltas with core fixes and duplicates upstream PR churn | Low — high conflict rate across 14+ C++ files and risks clobbering `vcpkgGitCommitId`, `make_latest: false`, and `WriteQuoted` APIs | `4+` manual conflict resolutions + `2` upstream PR cycles | Rejected: creates avoidable API regressions on `v1.5.6` and doubles maintainer review latency in `duckdb/community-extensions` |

## 3. Documentation & OKF Knowledge Plan

- `[0/5 files documented]` `CHANGELOG.md` (`main`) — backfill `## [0.3.3] - 2026-11-26` (DuckDB `v2.0.1` upgrade) and add `## [0.3.4]` release notes.
- `[0/5 files documented]` `docs/COMPATIBILITY.md` (`main`) — append the `v2.0.1` / `v0.3.4` compatibility row.
- `[0/5 files documented]` `CHANGELOG.md` (`feat/duckdb-v1.5.6`) — add `## [0.2.5]` release notes documenting the backported encoding, binary integrity, pool/catalog, and performance fixes.
- `[0/5 files documented]` `docs/COMPATIBILITY.md` (`feat/duckdb-v1.5.6`) — append the `v1.5.6` / `v0.2.5` compatibility row.
- `[0/5 files documented]` `.agents/bundles/knowledge/domains/community-extensions.md` (`main`) — update published extension versions (`0.3.4` / `0.2.5`), exact 40-char `repo.ref` and `repo.variegata` SHAs, and refreshed `verified[]` metadata once the community-extensions PR lands.

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Owning Chapter | Verification Strategy | Canonical Test / Check |
| --- | --- | --- | --- |
| R1, R2, R3 | `release-approval-and-main-v034` | `static_validation` + `documentation_validation` + `integration_acceptance` | `make release && make lint && make test-unit`; GitHub Release `v0.3.4` + `gh-pages/v2.0.1/` + `release` environment approval check |
| R4, R5, R6 | `backport-and-release-v156` | `regression_tdd` + `static_validation` + `integration_acceptance` | `make clean-all && rm -rf build/tidy && make release && make lint && make test-unit`; dual-`NLS_LANG` `make integration`; GitHub Release `v0.2.5` (`latest: false`) + `gh-pages/v1.5.6/` check |
| R7, R8 | `community-extensions-submission` | `static_validation` + `documentation_validation` | `scripts/build.py` dry check for `v2.0.1` + `v1.5.6`; upstream `build.yml` + `build_variegata.yml` + `generate_docs.yml` CI; `bb validate --okf --strict --workspace . --json` |

## 5. Implementation Plan

- [ ] release-approval-and-main-v034 — Release Approval Environment & Main v0.3.4 Release (DuckDB v2.0.1) (chapters/release-approval-and-main-v034/spec.md)
  - **Chapter Recovery Checkpoint**: `make release && make lint && make test-unit` + verified `v0.3.4` GitHub Release (`latest: true`), `gh-pages/v2.0.1/`, and immutable 40-char `V034_SHA`
- [ ] backport-and-release-v156 — DuckDB v1.5.6 Backport (C++11), Verification & v0.2.5 Release (chapters/backport-and-release-v156/spec.md)
  - **Chapter Recovery Checkpoint**: `make clean-all && rm -rf build/tidy && make release && make lint && make test-unit` + dual-`NLS_LANG` `make integration` + verified `v0.2.5` GitHub Release (`latest: false`), `gh-pages/v1.5.6/`, and immutable 40-char `V025_SHA`
- [ ] community-extensions-submission — DuckDB Community Extensions Registry Submission & Knowledge Sync (chapters/community-extensions-submission/spec.md)
  - **Chapter Recovery Checkpoint**: `scripts/build.py` dual-track check + human-approved PR against `duckdb/community-extensions` + `bb validate --okf --strict --workspace . --json`

## 6. Current State & Remaining Plan Snapshot

- Active state: `planned` (`status: draft`, `planning_quality: standard`)
- Current chapter / task: `release-approval-and-main-v034` / `"release-approval-and-main-v034:t01"`
- Completed chapters: `0/3`
- Last reviewed commit: `null`
- Next step: Wait for `encoding-reliability-and-cleanup` to merge into `main`, approve this spec, and begin execution at `"release-approval-and-main-v034:t01"`.
