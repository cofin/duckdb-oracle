---
type: Task
id: "release-approval-and-main-v034:t04"
chapter_id: release-approval-and-main-v034
title: "Cut v0.3.4 release on main, approve release environment, and verify artifacts"
description: "Validate the combined v0.3.4 release branch, pause for explicit human merge and release-environment approval, verify all GitHub Release and gh-pages/v2.0.1 artifacts, and record the immutable 40-char V034_SHA."
worksheet_format: full
status: draft
state: pending
priority: P1
verification_strategy: integration_acceptance
depends_on:
  - "release-approval-and-main-v034:t02"
  - "release-approval-and-main-v034:t03"
read_set:
  - ".github/workflows/release-unsigned.yml:228-479"
  - ".github/workflows/auto-tag.yml:22-67"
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
tags: [release, verification, github-releases, gh-pages]
sources:
  - id: release-wf
    resource: "repo:.github/workflows/release-unsigned.yml"
    title: "Release build matrix, approve-release pause, gh-pages deploy, and GitHub Release upload"
  - id: autotag-wf
    resource: "repo:.github/workflows/auto-tag.yml"
    title: "Auto-tag workflow creating v0.3.4 on push to main"
  - id: ext-meta-test
    resource: "repo:test/unit_tests/test_extension_metadata.test"
    title: "Canonical 0.3.4 extension_version metadata test"
  - id: gh-51
    resource: "https://github.com/cofin/duckdb-oracle/issues/51"
    title: "GitHub Issue #51: verify release pauses for manual approval"
---

# Cut v0.3.4 release on main, approve release environment, and verify artifacts

## Objective & Scope Boundary

Verify the combined `v0.3.4` release branch locally and guide human sign-off for merging to `main` and approving the `release` environment. Confirm all `v0.3.4` GitHub Release and `gh-pages/v2.0.1/` artifacts, and record the 40-char `V034_SHA` for Chapter 3[^release-wf][^autotag-wf][^gh-51].

Out of scope for this task:
- Never push branches, merge PRs, create or push Git tags, or approve GitHub Environments automatically.
- Never modify source files on `main` after `v0.3.4` is tagged (this task edits zero tracked files).

## Bounded Read Manifest

- `.github/workflows/release-unsigned.yml:228-479` — artifact naming, `approve-release`, `deploy-gh-pages`, and `create-release` expectations.
- `.github/workflows/auto-tag.yml:22-67` — `v0.3.4` tag creation logic on push to `main`.
- `test/unit_tests/test_extension_metadata.test:1-12` — expected `0.3.4` runtime version assertion.

## Symbol & Signature Contracts

1. **Pre-Merge Local Check**:
   - Run `make release && make lint && make test-unit` on the release branch combining `t02` and `t03`; run `make integration` if the latest CI run has not already validated the exact code commit.
2. **Human Sign-Off Stop 1 (PR Push, Merge & Tag Creation)**:
   - Present the `chore/release-v0.3.4` diff (`description.yml`, `.bumpversion.toml`, `test/unit_tests/test_extension_metadata.test`, `CHANGELOG.md`, `docs/COMPATIBILITY.md`) to `@cofin`.
   - Wait for `@cofin` to push, open/merge the release PR into `main`.
   - Confirm `.github/workflows/auto-tag.yml` creates and pushes annotated tag `v0.3.4` pointing to the merged `main` commit (fallback: if `auto-tag.yml` fails, `@cofin` manually creates and pushes annotated tag `v0.3.4`).
