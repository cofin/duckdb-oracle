---
type: Task
id: "scan-write-pushdown-and-catalog:t01"
chapter_id: scan-write-pushdown-and-catalog
title: "Propagate NCHAR charset form and unify fetch buffer sizing in OracleTypeRegistry"
description: "Carry SQLCS_NCHAR across OracleTypeMetadata, OracleTypeDecision, and OracleColumnMetadata, preserve NCHAR/NVARCHAR2/NCLOB in ResolveMetadata and ResolveOciDescribe, and implement ComputeOracleFetchBufferSize."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: regression_tdd
depends_on: []
read_set:
  - "src/include/oracle_type_registry.hpp:35-119"
  - "src/oracle_type_registry.cpp:98-123"
  - "src/oracle_type_registry.cpp:168-368"
  - "src/include/oracle_oci_api.hpp:127-163"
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
last_verified_at: null
last_verified_commit: null
verification_evidence: null
created_at: 2026-12-11T01:16:07Z
updated_at: 2026-12-11T01:16:07Z
commit: 015fc9f
sources:
  - id: type-reg-hdr
    resource: repo:src/include/oracle_type_registry.hpp::OracleTypeRegistry
    title: "Oracle datatype metadata and registry declarations"
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveOciDescribe
    title: "Oracle datatype metadata and OCI describe resolution"
  - id: research-audit
    resource: repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md
    title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
tags: [oracle, oci, encoding, type-registry, buffer-sizing]
completed_at: 2026-12-11T04:50:57Z
---

# Propagate NCHAR charset form and unify fetch buffer sizing in OracleTypeRegistry

## Objective & Scope Boundary

Add `charset_form` propagation to `OracleTypeMetadata`, `OracleTypeDecision`, and `OracleColumnMetadata`, persist `data_length` and `char_length` on `OracleColumnMetadata`, distinguish `NCHAR`/`NVARCHAR2`/`OCI NCLOB` during both dictionary metadata and OCI describe resolution, and implement `ComputeOracleFetchBufferSize` as the single sizing policy for all scan and metadata consumers[^type-reg-hdr][^type-reg][^research-audit].

Out of scope: modifying `OracleBindData`, `src/oracle_scan.cpp`, `src/oracle_connection.cpp`, `src/storage/oracle_table_entry.cpp`, or `src/storage/oracle_write.cpp` (those consume the new fields and helper in later tasks).

## Bounded Read Manifest

- `"src/include/oracle_type_registry.hpp:35-119"`
- `"src/oracle_type_registry.cpp:98-123"`
- `"src/oracle_type_registry.cpp:168-368"`
- `"src/include/oracle_oci_api.hpp:127-163"`

## Symbol & Signature Contracts

1. In `src/include/oracle_type_registry.hpp`:
   - Add `ub1 charset_form = SQLCS_IMPLICIT;` to `OracleTypeMetadata`.
   - Add `ub1 charset_form = SQLCS_IMPLICIT;` to `OracleTypeDecision`.
   - Add `idx_t data_length = 0;`, `idx_t char_length = 0;`, and `ub1 charset_form = SQLCS_IMPLICIT;` to `OracleColumnMetadata`.
   - Declare in `namespace duckdb`:
     ```cpp
     ub4 ComputeOracleFetchBufferSize(OracleTypeCategory category, bool requires_query_rewrite, idx_t data_length,
                                      idx_t char_length);
     ```
2. In `src/oracle_type_registry.cpp`:
   - Include `"duckdb/common/limits.hpp"` for `NumericLimits<ub2>::Maximum()`.
   - Keep file-private helpers in `namespace { ... }` (omit redundant `static` on anonymous-namespace functions touched by this change per `cpp-code`).
   - Add helper `IsNationalCharType(const string &type)` returning `true` for `"NCHAR"`, `"NVARCHAR2"`, `"NCLOB"`, `"NATIONAL CHAR"`, `"NATIONAL CHARACTER"`, `"NATIONAL CHAR VARYING"`, and `"NATIONAL CHARACTER VARYING"`. Extend `IsCharType` to also match `"NATIONAL CHAR VARYING"` and `"NATIONAL CHARACTER VARYING"`.
   - In `OracleTypeRegistry::ResolveMetadata`:
     - For `"CLOB"` / `"NCLOB"`: set `decision.charset_form = (type == "NCLOB" || metadata.charset_form == SQLCS_NCHAR) ? SQLCS_NCHAR : SQLCS_IMPLICIT;`.
     - For `IsCharType(type)`: keep `pushdown_eligible` false for fixed-width `CHAR`/`NCHAR`/`NATIONAL CHAR`/`NATIONAL CHARACTER`/`CHARACTER` and true for variable-length types (`VARCHAR2`/`NVARCHAR2`/`VARCHAR`/`NATIONAL CHAR VARYING`/`NATIONAL CHARACTER VARYING`); normalize `"NATIONAL CHAR VARYING"` and `"NATIONAL CHARACTER VARYING"` to `"NVARCHAR2"` so pushdown predicates and `LIKE` checks handle them identically to `NVARCHAR2`; set `decision.charset_form = (IsNationalCharType(type) || metadata.charset_form == SQLCS_NCHAR) ? SQLCS_NCHAR : SQLCS_IMPLICIT;`.
   - In `OracleTypeRegistry::ResolveOciDescribe`:
     - Compute `const bool is_nchar = (metadata.charset_form == SQLCS_NCHAR);` and `const ub1 csform = is_nchar ? SQLCS_NCHAR : SQLCS_IMPLICIT;`.
     - `case SQLT_AFC`: return `Supported(OracleTypeCategory::STANDARD, is_nchar ? "NCHAR" : "CHAR", LogicalType::VARCHAR, false, false)` with `decision.charset_form = csform`.
     - `case SQLT_CHR` / `SQLT_VCS` / `SQLT_AVC`: return `Supported(OracleTypeCategory::STANDARD, is_nchar ? "NVARCHAR2" : "VARCHAR2", LogicalType::VARCHAR, false, true)` with `decision.charset_form = csform`.
     - `case SQLT_CLOB`: return `Supported(OracleTypeCategory::LOB_CLOB, is_nchar ? "OCI NCLOB" : "OCI CLOB", LogicalType::VARCHAR, false, false)` with `decision.charset_form = csform`.
   - In `OracleTypeRegistry::ResolveWrite`: preserve `decision.charset_form` computed by `ResolveMetadata(metadata, settings)` when choosing `decision.write_bind_type`.
   - Implement `ComputeOracleFetchBufferSize`:
     - Constants: `MAX_FETCH_BYTES = NumericLimits<ub2>::Maximum()` (`65535`), `SCALAR_FLOOR_BYTES = 64`, `DEFAULT_STRING_FALLBACK_BYTES = 4000`.
     - If `requires_query_rewrite || IsLargeOracleCategory(category)`: return `65535`.
     - For `NUMERIC`, `FLOATING`, `TEMPORAL`, `TIMESTAMP_TZ`, `TIMESTAMP_LTZ`, `INTERVAL`: return `64`.
     - For `RAW`, `ROW_ID`: return `MinValue<idx_t>(MaxValue<idx_t>(data_length, 64), 65535)` cast to `ub4`.
     - For `STANDARD`: compute overflow-safe `scale4(v) = (v >= (65535 / 4) + 1) ? 65535 : (v * 4)`. Set `raw = (char_length > 0) ? MaxValue<idx_t>(scale4(char_length), data_length) : ((data_length > 0) ? scale4(data_length) : 4000)`. Clamp `raw` to `[64, 65535]` and return as `ub4`.
     - For any remaining category: return `MinValue<idx_t>(MaxValue<idx_t>(data_length, 4000), 65535)` cast to `ub4`.

