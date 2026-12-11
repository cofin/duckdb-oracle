---
type: Task
id: "backport-and-release-v156:t13"
chapter_id: backport-and-release-v156
title: "Bump feat/duckdb-v1.5.6 extension version lockstep to 0.2.5"
description: "Run make bump-version bump=patch on the v1.5.6 backport branch so description.yml, .bumpversion.toml, and test/unit_tests/test_extension_metadata.test align at 0.2.5."
worksheet_format: compact
status: draft
state: pending
priority: P1
verification_strategy: static_validation
depends_on:
  - "backport-and-release-v156:t06"
  - "backport-and-release-v156:t07"
  - "backport-and-release-v156:t08"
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
tags: [backport, release, versioning, duckdb-v1-5-6]
sources:
  - id: desc-yml
    resource: "repo:description.yml"
    title: "Extension metadata and version file"
  - id: bump-toml
    resource: "repo:.bumpversion.toml"
    title: "bump-my-version configuration"
  - id: ext-meta-test
    resource: "repo:test/unit_tests/test_extension_metadata.test"
    title: "Runtime extension_version metadata assertion"
  - id: makefile
    resource: "repo:Makefile"
    title: "make bump-version target"
---

# Bump feat/duckdb-v1.5.6 extension version lockstep to 0.2.5

## Objective & Scope Boundary

Bump the DuckDB `v1.5.6` branch version from `0.2.4` to `0.2.5` via `make bump-version bump=patch`, updating `description.yml`, `.bumpversion.toml`, and `test/unit_tests/test_extension_metadata.test` in lockstep[^makefile][^bump-toml][^desc-yml][^ext-meta-test]. Do not edit `.github/workflows/release-unsigned.yml`, `CHANGELOG.md`, or `docs/COMPATIBILITY.md` (`t14`).

## Bounded Read Manifest

- `description.yml:1-16`
- `.bumpversion.toml:1-50`
- `test/unit_tests/test_extension_metadata.test:1-12`
- `Makefile:80-96`

## Contracts & Edge Cases

1. **Lockstep bump (`0.2.4` -> `0.2.5`)**:
   - Run `make bump-version bump=patch` on the `feat/duckdb-v1.5.6` backport branch.
   - Verify `description.yml` reads `version: 0.2.5`, `.bumpversion.toml` reads `current_version = "0.2.5"`, and `test/unit_tests/test_extension_metadata.test` expects `0.2.5`.
2. **CMake rebuild requirement**:
   - Rebuild with `make release` so the compiled DuckDB `v1.5.6` binary embeds `0.2.5` for `test_extension_metadata.test`.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Lockstep manifest parity | Parse `description.yml`, `.bumpversion.toml`, `test_extension_metadata.test` | All three report exact version `0.2.5` |
| Runtime metadata check | `./build/release/test/unittest "test/unit_tests/test_extension_metadata.test"` | `extension_version` equals `0.2.5` |

## Verification

```bash
make bump-version bump=patch
python3 -c '
import pathlib, re
desc = re.search(r"^  version:\s*(\S+)$", pathlib.Path("description.yml").read_text(), re.M).group(1)
toml = re.search(r"^current_version\s*=\s*\"([^\"]+)\"$", pathlib.Path(".bumpversion.toml").read_text(), re.M).group(1)
test = pathlib.Path("test/unit_tests/test_extension_metadata.test").read_text().strip().splitlines()[-1].strip()
assert desc == toml == test == "0.2.5", (desc, toml, test)
print("v0.2.5 lockstep verified")
'
make release
./build/release/test/unittest "test/unit_tests/test_extension_metadata.test"
```

## Acceptance Criteria

- [ ] `description.yml`, `.bumpversion.toml`, and `test/unit_tests/test_extension_metadata.test` all report `0.2.5`.
- [ ] `make release` and `test/unit_tests/test_extension_metadata.test` exit `0`.
