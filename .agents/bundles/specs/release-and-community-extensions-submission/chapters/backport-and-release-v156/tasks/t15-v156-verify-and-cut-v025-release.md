---
type: Task
id: "backport-and-release-v156:t15"
chapter_id: backport-and-release-v156
title: "Run clean C++11 rebuild, dual-NLS_LANG integration suite, human-approved v0.2.5 release cut, and artifact check"
description: "Verify the complete feat/duckdb-v1.5.6 backport with clean C++11 build, lint, unit tests, and dual-NLS_LANG Oracle 23ai integration tests, pause for explicit human merge and release-environment approval, verify GitHub Release v0.2.5 (latest: false) and gh-pages/v1.5.6 artifacts, and capture V025_SHA."
worksheet_format: full
status: draft
state: pending
priority: P1
verification_strategy: integration_acceptance
depends_on:
  - "backport-and-release-v156:t09"
  - "backport-and-release-v156:t10"
  - "backport-and-release-v156:t11"
  - "backport-and-release-v156:t12"
  - "backport-and-release-v156:t13"
  - "backport-and-release-v156:t14"
read_set:
  - "Makefile:64-118"
  - "scripts/test_integration.sh:1-120"
  - ".github/workflows/auto-tag.yml:1-67"
  - ".github/workflows/release-unsigned.yml:292-479"
  - "test/unit_tests/test_extension_metadata.test:1-12"
files: []
tests:
  - test/unit_tests/test_extension_metadata.test
estimated_loc: 10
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
tags: [backport, release, integration, duckdb-v1-5-6, verification]
sources:
  - id: makefile
    resource: "repo:Makefile"
    title: "Canonical clean-all, release, lint, test-unit, and integration targets"
  - id: test-harness
    resource: "repo:scripts/test_integration.sh"
    title: "Containerized Oracle 23ai SQLLogicTest runner"
  - id: autotag-wf
    resource: "repo:.github/workflows/auto-tag.yml"
    title: "Auto-tag workflow watching main and feat/duckdb-v1.5.6"
  - id: release-wf
    resource: "repo:.github/workflows/release-unsigned.yml"
    title: "Release workflow with make_latest: false on feat/duckdb-v1.5.6"
  - id: ext-meta-test
    resource: "repo:test/unit_tests/test_extension_metadata.test"
    title: "Runtime 0.2.5 extension_version assertion"
---

# Run clean C++11 rebuild, dual-NLS_LANG integration suite, human-approved v0.2.5 release cut, and artifact check

## Objective & Scope Boundary

Run clean C++11 build, lint, unit tests, and dual-`NLS_LANG` Oracle 23ai integration verification on `feat/duckdb-v1.5.6`. Coordinate human sign-off for PR merge and `release` environment approval, verify `v0.2.5` (`latest: false`) and `gh-pages/v1.5.6/`, and record `V025_SHA`[^makefile][^test-harness][^autotag-wf][^release-wf].

Out of scope for this task:
- Never push branches, merge PRs, create or push Git tags, or approve GitHub Environments automatically.
- Never edit source files after `v0.2.5` is tagged.

## Bounded Read Manifest

- `Makefile:64-118`
- `scripts/test_integration.sh:1-120`
- `.github/workflows/auto-tag.yml:1-67`
- `.github/workflows/release-unsigned.yml:292-479`
- `test/unit_tests/test_extension_metadata.test:1-12`

## Symbol & Signature Contracts

1. **Clean C++11 Build, Lint & Unit Verification**:
   - Run `git submodule update --init --recursive && make clean-all && rm -rf build/tidy`.
   - Run `make release && make lint && make test-unit` (zero OCI SDK required; `test_extension_metadata.test` must pass at `0.2.5`).
2. **Dual-`NLS_LANG` Live Oracle 23ai Integration Verification**:
   - Run full containerized integration suite with `NLS_LANG` unset: `env -u NLS_LANG ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart SKIP_BUILD=1 ./scripts/test_integration.sh` (after `make configure_oci`).
   - Re-run encoding, pushdown, write, and LOB suites with Polish single-byte locale: `env NLS_LANG=POLISH_POLAND.EE8MSWIN1250 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart SKIP_BUILD=1 ./scripts/test_integration.sh`.
3. **Human Sign-Off Stop 1 (PR Push, Merge to `feat/duckdb-v1.5.6` & Tag `v0.2.5`)**:
   - Present the complete `feat/duckdb-v1.5.6` backport diff and unit + integration verification logs to `@cofin`.
   - Wait for `@cofin` to push and merge the PR into `feat/duckdb-v1.5.6`.
   - Confirm `.github/workflows/auto-tag.yml` creates and pushes annotated tag `v0.2.5` (fallback: explicit human tag creation + push).
4. **Human Sign-Off Stop 2 (`release` Environment Approval)**:
   - Confirm `release-unsigned.yml` `validate-version` outputs `version=v0.2.5`, `duckdb_version=v1.5.6`, `is_prerelease=false` and all 4 `build-matrix` jobs pass.
   - Confirm workflow pauses at `approve-release` (`environment: release`), then wait for `@cofin` to approve deployment.
