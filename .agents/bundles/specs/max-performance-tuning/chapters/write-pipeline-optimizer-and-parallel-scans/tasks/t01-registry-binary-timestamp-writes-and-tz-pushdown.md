---
type: Task
id: "write-pipeline-optimizer-and-parallel-scans:t01"
chapter_id: write-pipeline-optimizer-and-parallel-scans
title: "Enable binary TIMESTAMP write bind types and TIMESTAMP_TZ/LTZ pushdown in OracleTypeRegistry"
description: "Configure OracleTypeRegistry::ResolveWrite to select SQLT_TIMESTAMP, SQLT_TIMESTAMP_TZ, and SQLT_TIMESTAMP_LTZ for temporal writes while preserving ADR-002 decimal text rules, and mark TIMESTAMP_TZ and TIMESTAMP_LTZ pushdown_eligible in ResolveMetadata and ResolveOciDescribe."
worksheet_format: compact
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on: []
read_set:
  - "src/include/oracle_type_registry.hpp:55-101"
  - "src/oracle_type_registry.cpp:225-242"
  - "src/oracle_type_registry.cpp:285-296"
  - "src/oracle_type_registry.cpp:341-360"
files:
  - src/include/oracle_type_registry.hpp
  - src/oracle_type_registry.cpp
tests: []
estimated_loc: 55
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
created_at: 2026-12-11T01:56:26Z
updated_at: 2026-12-11T01:56:26Z
commit: d90772d
sources:
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveWrite
    title: "Oracle datatype mapping and write bind policy"
  - id: adr-002
    resource: repo:.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md
    title: "ADR-002: Decimal text write binding for FLOAT/DOUBLE targeting NUMBER"
tags: [oracle, type-registry, write, pushdown, timestamp]
completed_at: 2026-12-11T16:46:55Z
---

# Enable binary TIMESTAMP write bind types and TIMESTAMP_TZ/LTZ pushdown in OracleTypeRegistry

## Objective & Scope Boundary

Update the central datatype policy in `src/oracle_type_registry.cpp` so downstream write and pushdown tasks share one authoritative decision[^type-reg][^adr-002]. Mark Oracle `TIMESTAMP WITH TIME ZONE` and `TIMESTAMP WITH LOCAL TIME ZONE` as `pushdown_eligible = true` for UTC predicates, and select native `SQLT_TIMESTAMP`, `SQLT_TIMESTAMP_TZ`, and `SQLT_TIMESTAMP_LTZ` write bind types for temporal DuckDB inputs.

Out of scope: modifying `src/storage/oracle_write.cpp` (owned by `t03`) or `src/oracle_pushdown.cpp` (owned by `t02`).

## Bounded Read Manifest

- `"src/include/oracle_type_registry.hpp:55-101"`
- `"src/oracle_type_registry.cpp:225-242"`
- `"src/oracle_type_registry.cpp:285-296"`
- `"src/oracle_type_registry.cpp:341-360"`

## Contracts & Edge Cases

1. Add a helper `IsTemporalWriteInputType(const LogicalType &type)` inside the anonymous `namespace { ... }` in `src/oracle_type_registry.cpp` returning `true` for `LogicalTypeId::DATE`, `LogicalTypeId::TIMESTAMP`, `LogicalTypeId::TIMESTAMP_TZ`, `LogicalTypeId::TIMESTAMP_SEC`, `LogicalTypeId::TIMESTAMP_MS`, and `LogicalTypeId::TIMESTAMP_NS`.
2. In `OracleTypeRegistry::ResolveMetadata`:
   - `IsTimestampTZType(type)`: set `pushdown_eligible = true` (previously `false`), keeping `OracleTypeCategory::TIMESTAMP_TZ` and `LogicalType::TIMESTAMP`.
   - `IsTimestampLTZType(type)`: set `pushdown_eligible = true` (previously `false`), keeping `OracleTypeCategory::TIMESTAMP_LTZ` and `LogicalType::TIMESTAMP`.
3. In `OracleTypeRegistry::ResolveOciDescribe`:
   - `case SQLT_TIMESTAMP_TZ:` and `case SQLT_TIMESTAMP_LTZ:`: set `pushdown_eligible = true` (previously `false`).
