---
type: Task
id: "oci-utf8-pooling-and-lifecycle:t04"
chapter_id: oci-utf8-pooling-and-lifecycle
title: "Remove duplicate OCI_ATTR_VECTOR_DATA_FORMAT macro and migrate scan ORACLE_DEBUG checks"
description: "Delete the duplicate #define OCI_ATTR_VECTOR_DATA_FORMAT macro and its #ifdef guard in src/oracle_scan.cpp atomically, and replace all 5 getenv(\"ORACLE_DEBUG\") calls in src/oracle_scan.cpp with OracleDebugEnabled()."
worksheet_format: compact
status: draft
state: completed
priority: P2
verification_strategy: characterization
depends_on: ["oci-utf8-pooling-and-lifecycle:t02"]
read_set:
  - "src/include/oracle_oci_api.hpp:100-150"
  - "src/oracle_scan.cpp:150-210"
  - "src/oracle_scan.cpp:260-285"
  - "src/oracle_scan.cpp:545-565"
  - "src/oracle_scan.cpp:675-705"
files:
  - src/include/oracle_oci_api.hpp
  - src/oracle_scan.cpp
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
created_at: 2026-12-11T01:16:07Z
commit: 015fc9f
tags: [oracle, oci, cleanup, concurrency, scan]
sources:
  - id: oci-api-hdr
    resource: repo:src/include/oracle_oci_api.hpp
    title: "Duplicate OCI_ATTR_VECTOR_DATA_FORMAT macro definition"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleBindInternal
    title: "SQLT_VEC format guard and scan ORACLE_DEBUG call sites"
completed_at: 2026-12-11T04:42:39Z
---

# Remove duplicate OCI_ATTR_VECTOR_DATA_FORMAT macro and migrate scan ORACLE_DEBUG checks

## Objective & Scope Boundary

Remove the duplicate preprocessor macro `#define OCI_ATTR_VECTOR_DATA_FORMAT 696` in `src/include/oracle_oci_api.hpp` together with its matching `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` / `#endif` guard in `src/oracle_scan.cpp` so `SQLT_VEC` format detection unconditionally uses `constexpr ub4 OCI_ATTR_VECTOR_DATA_FORMAT = 696;`, and replace all 5 `getenv("ORACLE_DEBUG")` call sites in `src/oracle_scan.cpp` with `OracleDebugEnabled()`[^oci-api-hdr][^oracle-scan].

Out of scope for this task:
- Do not change scan define types, buffer sizing, or statement preparation in `src/oracle_scan.cpp` (owned by Chapter 2).
- Do not touch `src/oracle_pushdown.cpp`, `src/oracle_functions.cpp`, or `src/storage/oracle_write.cpp` (owned by `t05`).

## Bounded Read Manifest

- `src/include/oracle_oci_api.hpp:100-150` — `constexpr ub4 OCI_ATTR_VECTOR_DATA_FORMAT = 696;` followed by the duplicate `#ifndef/#define/#endif` block.
- `src/oracle_scan.cpp:150-210` — `getenv("ORACLE_DEBUG")` call sites in `OracleBindInternal` (lines 159, 199).
- `src/oracle_scan.cpp:260-285` — `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` / `#endif` around `SQLT_VEC` format attribute lookup (lines 266–280).
- `src/oracle_scan.cpp:545-565` — `getenv("ORACLE_DEBUG")` call site in `OracleInitGlobal` (line 552).
- `src/oracle_scan.cpp:675-705` — `getenv("ORACLE_DEBUG")` call sites in `OracleQueryFunction` (lines 680, 699).

## Contracts & Edge Cases

- **Atomic macro + guard removal**: Keep `constexpr ub4 OCI_ATTR_VECTOR_DATA_FORMAT = 696;` in `src/include/oracle_oci_api.hpp` and delete the 3-line `#ifndef OCI_ATTR_VECTOR_DATA_FORMAT` / `#define OCI_ATTR_VECTOR_DATA_FORMAT 696` / `#endif` block. Simultaneously delete `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` and its matching `#endif` in `src/oracle_scan.cpp::OracleBindInternal` so `if (data_type == SQLT_VEC)` stays active (a `#ifdef` check against a `constexpr` variable without a macro would silently compile out `VECTOR(*, FLOAT64/INT8/BINARY)` format detection).
- **Replace all 5 scan `getenv("ORACLE_DEBUG")` calls**:
  - `OracleBindInternal` (2 sites): `if (OracleDebugEnabled())` and `if (result->settings.debug_show_queries || OracleDebugEnabled())`.
  - `OracleInitGlobal` (1 site): `if (bind.settings.debug_show_queries || OracleDebugEnabled())`.
  - `OracleQueryFunction` (2 sites): `if (bind_data.settings.debug_show_queries || OracleDebugEnabled())` and `if (OracleDebugEnabled())`.
- `src/oracle_scan.cpp` already includes `"oracle_utils.hpp"`.

## Test Matrix

| Check | Expected Result |
| --- | --- |
| `make release && make lint` | Zero compiler or `clang-tidy` warnings; `SQLT_VEC` format detection compiles against `constexpr ub4 OCI_ATTR_VECTOR_DATA_FORMAT` |
| `make test-unit` | All 17 offline unit test files pass |
| Static grep on edited files | Zero `#define OCI_ATTR_VECTOR_DATA_FORMAT`, zero `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT`, and zero `getenv("ORACLE_DEBUG")` in `src/oracle_scan.cpp` |

## Verification

```bash
make release
make lint
make test-unit
! grep -n "#define OCI_ATTR_VECTOR_DATA_FORMAT" src/include/oracle_oci_api.hpp
! grep -n -E "ifdef OCI_ATTR_VECTOR_DATA_FORMAT|getenv\(\"ORACLE_DEBUG\"\)" src/oracle_scan.cpp
```

## Acceptance Criteria

- [ ] Duplicate `#ifndef/#define/#endif OCI_ATTR_VECTOR_DATA_FORMAT` is removed from `src/include/oracle_oci_api.hpp` while `constexpr ub4 OCI_ATTR_VECTOR_DATA_FORMAT = 696;` remains.
- [ ] `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` / `#endif` is removed from `src/oracle_scan.cpp` with the `SQLT_VEC` format lookup preserved unconditionally.
- [ ] All 5 `getenv("ORACLE_DEBUG")` calls in `src/oracle_scan.cpp` use `OracleDebugEnabled()`.
- [ ] `make release`, `make lint`, and `make test-unit` pass with exit code `0`.
