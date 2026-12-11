---
type: Task
id: "community-extensions-submission:t01"
chapter_id: community-extensions-submission
title: "Prepare duckdb-community-extensions branch and validate dual-track oracle description.yml"
description: "Resolve exact peeled 40-char V034_SHA and V025_SHA commits, branch chore/oracle-0.3.4 cleanly off upstream/main in the sibling duckdb-community-extensions checkout, update only extensions/oracle/description.yml (omitting disabled andium and ref_next), and dry-validate scripts/build.py for v2.0.1 and v1.5.6."
worksheet_format: full
status: draft
state: pending
priority: P1
verification_strategy: static_validation
depends_on: []
read_set:
  - "description.yml:1-58"
  - ".agents/bundles/knowledge/domains/community-extensions.md:33-95"
files: []
tests: []
estimated_loc: 20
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
tags: [community-extensions, packaging, duckdb, descriptor]
sources:
  - id: desc-yml
    resource: "repo:description.yml"
    title: "Canonical duckdb-oracle extension descriptor"
  - id: comm-knowledge
    resource: "repo:.agents/bundles/knowledge/domains/community-extensions.md"
    title: "Community extensions multi-track routing rules and invariants"
  - id: upstream-desc
    resource: "https://github.com/duckdb/community-extensions/blob/main/extensions/oracle/description.yml"
    title: "Upstream oracle descriptor baseline"
  - id: upstream-build
    resource: "https://github.com/duckdb/community-extensions/blob/main/scripts/build.py"
    title: "Upstream multi-track ref/variegata build selector"
  - id: upstream-andium
    resource: "https://github.com/duckdb/community-extensions/blob/main/.github/workflows/build_andium.yml"
    title: "Disabled DuckDB v1.4.5 workflow (if: false)"
  - id: upstream-next
    resource: "https://github.com/duckdb/community-extensions/blob/main/.github/workflows/build_next.yml"
    title: "Disabled ref_next workflow (if: false)"
---

# Prepare duckdb-community-extensions branch and validate dual-track oracle description.yml

## Objective & Scope Boundary

Prepare branch `chore/oracle-0.3.4` inside the sibling `duckdb-community-extensions` checkout (outside `duckdb-oracle`). Update `extensions/oracle/description.yml` with `version: 0.3.4`, 40-char `repo.ref` (`V034_SHA`), and 40-char `repo.variegata` (`V025_SHA`) while omitting `andium` and `ref_next`, then dry-validate `scripts/build.py` for `v2.0.1` and `v1.5.6`[^desc-yml][^comm-knowledge][^upstream-desc][^upstream-build].

Out of scope for this task:
- Never push `chore/oracle-0.3.4` or open the upstream PR automatically (`t02` stops for explicit human sign-off).
- Never create `extensions/oracle/description.yml` inside `duckdb-oracle` or touch any second file inside `duckdb-community-extensions`.

## Bounded Read Manifest

- `description.yml:1-58` — canonical `version`, `excluded_platforms`, `docs.hello_world`, and `docs.extended_description` on `duckdb-oracle` `main`.
- `.agents/bundles/knowledge/domains/community-extensions.md:33-95` — multi-track routing rules (`ref` vs `variegata`, zero `vcpkg_commit` rule).
- Sibling `duckdb-community-extensions` checkout: `extensions/oracle/description.yml`, `.github/workflows/build_andium.yml`, `.github/workflows/build_next.yml`, `scripts/build.py`.

## Symbol & Signature Contracts

1. **SHA Resolution & Integrity Guards (in `duckdb-oracle`)**:
   - `V034_SHA=$(git rev-parse v0.3.4^{commit})`
   - `V025_SHA=$(git rev-parse v0.2.5^{commit})`
   - Assert both match `^[0-9a-f]{40}$`, both have `git cat-file -t <sha> == commit`, `V034_SHA != V025_SHA`, `V034_SHA != d872f52f0a46c38c5f17b29b6e06f4a01eef0426`, `V025_SHA != 30e2c0e4588f7dbff54804666d773e2012ee2c90`, and neither equals known vcpkg SHAs (`cd61e1e26a038e82d6550a3ebbe0fbbfe7da78e3`, `84bab45d415d22042bd0b9081aea57f362da3f35`).
2. **Clean Contribution Branch Setup (in sibling `duckdb-community-extensions`)**:
   - Fetch `upstream/main`; create branch `chore/oracle-0.3.4` directly from `upstream/main` (never commit onto stale `chore/oracle-0.3.2`).
   - Delete any untracked scratch `env.sh` file before and after dry-running `scripts/build.py`.
3. **Exact `extensions/oracle/description.yml` Contract**:
   - `extension.version`: `0.3.4`
   - `extension.excluded_platforms`: `"wasm_mvp;wasm_eh;wasm_threads;windows_amd64_mingw;windows_arm64;linux_amd64_musl;linux_arm64_musl;osx_amd64"`
   - `repo.github`: `cofin/duckdb-oracle`
   - `repo.ref`: `<V034_SHA>`
   - `repo.variegata`: `<V025_SHA>`
   - Confirm `"andium" not in desc["repo"]` and `"ref_next" not in desc["repo"]` (upstream `build_andium.yml` and `build_next.yml` both have `if: false`)[^upstream-andium][^upstream-next].
   - Confirm `docs.hello_world` and `docs.extended_description` match `duckdb-oracle/description.yml`.