3. **Human Sign-Off Stop 2 (`release` Environment Approval — Issue #51 Verification)**:
   - Confirm `release-unsigned.yml` `validate-version` outputs `version=v0.3.4`, `duckdb_version=v2.0.1`, `is_prerelease=false`.
   - Confirm all 4 `build-matrix` jobs (`linux_amd64`, `linux_arm64`, `osx_arm64`, `windows_amd64`) succeed.
   - Confirm workflow execution pauses at `approve-release` waiting on the protected `release` environment (proving Issue #51 acceptance criteria)[^gh-51].
   - Wait for `@cofin` to explicitly approve deployment in GitHub Actions UI so `deploy-gh-pages` and `create-release` execute.
4. **Published Artifact & SHA Verification Contract**:
   - Peel tag `v0.3.4` to its exact 40-char commit SHA `V034_SHA` and verify `V034_SHA` equals `origin/main` release commit and matches `^[0-9a-f]{40}$`.
   - Verify GitHub Release `v0.3.4` has `draft: false`, `prerelease: false`, `latest: true`, and exact 9 assets:
     - `oracle-linux_amd64.duckdb_extension`, `oracle-linux_arm64.duckdb_extension`, `oracle-osx_arm64.duckdb_extension`, `oracle-windows_amd64.duckdb_extension`
     - `oracle-linux_amd64.tar.gz`, `oracle-linux_arm64.tar.gz`, `oracle-osx_arm64.tar.gz`, `oracle-windows_amd64.zip`
     - `SHA256SUMS.txt` (8 valid SHA-256 lines)
   - Verify HTTP `200` on all 4 `gh-pages` URLs:
     - `https://cofin.github.io/duckdb-oracle/v2.0.1/linux_amd64/oracle.duckdb_extension.gz`
     - `https://cofin.github.io/duckdb-oracle/v2.0.1/linux_arm64/oracle.duckdb_extension.gz`
     - `https://cofin.github.io/duckdb-oracle/v2.0.1/osx_arm64/oracle.duckdb_extension.gz`
     - `https://cofin.github.io/duckdb-oracle/v2.0.1/windows_amd64/oracle.duckdb_extension.gz`
   - Verify `gh-pages` preserves `v1.5.6/` artifacts (`keep_files: true`).
   - Run a clean-host DuckDB `v2.0.1` smoke install (`duckdb -unsigned -c "SET custom_extension_repository = 'https://cofin.github.io/duckdb-oracle'; FORCE INSTALL oracle; LOAD oracle; SELECT extension_version FROM duckdb_extensions() WHERE extension_name = 'oracle';"` -> `0.3.4`) without OCI SDK installed.

## Edge Cases & Error Semantics

- **Annotated vs lightweight tag peeling**: Annotated tags created by `auto-tag.yml` (`git tag -a`) resolve to a tag object SHA via `/git/ref/tags/v0.3.4` unless peeled to the underlying commit object (`object.type == "tag"` -> fetch `/git/tags/<sha>` -> `object.sha`, or locally `git rev-parse v0.3.4^{commit}`). Never copy an annotated tag object SHA into `repo.ref` in `duckdb/community-extensions`.
- **Transient runner failure in `build-matrix`**: Because `fail-fast: false`, re-running a failed platform job before approving `approve-release` ensures `deploy-gh-pages` and `create-release` receive all 4 required platform artifacts (`EXPECTED_COUNT=4`).
- **CDN propagation delay on `cofin.github.io`**: GitHub Pages rebuilds take 30–90 seconds after `deploy-gh-pages` finishes; re-probe HTTP `200` once the `pages-build-deployment` run finishes.

## Public-Seam Test Blueprint

- **Pre-merge local unit seam**: `make release && make lint && ./build/release/test/unittest "test/unit_tests/test_extension_metadata.test" && make test-unit`[^ext-meta-test].
- **Post-publish remote seam**: GitHub REST API check on `releases/tags/v0.3.4` and `releases/latest`, HTTP `HEAD` checks on all 4 `gh-pages/v2.0.1/` URLs, and clean DuckDB `v2.0.1` `FORCE INSTALL oracle; LOAD oracle;`.

## Verification

```bash
python3 -c '
import json, urllib.request
rel = json.loads(urllib.request.urlopen("https://api.github.com/repos/cofin/duckdb-oracle/releases/tags/v0.3.4").read())
latest = json.loads(urllib.request.urlopen("https://api.github.com/repos/cofin/duckdb-oracle/releases/latest").read())
assert rel["draft"] is False and rel["prerelease"] is False
assert latest["tag_name"] == "v0.3.4"
names = {a["name"] for a in rel["assets"]}
expected = {
    "oracle-linux_amd64.duckdb_extension", "oracle-linux_arm64.duckdb_extension",
    "oracle-osx_arm64.duckdb_extension", "oracle-windows_amd64.duckdb_extension",
    "oracle-linux_amd64.tar.gz", "oracle-linux_arm64.tar.gz",
    "oracle-osx_arm64.tar.gz", "oracle-windows_amd64.zip", "SHA256SUMS.txt",
}
assert names == expected, names
for plat in ("linux_amd64", "linux_arm64", "osx_arm64", "windows_amd64"):
    req = urllib.request.Request(f"https://cofin.github.io/duckdb-oracle/v2.0.1/{plat}/oracle.duckdb_extension.gz", method="HEAD")
    with urllib.request.urlopen(req) as resp:
        assert resp.status == 200, (plat, resp.status)
print("v0.3.4 release and gh-pages verified")
'
```

## Acceptance Criteria

- [ ] `v0.3.4` PR merged into `main` with explicit human sign-off and tag `v0.3.4` points to the exact 40-char commit SHA `V034_SHA`.
- [ ] `release-unsigned.yml` paused at `approve-release` (`environment: release`) and published only after explicit `@cofin` approval (satisfying Issue #51).
- [ ] GitHub Release `v0.3.4` (`latest: true`) hosts all 9 expected assets, all 4 `gh-pages/v2.0.1/` gzip binaries return HTTP `200`, and `gh-pages/v1.5.6/` remains intact.
- [ ] Clean-host DuckDB `v2.0.1` loads `oracle` (`extension_version == 0.3.4`) without Oracle Instant Client installed, and `V034_SHA` is recorded for Chapter 3.

## Notes & Discoveries

- Keep the exact peeled 40-char `V034_SHA` recorded in execution notes so Chapter 3 `t01` pins the exact commit object rather than an annotated tag object SHA.
