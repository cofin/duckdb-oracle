---
type: Task
id: "backport-and-release-v156:t03"
chapter_id: backport-and-release-v156
title: "Backport NCHAR charset_form metadata and ComputeOracleFetchBufferSize to v1.5.6"
description: "Add ub1 charset_form propagation and column sizing fields to OracleTypeMetadata, OracleTypeDecision, and OracleColumnMetadata, and implement ComputeOracleFetchBufferSize in C++11 on feat/duckdb-v1.5.6."
worksheet_format: compact
status: draft
state: pending
priority: P1
verification_strategy: characterization
depends_on:
  - "backport-and-release-v156:t01"
read_set:
  - "src/include/oracle_type_registry.hpp:1-119"
  - "src/oracle_type_registry.cpp:1-368"
files:
  - src/include/oracle_type_registry.hpp
  - src/oracle_type_registry.cpp
tests: []
estimated_loc: 115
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
tags: [backport, cpp11, nchar, type-registry, buffers]
sources:
  - id: type-reg-hdr
    resource: "repo:src/include/oracle_type_registry.hpp::OracleTypeRegistry"
    title: "Oracle datatype metadata and column metadata header"
  - id: type-reg
    resource: "repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveOciDescribe"
    title: "Oracle datatype metadata and OCI describe registry"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Main branch NCHAR charset_form and fetch buffer sizing contracts"
---

# Backport NCHAR charset_form metadata and ComputeOracleFetchBufferSize to v1.5.6

## Objective & Scope Boundary

Propagate `ub1 charset_form = SQLCS_IMPLICIT` across `OracleTypeMetadata`, `OracleTypeDecision`, and `OracleColumnMetadata`, persist `data_length`, `char_length`, and `charset_form` on `OracleColumnMetadata` for zero-RTT attached table binding, and add `ComputeOracleFetchBufferSize` on `feat/duckdb-v1.5.6`[^type-reg-hdr][^type-reg][^encoding-spec]. Do not edit scan, write, or catalog files (`t06`..`t08`).

## Bounded Read Manifest

- `src/include/oracle_type_registry.hpp:1-119`
- `src/oracle_type_registry.cpp:1-368`

## Contracts & Edge Cases

1. **`src/include/oracle_type_registry.hpp` (C++11)**:
   - Add `ub1 charset_form = SQLCS_IMPLICIT;` to `OracleTypeMetadata` and `OracleTypeDecision`.
   - Add `idx_t data_length = 0;`, `idx_t char_length = 0;`, and `ub1 charset_form = SQLCS_IMPLICIT;` to `OracleColumnMetadata`.
   - Declare `ub4 ComputeOracleFetchBufferSize(OracleTypeCategory category, bool requires_query_rewrite, idx_t data_length, idx_t char_length);`.
2. **`src/oracle_type_registry.cpp` (C++11)**:
   - Set `decision.charset_form = SQLCS_NCHAR` when `metadata.charset_form == SQLCS_NCHAR` or normalized Oracle type is `NCHAR`, `NVARCHAR2`, or `NCLOB` across `ResolveMetadata`, `ResolveOciDescribe`, and `ResolveWrite`.
   - Preserve normalized `NCHAR`/`NVARCHAR2`/`NCLOB` type names in `ResolveOciDescribe` when `metadata.charset_form == SQLCS_NCHAR` so pushdown and write paths distinguish national character columns.
   - Implement `ComputeOracleFetchBufferSize` clamped to `<= 65535` (`FP-OCI-02`): `65535` for large/rewritten categories (`JSON`, `VECTOR`, `SPATIAL`, `XML`, `LOB_CLOB`, `LOB_BLOB`, `LONG_TEXT`, `LONG_RAW`), `64` for scalar non-strings (`NUMERIC`, `FLOATING`, `TEMPORAL`, `TIMESTAMP_TZ`, `TIMESTAMP_LTZ`, `INTERVAL`, `BOOLEAN`), `MaxValue<idx_t>(data_length, 64)` for `RAW`/`ROW_ID`, and `MaxValue<idx_t>(char_length * 4, data_length)` (or `data_length * 4` when `char_length == 0`, fallback `4000`, floor `64`) for `STANDARD` text.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Scalar column buffer floor | `NUMERIC` or `TEMPORAL` | `64` bytes (replaces `4000`B floor) |
| `VARCHAR2(1000 CHAR)` buffer size | `STANDARD`, `char_length = 1000`, `data_length = 4000` | `4000` bytes (fits 1000 4-byte UTF-8 chars under `SQLT_CHR`) |
| `NVARCHAR2` describe resolution | `SQLT_CHR`, `charset_form = SQLCS_NCHAR` | `decision.charset_form == SQLCS_NCHAR`, `normalized_type == "NVARCHAR2"` |
| Large / rewritten columns | `LOB_CLOB`, `JSON`, `VECTOR`, `requires_query_rewrite = true` | `65535` bytes |

## Verification

```bash
make release
make lint
make test-unit
```

## Acceptance Criteria

- [ ] `OracleTypeMetadata`, `OracleTypeDecision`, and `OracleColumnMetadata` carry `charset_form` and column sizing metadata in C++11.
- [ ] `ResolveMetadata`, `ResolveOciDescribe`, and `ResolveWrite` preserve `SQLCS_NCHAR` for `NCHAR`/`NVARCHAR2`/`NCLOB`.
- [ ] `ComputeOracleFetchBufferSize` returns compact scalar floors (`64`B), 4x UTF-8 text sizes, and `65535`B bounded large-object caps, and `make release && make lint && make test-unit` exits `0`.