5. **Published Artifact & `V025_SHA` Verification**:
   - Peel tag `v0.2.5` to its exact 40-char commit SHA `V025_SHA` (must match `origin/feat/duckdb-v1.5.6`, match `^[0-9a-f]{40}$`, differ from `V034_SHA` and prior `30e2c0e4588f7dbff54804666d773e2012ee2c90`, and never equal a `vcpkg_commit` hash).
   - Verify GitHub Release `v0.2.5` (`draft: false`, `prerelease: false`) has all 9 expected assets AND `/releases/latest` still returns `v0.3.4` (`make_latest: false` preserved).
   - Verify HTTP `200` on all 4 `gh-pages/v1.5.6/<platform>/oracle.duckdb_extension.gz` URLs and confirm `gh-pages/v2.0.1/` remains intact.
   - Verify clean-host DuckDB `v1.5.6` (`duckdb -unsigned`) loads `oracle` (`extension_version == 0.2.5`) without OCI SDK installed.

## Edge Cases & Error Semantics

- **Switching back to `main` afterward**: When returning to `main` for Chapter 3 knowledge sync, run `git submodule update --init --recursive && make clean-all && rm -rf build/tidy` before any `main` build.
- **Annotated tag peeling**: Always peel `v0.2.5` to the commit SHA (`v0.2.5^{commit}`), never an annotated tag object SHA, before handing `V025_SHA` to Chapter 3.
- **Latest release protection**: If `/releases/latest` accidentally flips to `v0.2.5`, verify `make_latest: false` in `release-unsigned.yml` and ask `@cofin` to restore `v0.3.4` as Latest in GitHub Releases UI.

## Public-Seam Test Blueprint

- Local offline C++11 seam: `make clean-all && rm -rf build/tidy && make release && make lint && make test-unit`[^ext-meta-test].
- Live Oracle 23ai seam: dual-`NLS_LANG` `scripts/test_integration.sh` run across all 22 integration `.test` files[^test-harness].
- Post-publish remote seam: GitHub REST API check on `releases/tags/v0.2.5` + `releases/latest` + HTTP `HEAD` on all 4 `gh-pages/v1.5.6/` URLs.

## Verification

```bash
make clean-all && rm -rf build/tidy
make configure_oci
make release
make lint
make test-unit
env -u NLS_LANG SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh
env NLS_LANG=POLISH_POLAND.EE8MSWIN1250 SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh
python3 -c '
import json, urllib.request
rel = json.loads(urllib.request.urlopen("https://api.github.com/repos/cofin/duckdb-oracle/releases/tags/v0.2.5").read())
latest = json.loads(urllib.request.urlopen("https://api.github.com/repos/cofin/duckdb-oracle/releases/latest").read())
assert rel["draft"] is False and rel["prerelease"] is False
assert latest["tag_name"] == "v0.3.4", latest["tag_name"]
names = {a["name"] for a in rel["assets"]}
expected = {
    "oracle-linux_amd64.duckdb_extension", "oracle-linux_arm64.duckdb_extension",
    "oracle-osx_arm64.duckdb_extension", "oracle-windows_amd64.duckdb_extension",
    "oracle-linux_amd64.tar.gz", "oracle-linux_arm64.tar.gz",
    "oracle-osx_arm64.tar.gz", "oracle-windows_amd64.zip", "SHA256SUMS.txt",
}
assert names == expected, names
for plat in ("linux_amd64", "linux_arm64", "osx_arm64", "windows_amd64"):
    req = urllib.request.Request(f"https://cofin.github.io/duckdb-oracle/v1.5.6/{plat}/oracle.duckdb_extension.gz", method="HEAD")
    with urllib.request.urlopen(req) as resp:
        assert resp.status == 200, (plat, resp.status)
print("v0.2.5 release and gh-pages verified with v0.3.4 preserved as latest")
'
```

## Acceptance Criteria

- [ ] Clean C++11 `make release`, `make lint`, `make test-unit`, and both unset and Polish `NLS_LANG` `scripts/test_integration.sh` runs exit `0`.
- [ ] `v0.2.5` PR merged into `feat/duckdb-v1.5.6` with explicit human sign-off, `release-unsigned.yml` paused at `approve-release` and published only after `@cofin` approval.
- [ ] GitHub Release `v0.2.5` hosts all 9 assets while `/releases/latest` remains `v0.3.4`, all 4 `gh-pages/v1.5.6/` URLs return HTTP `200`, `gh-pages/v2.0.1/` stays intact, clean-host DuckDB `v1.5.6` loads `0.2.5`, and peeled 40-char `V025_SHA` is recorded for Chapter 3.

## Notes & Discoveries

- Record the exact peeled 40-char `V025_SHA` alongside `V034_SHA` so Chapter 3 `t01` can cross-check both SHAs against `cofin/duckdb-oracle` commit history before editing `extensions/oracle/description.yml`.
