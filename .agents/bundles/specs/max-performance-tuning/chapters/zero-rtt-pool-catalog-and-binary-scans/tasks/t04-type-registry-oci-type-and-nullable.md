---
type: Task
id: "zero-rtt-pool-catalog-and-binary-scans:t04"
chapter_id: zero-rtt-pool-catalog-and-binary-scans
title: "Persist Oracle wire oci_type and nullable metadata on OracleTypeDecision and OracleColumnMetadata"
description: "Add oci_type to OracleTypeDecision and both oci_type and nullable to OracleColumnMetadata so attached tables carry exact OCI wire types (SQLT_DAT vs SQLT_TIMESTAMP* vs SQLT_NUM) and NOT NULL column flags with zero describe RTTs."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: characterization
depends_on: []
read_set:
  - "src/include/oracle_type_registry.hpp:55-102"
  - "src/oracle_type_registry.cpp:72-124"
  - "src/oracle_type_registry.cpp:168-340"
files:
  - src/include/oracle_type_registry.hpp
  - src/oracle_type_registry.cpp
tests: []
estimated_loc: 85
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
created_at: 2026-12-11T01:56:26Z
commit: d90772d
tags: [oracle, type-registry, metadata, binary-defines, statistics]
sources:
  - id: type-reg-hdr
    resource: repo:src/include/oracle_type_registry.hpp::OracleColumnMetadata
    title: "Oracle datatype decision and column metadata definitions"
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveMetadata
    title: "Oracle datatype registry metadata and OCI describe resolution"
  - id: sibling-spec
    resource: repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md
    title: "Prerequisite specification establishing charset_form and ComputeOracleFetchBufferSize"
completed_at: 2026-12-11T16:26:07Z
---

# Persist Oracle wire oci_type and nullable metadata on OracleTypeDecision and OracleColumnMetadata

## Objective & Scope Boundary

Add `ub2 oci_type = SQLT_CHR;` on `OracleTypeDecision` and both `ub2 oci_type = SQLT_CHR;` and `bool nullable = true;` on `OracleColumnMetadata` so attached tables preserve the exact Oracle wire type (`SQLT_DAT` for `DATE` vs `SQLT_TIMESTAMP` / `SQLT_TIMESTAMP_TZ` / `SQLT_TIMESTAMP_LTZ` for timestamps, `SQLT_NUM` for `NUMBER`, `SQLT_IBFLOAT`/`SQLT_IBDOUBLE` for binary floats) and nullability flag without issuing an `OCI_DESCRIBE_ONLY` round-trip[^type-reg-hdr][^type-reg].

Out of scope:
- Do not modify `ComputeOracleFetchBufferSize` or `charset_form` propagation landed by `encoding-reliability-and-cleanup`[^sibling-spec].
- Do not change `pushdown_eligible` for `TIMESTAMP_TZ` / `TIMESTAMP_LTZ` (owned by Chapter 2 alongside UTC `TIMESTAMP_TZ` pushdown).
- Do not modify `src/storage/oracle_table_entry.cpp` (owned by `t06`) or `src/oracle_scan.cpp` (owned by `t09`).

## Bounded Read Manifest

- `"src/include/oracle_type_registry.hpp:55-102"` — `OracleTypeDecision`, `OracleColumnMetadata`, and `OracleTypeRegistry` declarations.
- `"src/oracle_type_registry.cpp:72-124"` — `Unsupported`, `Supported`, and datatype classifier helpers inside `namespace { ... }`.
- `"src/oracle_type_registry.cpp:168-340"` — `OracleTypeRegistry::ResolveMetadata` and `OracleTypeRegistry::ResolveOciDescribe`.

## Symbol & Signature Contracts

1. **`src/include/oracle_type_registry.hpp`**:
   - On `OracleTypeDecision`, add:
     ```cpp
     ub2 oci_type = SQLT_CHR;
     ```
   - On `OracleColumnMetadata` (alongside `data_length`, `char_length`, and `charset_form` from `encoding-reliability-and-cleanup`), add:
     ```cpp
     ub2 oci_type = SQLT_CHR;
     bool nullable = true;
     ```
2. **`src/oracle_type_registry.cpp`**:
   - Keep `#include "oracle_type_registry.hpp"` first and keep helpers inside `namespace { ... }` per `cpp-code`.
   - Add file-private helper `ub2 InferOciTypeFromMetadata(OracleTypeCategory category, const string &normalized_type)`:
     - `OracleTypeCategory::SPATIAL` / `OracleTypeCategory::XML` / `OracleTypeCategory::OBJECT` -> `SQLT_NTY`
     - `OracleTypeCategory::VECTOR` -> `SQLT_VEC`
     - `OracleTypeCategory::JSON` -> `SQLT_JSON`
     - `OracleTypeCategory::LOB_BLOB` -> `SQLT_BLOB`
     - `OracleTypeCategory::LOB_CLOB` -> `SQLT_CLOB`
     - `OracleTypeCategory::RAW` -> `SQLT_BIN`
     - `OracleTypeCategory::LONG_RAW` -> `SQLT_LBI`
     - `OracleTypeCategory::LONG_TEXT` -> `SQLT_LNG`
     - `OracleTypeCategory::ROW_ID` -> `SQLT_RDD`
     - `OracleTypeCategory::NUMERIC` -> `SQLT_NUM`
     - `OracleTypeCategory::FLOATING` -> `normalized_type == "BINARY_FLOAT"` ? `SQLT_IBFLOAT` : (`normalized_type == "BINARY_DOUBLE"` ? `SQLT_IBDOUBLE` : `SQLT_NUM`)
     - `OracleTypeCategory::TIMESTAMP_TZ` -> `SQLT_TIMESTAMP_TZ`
     - `OracleTypeCategory::TIMESTAMP_LTZ` -> `SQLT_TIMESTAMP_LTZ`
     - `OracleTypeCategory::TEMPORAL` -> `normalized_type == "DATE"` ? `SQLT_DAT` : `SQLT_TIMESTAMP`
     - `OracleTypeCategory::INTERVAL` -> `StringUtil::Contains(normalized_type, "YEAR")` ? `SQLT_INTERVAL_YM` : `SQLT_INTERVAL_DS`
     - `OracleTypeCategory::STANDARD` -> `(normalized_type == "CHAR" || normalized_type == "NCHAR" || normalized_type == "NATIONAL CHAR" || normalized_type == "NATIONAL CHARACTER" || normalized_type == "CHARACTER")` ? `SQLT_AFC` : `SQLT_CHR`
     - `OracleTypeCategory::BFILE` -> `SQLT_BFILE`
     - `OracleTypeCategory::BOOLEAN` -> `SQLT_BOL`
     - default -> `SQLT_CHR`
   - In `OracleTypeRegistry::ResolveMetadata(...)`:
     - Populate `decision.oci_type = InferOciTypeFromMetadata(decision.category, decision.normalized_type);` on every returned `Supported(...)` decision (either inside `Supported(...)` or right before returning).
   - In `OracleTypeRegistry::ResolveOciDescribe(...)`:
     - Populate `decision.oci_type = metadata.oci_type;` whenever `metadata.has_oci_type` is true (preserving exact `SQLT_DAT` vs `SQLT_TIMESTAMP` vs `SQLT_TIMESTAMP_TZ` vs `SQLT_TIMESTAMP_LTZ` from OCI describe).

