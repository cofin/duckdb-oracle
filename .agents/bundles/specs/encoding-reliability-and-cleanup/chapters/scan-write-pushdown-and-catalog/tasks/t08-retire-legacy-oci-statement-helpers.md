---
type: Task
id: "scan-write-pushdown-and-catalog:t08"
chapter_id: scan-write-pushdown-and-catalog
title: "Retire legacy AllocateOCIStatement, AllocateSharedOCIStatement, and OCIStmtPrepare symbols"
description: "Remove unused legacy statement allocation helpers from oracle_utils.hpp and retire OCIStmtPrepare from oracle_oci_api.hpp and oracle_oci_api.cpp once all statement callers use PrepareOCIStatement or PrepareSharedOCIStatement."
worksheet_format: compact
status: draft
state: completed
priority: P2
verification_strategy: characterization
depends_on:
  - "scan-write-pushdown-and-catalog:t04"
  - "scan-write-pushdown-and-catalog:t05"
  - "scan-write-pushdown-and-catalog:t06"
read_set:
  - "src/include/oracle_utils.hpp:118-133"
  - "src/include/oracle_oci_api.hpp:171-199"
  - "src/oracle_oci_api.cpp:22-46"
  - "src/oracle_oci_api.cpp:167-196"
  - "src/oracle_oci_api.cpp:263-267"
files:
  - src/include/oracle_utils.hpp
  - src/include/oracle_oci_api.hpp
  - src/oracle_oci_api.cpp
tests: []
estimated_loc: 45
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
last_verified_at: null
last_verified_commit: null
verification_evidence: null
created_at: 2026-12-11T01:16:07Z
updated_at: 2026-12-11T02:02:00Z
commit: 015fc9f
sources:
  - id: oracle-utils
    resource: repo:src/include/oracle_utils.hpp::AllocateOCIStatement
    title: "Legacy OCI statement handle helpers"
  - id: oci-api-hdr
    resource: repo:src/include/oracle_oci_api.hpp::OCIStmtPrepare
    title: "In-tree OCI C ABI statement prepare declaration"
  - id: oci-api-cpp
    resource: repo:src/oracle_oci_api.cpp::OCIStmtPrepare
    title: "Lazy OCI symbol resolver and wrapper"
tags: [oracle, oci, cleanup, statement-cache]
completed_at: 2026-12-11T05:05:54Z
---

# Retire legacy AllocateOCIStatement, AllocateSharedOCIStatement, and OCIStmtPrepare symbols

## Objective & Scope Boundary

Remove dead legacy `OCIHandleAlloc` + `OCIStmtPrepare` statement helpers and the unused `OCIStmtPrepare` dynamic symbol binding after Chapter 1 (`src/oracle_connection_manager.cpp`) and Chapter 2 (`t04`, `t05`, `t06`) have migrated every statement caller to `PrepareOCIStatement` and `PrepareSharedOCIStatement`[^oracle-utils][^oci-api-hdr][^oci-api-cpp].

Out of scope: modifying `OCIHandlePtr` (still used for `OCIError`, `OCISvcCtx`, `OCIServer`, `OCISession`), `OCIStmtPrepare2`, `OCIStmtRelease`, retiring `SetOracleOutputValue` / header-public `OracleConversionContext` (owned by `t09`), internalizing `OracleBindInternal` (owned by `t10`), or updating documentation/OKF files (Chapter 3 updates the symbol count in `oracle-oci-subsystem.md`).

## Bounded Read Manifest

- `"src/include/oracle_utils.hpp:118-133"`
- `"src/include/oracle_oci_api.hpp:171-199"`
- `"src/oracle_oci_api.cpp:22-46"`
- `"src/oracle_oci_api.cpp:167-196"`
- `"src/oracle_oci_api.cpp:263-267"`

## Contracts & Edge Cases

- Remove `AllocateOCIStatement` and `AllocateSharedOCIStatement` from `src/include/oracle_utils.hpp`, preserving `OCIStmtReleaseDeleter`, `OCIStmtPtr`, `PrepareOCIStatement`, `PrepareSharedOCIStatement`, `OCIHandlePtr`, `OCIDescriptorPtr`, `OracleDebugEnabled`, and `HasDuplicateColumnNames`.
- Remove the `sword OCIStmtPrepare(...)` declaration from `src/include/oracle_oci_api.hpp`.
- Remove `pOCIStmtPrepare` from `OCIFunctionTable`, remove `ResolveOCISymbol<...>(handle, "OCIStmtPrepare")` from `EnsureOCILoaded`, and remove the `OCIStmtPrepare(...)` dispatch wrapper from `src/oracle_oci_api.cpp` (leaving `23` active lazily resolved OCI symbols).
- Confirm zero remaining references to `AllocateOCIStatement`, `AllocateSharedOCIStatement`, or `OCIStmtPrepare(` anywhere under `src/`.
- Preserve `FP-OCI-04` (in-tree C ABI typedefs + lazy `dlsym`/`GetProcAddress`) and zero compile-time/load-time dependency on `libclntsh` / `oci.dll`.

## Test Matrix

| Case | Check | Expected Outcome |
| --- | --- | --- |
| Zero dead references | `grep -rn "AllocateOCIStatement\|AllocateSharedOCIStatement\|OCIStmtPrepare(" src/` | Zero matches (exit `1` from `grep`) |
| Offline compile & static analysis | `make release && make lint` | Clean build with `clang-format` and `clang-tidy` exit `0` |
| Zero OCI SDK load-time dependency | `make test-unit` | All 17 unit `.test` files pass without Instant Client installed |

## Verification

- Dead-symbol check: `test -z "$(grep -rn 'AllocateOCIStatement\|AllocateSharedOCIStatement\|OCIStmtPrepare(' src/)"`
- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_utils.hpp src/include/oracle_oci_api.hpp src/oracle_oci_api.cpp && make lint`
- Build and offline unit checks: `make release && make test-unit`

## Acceptance Criteria

- [ ] Maps to R11: `AllocateOCIStatement`, `AllocateSharedOCIStatement`, and `OCIStmtPrepare` are completely removed from `oracle_utils.hpp`, `oracle_oci_api.hpp`, and `oracle_oci_api.cpp`.
- [ ] Zero callers under `src/` reference the retired symbols or call `OCIHandleFree` on an `OCIStmtPrepare2` handle.
- [ ] `make release && make lint && make test-unit` exits `0`.
