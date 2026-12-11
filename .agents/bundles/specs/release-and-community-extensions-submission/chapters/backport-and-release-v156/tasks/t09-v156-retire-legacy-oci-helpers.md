---
type: Task
id: "backport-and-release-v156:t09"
chapter_id: backport-and-release-v156
title: "Retire legacy OCIStmtPrepare, AllocateOCIStatement, and duplicate vector macro on v1.5.6"
description: "Remove now-unused OCIEnvCreate, OCIStmtPrepare, AllocateOCIStatement, AllocateSharedOCIStatement, and duplicate #define OCI_ATTR_VECTOR_DATA_FORMAT from oracle_oci_api.hpp, oracle_oci_api.cpp, and oracle_utils.hpp on feat/duckdb-v1.5.6."
worksheet_format: compact
status: draft
state: pending
priority: P2
verification_strategy: characterization
depends_on:
  - "backport-and-release-v156:t06"
  - "backport-and-release-v156:t07"
  - "backport-and-release-v156:t08"
read_set:
  - "src/include/oracle_oci_api.hpp:115-200"
  - "src/oracle_oci_api.cpp:20-265"
  - "src/include/oracle_utils.hpp:40-144"
files:
  - src/include/oracle_oci_api.hpp
  - src/oracle_oci_api.cpp
  - src/include/oracle_utils.hpp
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
created_at: 2026-12-11T02:40:00Z
commit: null
tags: [backport, cpp11, cleanup, oci]
sources:
  - id: oci-api-hdr
    resource: "repo:src/include/oracle_oci_api.hpp"
    title: "In-tree OCI C ABI declarations and vector constant"
  - id: oci-api-cpp
    resource: "repo:src/oracle_oci_api.cpp::EnsureOCILoaded"
    title: "Lazy runtime OCI symbol table"
  - id: oracle-utils
    resource: "repo:src/include/oracle_utils.hpp::HasDuplicateColumnNames"
    title: "OCI RAII statement helpers"
---

# Retire legacy OCIStmtPrepare, AllocateOCIStatement, and duplicate vector macro on v1.5.6

## Objective & Scope Boundary

Remove dead legacy OCI statement and environment symbols once all callers (`t02`, `t06`, `t07`, `t08`) have migrated to `OCIEnvNlsCreate` and `PrepareOCIStatement`[^oci-api-hdr][^oci-api-cpp][^oracle-utils]. Do not modify scan, write, or test files.

## Bounded Read Manifest

- `src/include/oracle_oci_api.hpp:115-200`
- `src/oracle_oci_api.cpp:20-265`
- `src/include/oracle_utils.hpp:40-144`

## Contracts & Edge Cases

1. **`src/include/oracle_oci_api.hpp`**:
   - Delete `#ifndef OCI_ATTR_VECTOR_DATA_FORMAT` / `#define OCI_ATTR_VECTOR_DATA_FORMAT 696` / `#endif` (retaining `constexpr ub4 OCI_ATTR_VECTOR_DATA_FORMAT = 696;`; `#ifdef` in `src/oracle_scan.cpp` was already removed in `t06`).
   - Delete misnumbered `OCI_ATTR_CONN_TIMEOUT = 177` (whose sole caller in `src/oracle_connection_manager.cpp` was removed in `t02`), `OCIEnvCreate(...)`, and `OCIStmtPrepare(...)` declarations.
2. **`src/oracle_oci_api.cpp`**:
   - Delete `pOCIEnvCreate` and `pOCIStmtPrepare` from `OCIFunctionTable`, `EnsureOCILoaded()`, and their wrapper definitions.
3. **`src/include/oracle_utils.hpp`**:
   - Delete unused `AllocateOCIStatement(...)` and `AllocateSharedOCIStatement(...)`.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Zero retired symbols in `src/` | Search `src/` for `OCIEnvCreate`, `OCIStmtPrepare(`, `AllocateOCIStatement`, `AllocateSharedOCIStatement`, `#define OCI_ATTR_VECTOR_DATA_FORMAT` | Zero matches |
| Offline C++11 build and lint | `make release && make lint && make test-unit` | Exit code `0` |

## Verification

```bash
make release
make lint
make test-unit
python3 -c '
import pathlib, re
for p in pathlib.Path("src").rglob("*"):
    if p.is_file():
        t = p.read_text()
        for pat in (r"\bOCIEnvCreate\b", r"\bOCIStmtPrepare\s*\(", r"\bAllocateOCIStatement\b", r"\bAllocateSharedOCIStatement\b", r"#define\s+OCI_ATTR_VECTOR_DATA_FORMAT"):
            assert not re.search(pat, t), (p, pat)
print("v1.5.6 legacy OCI helpers retired cleanly")
'
```

## Acceptance Criteria

- [ ] `OCIEnvCreate`, `OCIStmtPrepare`, `AllocateOCIStatement`, `AllocateSharedOCIStatement`, and duplicate `#define OCI_ATTR_VECTOR_DATA_FORMAT` are removed.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0`.