4. In `src/include/oracle_type_registry.hpp` and `src/oracle_type_registry.cpp`:
   - Declare and define a decision-based overload `static OracleTypeDecision ResolveWrite(OracleTypeDecision decision, const LogicalType &duckdb_type);` on `OracleTypeRegistry`, and have `ResolveWrite(const OracleTypeMetadata &metadata, const LogicalType &duckdb_type, const OracleSettings &settings)` delegate to `ResolveWrite(ResolveMetadata(metadata, settings), duckdb_type)`. This lets `t03`'s cached `PlanInsert` resolution reuse `OracleColumnMetadata::decision` directly without losing `precision`/`scale`/`type_owner` (preserving `NUMBER(p, 0)` -> `SQLT_INT` binary binding).
   - Inside `ResolveWrite(OracleTypeDecision decision, const LogicalType &duckdb_type)`:
     - Preserve `DATE` + `IsTemporalWriteInputType(duckdb_type)` -> `SQLT_ODT` (handling `DATE`, `TIMESTAMP`, `TIMESTAMP_TZ`, `TIMESTAMP_SEC`, `TIMESTAMP_MS`, and `TIMESTAMP_NS` consistently with `t03`'s `DATE_BINARY` branch).
     - Add branches for temporal DuckDB inputs (`IsTemporalWriteInputType(duckdb_type)`):
       - `decision.category == OracleTypeCategory::TEMPORAL && decision.normalized_type != "DATE"` -> `decision.write_bind_type = SQLT_TIMESTAMP;`.
       - `decision.category == OracleTypeCategory::TIMESTAMP_TZ` -> `decision.write_bind_type = SQLT_TIMESTAMP_TZ;`.
       - `decision.category == OracleTypeCategory::TIMESTAMP_LTZ` -> `decision.write_bind_type = SQLT_TIMESTAMP_LTZ;`.
     - Keep `VARCHAR` inputs targeting `TIMESTAMP` columns on `SQLT_CHR` fallback (handled by `TO_TIMESTAMP` placeholder).
     - Strictly preserve ADR-002: `FLOAT`/`DOUBLE` inputs bind as `SQLT_BDOUBLE` ONLY for `BINARY_FLOAT`/`BINARY_DOUBLE`, and `SQLT_CHR` for `NUMBER`/`FLOAT`[^adr-002].
5. Follow `cpp-code`: own header `"oracle_type_registry.hpp"` first, anonymous `namespace { ... }` for helpers, clean `clang-format` and `clang-tidy`.

## Test Matrix

| Case | Input | Expected Outcome |
| --- | --- | --- |
| `TIMESTAMP` write resolution | Oracle `TIMESTAMP(6)` + DuckDB `TIMESTAMP` | `decision.write_bind_type == SQLT_TIMESTAMP` |
| `TIMESTAMP WITH TIME ZONE` write & pushdown | Oracle `TIMESTAMP(6) WITH TIME ZONE` + DuckDB `TIMESTAMP` | `pushdown_eligible == true`, `write_bind_type == SQLT_TIMESTAMP_TZ` |
| `TIMESTAMP WITH LOCAL TIME ZONE` write & pushdown | Oracle `TIMESTAMP(6) WITH LOCAL TIME ZONE` + DuckDB `TIMESTAMP` | `pushdown_eligible == true`, `write_bind_type == SQLT_TIMESTAMP_LTZ` |
| ADR-002 `DOUBLE` -> `NUMBER` write | Oracle `NUMBER` + DuckDB `DOUBLE` | `write_bind_type == SQLT_CHR` unchanged |
| Offline build, lint & unit suite | `make release && make lint && make test-unit` | Exit `0` without Oracle Instant Client installed |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_type_registry.hpp src/oracle_type_registry.cpp && make lint`
- Build and offline unit tests: `make release && make test-unit`

## Acceptance Criteria

- [ ] `ResolveMetadata` and `ResolveOciDescribe` set `pushdown_eligible = true` for `TIMESTAMP_TZ` and `TIMESTAMP_LTZ`.
- [ ] `OracleTypeRegistry::ResolveWrite` exposes the `ResolveWrite(OracleTypeDecision, const LogicalType &)` overload and selects `SQLT_TIMESTAMP`, `SQLT_TIMESTAMP_TZ`, and `SQLT_TIMESTAMP_LTZ` for temporal DuckDB inputs targeting Oracle timestamp columns while preserving `SQLT_ODT` for `DATE`, `SQLT_INT` for `NUMBER(p, 0)`, and ADR-002 `SQLT_CHR` for `FLOAT`/`DOUBLE` -> `NUMBER`.
- [ ] `make release && make lint && make test-unit` exits `0`.
