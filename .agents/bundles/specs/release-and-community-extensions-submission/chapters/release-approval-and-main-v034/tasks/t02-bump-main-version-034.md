---
type: Task
id: "release-approval-and-main-v034:t02"
chapter_id: release-approval-and-main-v034
title: "Bump main extension version lockstep to 0.3.4"
description: "Run make bump-version bump=patch on the v0.3.4 release branch off updated main so description.yml, .bumpversion.toml, and test/unit_tests/test_extension_metadata.test align at 0.3.4 and pass offline build, lint, and unit checks."
worksheet_format: compact
status: draft
state: pending
priority: P1
verification_strategy: static_validation
depends_on:
  - "release-approval-and-main-v034:t01"
read_set:
  - "description.yml:1-16"
  - ".bumpversion.toml:1-50"
  - "test/unit_tests/test_extension_metadata.test:1-12"
  - "Makefile:80-96"
files:
  - description.yml
  - .bumpversion.toml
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
tags: [release, versioning, bump, metadata]
sources:
  - id: desc-yml
    resource: "repo:description.yml"
    title: "Canonical extension version and excluded_platforms descriptor"
  - id: bump-toml
    resource: "repo:.bumpversion.toml"
    title: "bump-my-version configuration syncing 3 files"
  - id: ext-meta-test
    resource: "repo:test/unit_tests/test_extension_metadata.test"
    title: "Runtime extension_version sqllogictest assertion"
  - id: makefile
    resource: "repo:Makefile"
    title: "make bump-version target"
---

# Bump main extension version lockstep to 0.3.4

## Objective & Scope Boundary

Bump the `main` (DuckDB `v2.0.1`) extension version from `0.3.3` to `0.3.4` on a release prep branch off updated `main` using `make bump-version bump=patch`[^makefile][^bump-toml][^desc-yml][^ext-meta-test]. Do not edit `CHANGELOG.md` or `docs/COMPATIBILITY.md` (`t03`), do not commit or push tags, and do not modify `excluded_platforms` or `repo.ref: HEAD`.

## Bounded Read Manifest

- `description.yml:1-16`
- `.bumpversion.toml:1-50`
- `test/unit_tests/test_extension_metadata.test:1-12`
- `Makefile:80-96`

## Contracts & Edge Cases

1. **Canonical bump execution**:
   - Run `make bump-version bump=patch` (`uvx bump-my-version bump patch`).
   - Confirm `description.yml` changes `version: 0.3.3` -> `version: 0.3.4` while keeping `excluded_platforms: "wasm_mvp;wasm_eh;wasm_threads;windows_amd64_mingw;windows_arm64;linux_amd64_musl;linux_arm64_musl;osx_amd64"` and `repo.ref: HEAD`.
   - Confirm `.bumpversion.toml` changes `current_version = "0.3.3"` -> `current_version = "0.3.4"`.
   - Confirm `test/unit_tests/test_extension_metadata.test` changes expected `extension_version` from `0.3.3` to `0.3.4`.
2. **CMake rebuild requirement**:
   - DuckDB's extension build reads `description.yml` to embed `EXT_VERSION_ORACLE`; run `make release` after bumping so the compiled binary reports `0.3.4` rather than cached `0.3.3`.
3. **Zero OCI SDK invariant**:
   - `make test-unit` and `./build/release/test/unittest "test/unit_tests/test_extension_metadata.test"` must pass without Oracle Instant Client installed.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Lockstep manifest parity | Parse `description.yml`, `.bumpversion.toml`, `test_extension_metadata.test` | All three report exact version `0.3.4` |
| Runtime metadata check | `./build/release/test/unittest "test/unit_tests/test_extension_metadata.test"` | `extension_version` equals `0.3.4` |
| Offline build and lint | `make release && make lint && make test-unit` | Exit code `0` with zero OCI SDK dependency |

## Verification

```bash
make bump-version bump=patch
python3 -c '
import pathlib, re
desc = re.search(r"^  version:\s*(\S+)$", pathlib.Path("description.yml").read_text(), re.M).group(1)
toml = re.search(r"^current_version\s*=\s*\"([^\"]+)\"$", pathlib.Path(".bumpversion.toml").read_text(), re.M).group(1)
test = pathlib.Path("test/unit_tests/test_extension_metadata.test").read_text().strip().splitlines()[-1].strip()
assert desc == toml == test == "0.3.4", (desc, toml, test)
print("v0.3.4 lockstep verified")
'
make release
make lint
./build/release/test/unittest "test/unit_tests/test_extension_metadata.test"
make test-unit
```

## Acceptance Criteria

- [ ] `description.yml`, `.bumpversion.toml`, and `test/unit_tests/test_extension_metadata.test` all report `0.3.4`.
- [ ] `description.yml` preserves all 8 `excluded_platforms` and `repo.ref: HEAD`.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0` with `test_extension_metadata.test` confirming runtime `extension_version == 0.3.4`.
