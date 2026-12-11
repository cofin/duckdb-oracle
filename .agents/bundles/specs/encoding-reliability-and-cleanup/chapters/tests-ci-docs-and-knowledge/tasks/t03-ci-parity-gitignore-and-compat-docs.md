---
type: Task
id: "tests-ci-docs-and-knowledge:t03"
chapter_id: tests-ci-docs-and-knowledge
title: "CI Platform Exclusions, .gitignore Hygiene & Compatibility Docs"
description: "Align main-distribution-pipeline.yml exclude_archs with description.yml, prune stale .gitignore entries, and match docs/COMPATIBILITY.md Instant Client search order to EnsureOCILoaded."
status: draft
worksheet_format: compact
state: completed
priority: P2
verification_strategy: static_validation
depends_on: []
read_set:
  - ".github/workflows/main-distribution-pipeline.yml:17-35"
  - "description.yml:1-16"
  - ".gitignore:1-39"
  - "docs/COMPATIBILITY.md:1-26"
  - "src/oracle_oci_api.cpp:116-166"
files:
  - .github/workflows/main-distribution-pipeline.yml
  - .gitignore
  - docs/COMPATIBILITY.md
tests: []
estimated_loc: 25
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
commit: 015fc9f
tags: [ci, docs, hygiene, compatibility]
sources:
  - id: dist-workflow
    resource: "repo:.github/workflows/main-distribution-pipeline.yml"
    title: "Main extension distribution workflow platform exclusions"
  - id: desc-yml
    resource: "repo:description.yml"
    title: "Canonical excluded_platforms list"
  - id: compat-doc
    resource: "repo:docs/COMPATIBILITY.md"
    title: "Instant Client library search order documentation"
  - id: oci-api-cpp
    resource: "repo:src/oracle_oci_api.cpp::EnsureOCILoaded"
    title: "Implemented 3-step OCI shared library search order"
completed_at: 2026-12-11T05:15:11Z
---

# CI Platform Exclusions, .gitignore Hygiene & Compatibility Docs

## Objective & Scope Boundary

Eliminate repository configuration and documentation drift across the distribution CI workflow, `.gitignore`, and `docs/COMPATIBILITY.md`[^dist-workflow][^desc-yml][^compat-doc]. Do not modify `description.yml`, C++ source files, or `.clang-format`/`.clang-tidy`/`.editorconfig` symlinks.

## Bounded Read Manifest

- `.github/workflows/main-distribution-pipeline.yml:17-35`
- `description.yml:1-16`
- `.gitignore:1-39`
- `docs/COMPATIBILITY.md:1-26`
- `src/oracle_oci_api.cpp:116-166`

## Contracts & Edge Cases

1. **`.github/workflows/main-distribution-pipeline.yml`**:
   - Update line 26 `exclude_archs` to match the exact 8 platforms in `description.yml:8`:
     `'wasm_mvp;wasm_eh;wasm_threads;windows_amd64_mingw;windows_arm64;linux_amd64_musl;linux_arm64_musl;osx_amd64'`.
   - Leave `duckdb_version`, `ci_tools_version`, `vcpkg_commit`, `extension_name`, and `code-quality-check` unchanged.
2. **`.gitignore`**:
   - Remove the four stale entries:
     - `test/python/__pycache__/` (line 7)
     - `test_connection.test` (line 15, along with the duplicate `# Gemini Agent System ` comment on line 14)
     - `test/unit_tests/test_integration_temp.test` (line 27)
     - `uv.toml` (line 38)
   - Keep `test/integration_temp.test`, `test/integration_tests/temp_running_test.test`, `oracle_sdk/`, `.agents/scratch/`, and all other active entries intact.
3. **`docs/COMPATIBILITY.md`**:
   - Under `### Library Search Order` (lines 11-17), remove step `4. Common installation directories (...)` so the documented list matches the exact 3 search locations implemented in `src/oracle_oci_api.cpp::EnsureOCILoaded`[^oci-api-cpp]:
     1. `OCI_LIB_DIR` (`$OCI_LIB_DIR/<library>`)
     2. `ORACLE_HOME` (`$ORACLE_HOME/lib/<library>` and `$ORACLE_HOME/<library>`)
     3. System library path (`LD_LIBRARY_PATH` or `ldconfig` on Linux, `DYLD_LIBRARY_PATH` on macOS, `PATH` on Windows)
   - Leave the `## DuckDB Version Compatibility` table untouched (version bumps belong to a separate release flow).
4. **Symlink preservation**:
   - Confirm `.clang-format -> duckdb/.clang-format`, `.clang-tidy -> duckdb/.clang-tidy`, and `.editorconfig -> duckdb/.editorconfig` remain intact symlinks.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| CI exclusion set parity | Compare `excluded_platforms` in `description.yml` with `exclude_archs` in `.github/workflows/main-distribution-pipeline.yml` | Identical 8-element set including `windows_amd64_mingw` and `windows_arm64` |
| Stale `.gitignore` entries pruned | Inspect `.gitignore` for `test/python/__pycache__/`, `test_connection.test`, `test/unit_tests/test_integration_temp.test`, `uv.toml` | Zero matches; `test/integration_temp.test` retained |
| Instant Client search order parity | Compare `docs/COMPATIBILITY.md` numbered steps with `src/oracle_oci_api.cpp::EnsureOCILoaded` | Exactly 3 steps (`OCI_LIB_DIR`, `ORACLE_HOME`, system library path) |
| Config symlinks intact | `test -L .clang-format && test -L .clang-tidy && test -L .editorconfig` | Exit code `0` |

## Verification

- Fast parity & symlink check: `python3 -c 'import re, pathlib; d = set(re.search(r"excluded_platforms:\s*\"([^\"]+)\"", pathlib.Path("description.yml").read_text()).group(1).split(";")); w = set(re.search(r"exclude_archs:\s*\x27([^\x27]+)\x27", pathlib.Path(".github/workflows/main-distribution-pipeline.yml").read_text()).group(1).split(";")); assert d == w, (d, w)' && test -L .clang-format && test -L .clang-tidy && test -L .editorconfig`
- Doc prose check: `bb design check docs/COMPATIBILITY.md --json`
- Offline unit baseline: `make test-unit`

## Acceptance Criteria

- [ ] `.github/workflows/main-distribution-pipeline.yml` `exclude_archs` matches `description.yml` `excluded_platforms` exactly (all 8 platforms).
- [ ] `.gitignore` omits `test/python/__pycache__/`, `test_connection.test`, `test/unit_tests/test_integration_temp.test`, and `uv.toml` without removing active ignore rules.
- [ ] `docs/COMPATIBILITY.md` lists only the 3 search steps implemented by `EnsureOCILoaded`.
- [ ] All verification commands exit `0` and `.clang-format`/`.clang-tidy`/`.editorconfig` remain symlinks.