## Edge Cases & Error Semantics

- `VARCHAR2(1000 CHAR)` (`char_length = 1000, data_length = 4000`) returns `4000`, which accommodates 1000 4-byte UTF-8 characters under `SQLT_CHR` without NUL overflow.
- `VARCHAR2(10 CHAR)` (`char_length = 10, data_length = 40`) floors to `64` bytes instead of `4000` bytes.
- `VARCHAR2(32767 CHAR)` extended strings cap at `65535` bytes without `idx_t` overflow (`FP-OCI-02`).
- `NUMBER`, `BINARY_FLOAT`, `BINARY_DOUBLE`, `DATE`, `TIMESTAMP(9) WITH TIME ZONE`, and `INTERVAL` return `64` bytes, leaving `> 20` bytes of headroom for max-width Oracle textual representations.
- Unconstrained `NUMBER` continues mapping to `settings.number_as` (`FP-OCI-01`).
- Unset `metadata.charset_form` defaults to `SQLCS_IMPLICIT` (`1`) so existing callers compile unchanged until later tasks wire `OCI_ATTR_CHARSET_FORM`.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Offline build & symbol hygiene | `make release && make lint` | Zero warnings, `clang-format` and `clang-tidy` exit `0`, zero OCI SDK dependency |
| Offline unit surface | `make test-unit` | All 17 unit `.test` files pass without Instant Client installed |
| National describe mapping | `SQLT_CHR` with `charset_form = SQLCS_NCHAR` | `normalized_type == "NVARCHAR2"`, `charset_form == SQLCS_NCHAR`, `pushdown_eligible == true` |
| Compact scalar vs large sizing | `NUMERIC` vs `LOB_CLOB` / `requires_query_rewrite = true` | `64` bytes for `NUMERIC`, `65535` bytes for large or rewritten columns |
| End-to-end live encoding validation | Covered in Chapter 3 integration suite | Verified via Polish diacritics, 4-byte emoji, and `NCHAR`/`NVARCHAR2`/`NCLOB` round-trips |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_type_registry.hpp src/oracle_type_registry.cpp && make lint`
- Build and offline unit checks: `make release && make test-unit`

## Acceptance Criteria

- [ ] Maps to R6 and R7: `charset_form` propagates through `OracleTypeMetadata`, `OracleTypeDecision`, and `OracleColumnMetadata`.
- [ ] `ResolveMetadata` and `ResolveOciDescribe` preserve `NCHAR`, `NVARCHAR2`, and `NCLOB`/`OCI NCLOB` with `SQLCS_NCHAR`.
- [ ] `ComputeOracleFetchBufferSize` returns exact bounded byte sizes (`64` for scalars, `MaxValue(char_length * 4, data_length)` clamped to `[64, 65535]` for `STANDARD`, `65535` for large/rewritten categories).
- [ ] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Verified offline build and unit tests with `CCACHE_DISABLE=1 make release && make test-unit` (`17 passed, 0 skipped`, `CCACHE_DISABLE=1` required in sandbox where `~/.cache/ccache` is read-only).
- `make lint` failed offline in `duckdb` `format_venv` (`pip` cannot install `black==24.*` under the offline proxy); verified formatting and static analysis directly via `clang-format --dry-run --Werror src/include/oracle_type_registry.hpp src/oracle_type_registry.cpp` (exit `0`) and `CCACHE_DISABLE=1 make tidy-check` (exit `0`, 16/16 files clean).
- End-to-end live Oracle NCHAR/NVARCHAR2/NCLOB and buffer sizing validation awaits downstream consumer wiring in Chapter 2 and the Chapter 3 live integration suite.
