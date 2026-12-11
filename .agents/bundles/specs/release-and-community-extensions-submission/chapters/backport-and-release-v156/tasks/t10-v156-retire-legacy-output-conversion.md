---
type: Task
id: "backport-and-release-v156:t10"
chapter_id: backport-and-release-v156
title: "Retire legacy SetOracleOutputValue and Legacy shims on v1.5.6"
description: "Remove unused SetOracleOutputValue, temporary Legacy NUL-stripping shims, and header-public OracleConversionContext from src/include/oracle_type_conversion.hpp and src/oracle_type_conversion.cpp once scan callers use PopulateOracleOutputColumn."
worksheet_format: compact
status: draft
state: pending
priority: P2
verification_strategy: characterization
depends_on:
  - "backport-and-release-v156:t06"
read_set:
  - "src/include/oracle_type_conversion.hpp:1-31"
  - "src/oracle_type_conversion.cpp:1-307"
files:
  - src/include/oracle_type_conversion.hpp
  - src/oracle_type_conversion.cpp
tests: []
estimated_loc: 70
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
tags: [backport, cpp11, cleanup, conversion]
sources:
  - id: type-conv-hdr
    resource: "repo:src/include/oracle_type_conversion.hpp::SetOracleOutputValue"
    title: "Oracle output conversion header"
  - id: type-conv
    resource: "repo:src/oracle_type_conversion.cpp::SetOracleOutputValue"
    title: "Oracle output conversion implementation"
---

# Retire legacy SetOracleOutputValue and Legacy shims on v1.5.6

## Objective & Scope Boundary

Retire `SetOracleOutputValue`, temporary `Legacy*` trailing-NUL shims, and header-public `OracleConversionContext` from `src/include/oracle_type_conversion.hpp` and `src/oracle_type_conversion.cpp` now that `src/oracle_scan.cpp` (`t06`) exclusively calls `PopulateOracleOutputColumn`[^type-conv-hdr][^type-conv].

## Bounded Read Manifest

- `src/include/oracle_type_conversion.hpp:1-31`
- `src/oracle_type_conversion.cpp:1-307`

## Contracts & Edge Cases

1. **`src/include/oracle_type_conversion.hpp`**:
   - Remove `struct OracleConversionContext` and `void SetOracleOutputValue(...)`, leaving `TryParseOracleMetadataInt`, `TryParseOracleMetadataIndex`, `ParseOracleVectorElements`, and `PopulateOracleOutputColumn`.
2. **`src/oracle_type_conversion.cpp`**:
   - Move `OracleConversionContext` into an anonymous `namespace { ... }` inside `src/oracle_type_conversion.cpp` and remove `SetOracleOutputValue` plus any temporary `Legacy*` trailing-`'\0'` helpers.
   - Keep DuckDB `v1.5.6` `FlatVector::GetData<T>` and C++11 compliance intact.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Retired symbol audit | Search `src/` for `SetOracleOutputValue` | Zero matches |
| C++11 build, lint, unit tests | `make release && make lint && make test-unit` | Exit code `0` with zero `-Wunused-function` warnings |

## Verification

```bash
make release
make lint
make test-unit
python3 -c '
import pathlib
for p in pathlib.Path("src").rglob("*"):
    if p.is_file():
        assert "SetOracleOutputValue" not in p.read_text(), p
print("SetOracleOutputValue retired cleanly on v1.5.6")
'
```

## Acceptance Criteria

- [ ] `SetOracleOutputValue` and temporary `Legacy*` helpers are removed and `OracleConversionContext` is confined to `src/oracle_type_conversion.cpp`.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0`.