4. **Local `scripts/build.py` Dual-Track Dry Validation**:
   - Run `ALL_CHANGED_FILES=extensions/oracle/description.yml DUCKDB_LATEST_STABLE=v2.0.1 DUCKDB_VERSION=v2.0.1 python3 scripts/build.py` and verify `env.sh` contains `COMMUNITY_EXTENSION_REF=<V034_SHA>` and `COMMUNITY_EXTENSION_NAME=oracle`.
   - Run `ALL_CHANGED_FILES=extensions/oracle/description.yml DUCKDB_LATEST_STABLE=v2.0.1 DUCKDB_VERSION=v1.5.6 python3 scripts/build.py` and verify `env.sh` contains `COMMUNITY_EXTENSION_REF=<V025_SHA>` and `COMMUNITY_EXTENSION_NAME=oracle`.
   - Remove `env.sh` immediately after verifying so `git status --short` shows only `extensions/oracle/description.yml`.

## Edge Cases & Error Semantics

- **Upstream `DUCKDB_LATEST_STABLE` check**: Re-verify `.github/workflows/build.yml` on fresh `upstream/main` before running the dry check in case DuckDB published a newer patch release; pass that exact `DUCKDB_LATEST_STABLE` value.
- **Single-file PR enforcement**: `scripts/build.py` aborts if more than one descriptor changes; verify `git diff --name-only upstream/main` outputs only `extensions/oracle/description.yml`.
- **Signed commit hygiene**: When committing on `chore/oracle-0.3.4` in sibling `duckdb-community-extensions`, use a signed Conventional Commit (`chore(oracle): update to v0.3.4 and v0.2.5 releases`) and leave pushing/PR creation to `t02`.

## Public-Seam Test Blueprint

- YAML schema, SHA regex, omitted disabled tracks, `duckdb-oracle/description.yml` parity, single-file diff, and `scripts/build.py` output assertions for both `v2.0.1` and `v1.5.6`.

## Verification

```bash
# Run from the sibling duckdb-community-extensions checkout with V034_SHA and V025_SHA exported:
python3 -c '
import os, pathlib, re, subprocess, yaml
v034, v025 = os.environ["V034_SHA"], os.environ["V025_SHA"]
desc = yaml.safe_load(pathlib.Path("extensions/oracle/description.yml").read_text())
assert desc["extension"]["version"] == "0.3.4"
assert desc["repo"]["github"] == "cofin/duckdb-oracle"
assert desc["repo"]["ref"] == v034 and re.fullmatch(r"[0-9a-f]{40}", v034)
assert desc["repo"]["variegata"] == v025 and re.fullmatch(r"[0-9a-f]{40}", v025)
assert v034 != v025
assert v034 != "d872f52f0a46c38c5f17b29b6e06f4a01eef0426"
assert v025 != "30e2c0e4588f7dbff54804666d773e2012ee2c90"
vcpkg = {"cd61e1e26a038e82d6550a3ebbe0fbbfe7da78e3", "84bab45d415d22042bd0b9081aea57f362da3f35"}
assert v034 not in vcpkg and v025 not in vcpkg
assert "andium" not in desc["repo"] and "ref_next" not in desc["repo"]
changed = subprocess.check_output(["git", "diff", "--name-only", "upstream/main"], text=True).strip().splitlines()
assert changed == ["extensions/oracle/description.yml"], changed
for ver, expected in (("v2.0.1", v034), ("v1.5.6", v025)):
    env = dict(os.environ, ALL_CHANGED_FILES="extensions/oracle/description.yml", DUCKDB_LATEST_STABLE="v2.0.1", DUCKDB_VERSION=ver)
    subprocess.run(["python3", "scripts/build.py"], env=env, check=True)
    out = pathlib.Path("env.sh").read_text()
    assert f"COMMUNITY_EXTENSION_REF={expected}\n" in out, (ver, out)
pathlib.Path("env.sh").unlink(missing_ok=True)
print("community-extensions descriptor and build.py dry check passed")
'
```

## Acceptance Criteria

- [ ] `V034_SHA` and `V025_SHA` are verified 40-char peeled commit SHAs from `cofin/duckdb-oracle` tags `v0.3.4` and `v0.2.5` (neither a tag object SHA nor a `vcpkg_commit`).
- [ ] Clean branch `chore/oracle-0.3.4` off `upstream/main` modifies only `extensions/oracle/description.yml` (`version: 0.3.4`, `repo.ref`, `repo.variegata`, `andium` and `ref_next` omitted) with untracked `env.sh` deleted.
- [ ] `scripts/build.py` dry verification succeeds for both `v2.0.1` (`V034_SHA`) and `v1.5.6` (`V025_SHA`).

## Notes & Discoveries

- Verified live `duckdb/community-extensions/main` `.github/workflows/build_andium.yml` and `.github/workflows/build_next.yml` both contain `if: false`, while `build.yml` (`v2.0.1`) and `build_variegata.yml` (`v1.5.6`) are active with `deploy: 'true'`.