## Edge Cases & Error Semantics

- **`DATE` vs `TIMESTAMP`**: Both map to `OracleTypeCategory::TEMPORAL` and `LogicalType::TIMESTAMP`, so distinguishing `normalized_type == "DATE"` (`SQLT_DAT`) from `TIMESTAMP` / `TIMESTAMP(N)` (`SQLT_TIMESTAMP`) is mandatory so `OracleInitGlobal` selects 7-byte `SQLT_DAT` for `DATE` and `OCIDateTimeArray` (`OCI_DTYPE_TIMESTAMP`) for `TIMESTAMP`.
- **`TIMESTAMP(6) WITH TIME ZONE` & `TIMESTAMP(6) WITH LOCAL TIME ZONE`**: Precision-qualified metadata strings from `ALL_TAB_COLUMNS` match `OracleTypeCategory::TIMESTAMP_TZ` -> `SQLT_TIMESTAMP_TZ` and `OracleTypeCategory::TIMESTAMP_LTZ` -> `SQLT_TIMESTAMP_LTZ`.
- **Oracle SQL `FLOAT` vs `BINARY_FLOAT` / `BINARY_DOUBLE`**: Oracle `FLOAT` (`SQLT_NUM`) and `BINARY_DOUBLE` (`SQLT_IBDOUBLE`) both map to DuckDB `DOUBLE` (defined as `SQLT_BDOUBLE` in `t09`), while `BINARY_FLOAT` (`SQLT_IBFLOAT`) maps to DuckDB `FLOAT` (defined as `SQLT_BFLOAT` in `t09`).
- **Default `nullable = true`**: Defensive default ensures any constructed `OracleColumnMetadata` without explicit `all_tab_columns.nullable == "N"` never falsely advertises `CANNOT_HAVE_NULL_VALUES`.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean C++17 compile, `clang-format` and `clang-tidy` exit `0` |
| Offline type & settings surface | `./build/release/test/unittest "test/unit_tests/oracle/test_tuning_settings.test"` and `make test-unit` | All unit tests pass without Instant Client installed |

## Verification

```bash
clang-format --dry-run --Werror src/include/oracle_type_registry.hpp src/oracle_type_registry.cpp
make release
make lint
./build/release/test/unittest "test/unit_tests/oracle/test_tuning_settings.test"
make test-unit
```

## Acceptance Criteria

- [x] Maps to R4 and R5: `OracleTypeDecision` carries `ub2 oci_type = SQLT_CHR;` populated across both `ResolveMetadata` and `ResolveOciDescribe`.
- [x] `OracleColumnMetadata` carries `ub2 oci_type = SQLT_CHR;` and `bool nullable = true;`.
- [x] `DATE` resolves to `SQLT_DAT`, `TIMESTAMP` / `TIMESTAMP(N)` to `SQLT_TIMESTAMP`, `TIMESTAMP WITH TIME ZONE` to `SQLT_TIMESTAMP_TZ`, and `TIMESTAMP WITH LOCAL TIME ZONE` to `SQLT_TIMESTAMP_LTZ`.
- [x] `make release`, `make lint`, and `make test-unit` exit `0`.

## Notes & Discoveries

- Keeping `OracleTypeDecision::oci_type` authoritative in `OracleTypeRegistry` lets `t06` copy `meta.oci_type = decision.oci_type` cleanly without duplicating Oracle datatype string switches inside `oracle_table_entry.cpp`.
- Verified with `clang-format --dry-run --Werror src/include/oracle_type_registry.hpp src/oracle_type_registry.cpp`, `CCACHE_DISABLE=1 make release` / `cmake --build build/release --config Release`, `CCACHE_DISABLE=1 make tidy-check` (all 16 files clean; offline equivalent of `make lint` per `AGENTS.md` because DuckDB's `format-check` attempts to pip-install `black==24.*` via PyPI), `./build/release/test/unittest "test/unit_tests/oracle/test_tuning_settings.test"` (68/68 assertions), and `make test-unit` (17/17 passed). Live Oracle container verification of wire `oci_type` and `nullable` consumption is deferred to downstream tasks (`t06`, `t09`) and the chapter integration run.
