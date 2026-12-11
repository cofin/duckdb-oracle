---
type: Task
id: "tests-ci-docs-and-knowledge:t07"
chapter_id: tests-ci-docs-and-knowledge
title: "Sync Oracle OCI Domain, Batch & Gotchas Knowledge Chapters"
description: "Update domains/oracle-oci.md, patterns/oci-batch-operations.md, and gotchas/oracle-oci.md to replace retired SetOracleOutputValue, SQLT_STR, GetOracleSettings path, and OCIStmtPrepare references."
worksheet_format: compact
status: draft
state: completed
priority: P2
verification_strategy: documentation_validation
depends_on: []
read_set:
  - ".agents/bundles/knowledge/domains/oracle-oci.md:1-151"
  - ".agents/bundles/knowledge/patterns/oci-batch-operations.md:1-105"
  - ".agents/bundles/knowledge/gotchas/oracle-oci.md:1-120"
  - "src/include/oracle_type_conversion.hpp:1-25"
  - "src/oracle_type_conversion.cpp:1-90"
  - "src/oracle_scan.cpp::OracleQueryFunction"
files:
  - .agents/bundles/knowledge/domains/oracle-oci.md
  - .agents/bundles/knowledge/patterns/oci-batch-operations.md
  - .agents/bundles/knowledge/gotchas/oracle-oci.md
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
generated:
  by: "agent:bb-planner"
  at: "2026-12-11T02:02:00Z"
created_at: 2026-12-11T02:02:00Z
updated_at: 2026-12-11T02:02:00Z
commit: 304f0bd
sources:
  - id: oci-domain-kb
    resource: "repo:.agents/bundles/knowledge/domains/oracle-oci.md"
    title: "Oracle OCI domain concepts and execution lifecycle knowledge chapter"
  - id: oci-batch-kb
    resource: "repo:.agents/bundles/knowledge/patterns/oci-batch-operations.md"
    title: "OCI batch array fetch and bind knowledge chapter"
  - id: type-conv
    resource: "repo:src/oracle_type_conversion.cpp::PopulateOracleOutputColumn"
    title: "Oracle output conversion module (migrated to PopulateOracleOutputColumn in Chapter 2)"
  - id: oracle-scan
    resource: "repo:src/oracle_scan.cpp::OracleQueryFunction"
    title: "Array fetch and column-batch DuckDB vector population"
tags: [okf, oracle, oci, conversion, knowledge]
completed_at: 2026-12-11T05:28:40Z
---

# Sync Oracle OCI Domain and Batch Operations Knowledge Chapters

## Objective & Scope Boundary

Synchronize `.agents/bundles/knowledge/domains/oracle-oci.md` and `.agents/bundles/knowledge/patterns/oci-batch-operations.md` with Chapter 2's completed scan, metadata, and conversion paths so zero broken `repo:` URIs or stale `SetOracleOutputValue`, `SQLT_STR`, or `OCIStmtPrepare` claims remain in the OKF v0.3 bundle[^oci-domain-kb][^oci-batch-kb][^type-conv][^oracle-scan].

Out of scope: modifying `architecture/oracle-oci-subsystem.md`, `patterns/oci-raii-handles.md`, or `domains/community-extensions.md` (owned by `t05`), or editing `src/` files.

## Bounded Read Manifest

- `.agents/bundles/knowledge/domains/oracle-oci.md:1-151`
- `.agents/bundles/knowledge/patterns/oci-batch-operations.md:1-105`
- `src/include/oracle_type_conversion.hpp:1-31`
- `src/oracle_type_conversion.cpp:1-90`
- `src/oracle_scan.cpp::OracleQueryFunction`

## Contracts & Edge Cases

1. **`.agents/bundles/knowledge/domains/oracle-oci.md`**:
   - Update `sources:` entry `type-conv` from `repo:src/oracle_type_conversion.cpp::SetOracleOutputValue` to `repo:src/oracle_type_conversion.cpp::PopulateOracleOutputColumn`.
   - Update the truth block and Statement Execution Lifecycle diagram to document `PrepareOCIStatement` (`OCIStmtPrepare2` + `OCIStmtRelease`, backed by `OCI_STMT_CACHE`) instead of `OCIHandleAlloc(OCI_HTYPE_STMT)` + `OCIStmtPrepare`.
   - Update the truth block and `External Data Types (SQLT_*)` table from `SQLT_STR` (fetch) to `SQLT_CHR` (exact `return_lens` byte counts, setting `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = 873` for `NCHAR`/`NVARCHAR2`/`NCLOB`). Cite `PopulateOracleOutputColumn`, `ComputeOracleFetchBufferSize` (`64`B scalars, UTF-8-scaled text, `65535`B large/rewritten types), and exact `SQLT_BIN` byte preservation.
   - Refresh `verified[]` (`by: agent:bb-learn`, current UTC timestamp `>= generated.at`, current `HEAD` short SHA).
2. **`.agents/bundles/knowledge/patterns/oci-batch-operations.md`**:
   - Update `sources:` entry `type-conv` from `repo:src/oracle_type_conversion.cpp::SetOracleOutputValue` to `repo:src/oracle_type_conversion.cpp::PopulateOracleOutputColumn`.
   - Update the truth block and Section 1 prose from `SetOracleOutputValue` and `SQLT_STR` to `PopulateOracleOutputColumn` (hoisted `target_type.id()` dispatch, direct `TryDecimalStringCast` into flat `DECIMAL` vectors, exact `RawSlice` preserving trailing `0x00` on `SQLT_BIN`), `SQLT_CHR` + `SQLCS_NCHAR` defines, and 64-row metadata batch fetching in `OracleConnection::QueryWithStringBinds`.
   - Update Section 2 prose/diagram from `SQLT_STR` write binds and `4096`B string floor to `SQLT_CHR` (`+ SQLCS_NCHAR` for national columns) with `64`B initial string/binary write buffer growth up to `65535`B.
   - Keep `output.SetChildCardinality(rows_fetched)`, `FP-OCI-02`, and `OCITransRollback` invariants intact; refresh `verified[]` (`by: agent:bb-learn`, current UTC timestamp `>= generated.at`, current `HEAD` short SHA).
3. **`.agents/bundles/knowledge/gotchas/oracle-oci.md`**:
   - Fix `sources:` URI `repo:src/oracle_settings.cpp::GetOracleSettings` to `repo:src/oracle_connection_resolver.cpp::GetOracleSettings`.
   - Update deadlock prose to reflect zero-RTT `OracleTableEntry::GetScanFunction` (`state->GetVersionInfo()` runs before `OracleInitGlobal` checks out a scan handle) and file-local `OracleBindInternal`, update `SQLT_STR` references to `SQLT_CHR` + `ComputeOracleFetchBufferSize`, and refresh `verified[]`.
4. Keep all truth blocks under 40 lines and write zero standalone `---` body rules or exclamation marks.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| OKF strict validation | `bb validate --okf --strict --workspace . --json` | `"valid": true` and zero `findings` |
| Retired symbol check | Check both files for `SetOracleOutputValue`, `OCIStmtPrepare `, `OCIHandleAlloc(OCI_HTYPE_STMT)`, and `SQLT_STR` | Zero stale matches |
| Prose lint | `bb design check .agents/bundles/knowledge/domains/oracle-oci.md .agents/bundles/knowledge/patterns/oci-batch-operations.md --json` | Zero errors |

## Verification

- OKF bundle validation: `bb validate --okf --strict --workspace . --json`
- Prose lint: `bb design check .agents/bundles/knowledge/domains/oracle-oci.md .agents/bundles/knowledge/patterns/oci-batch-operations.md .agents/bundles/knowledge/gotchas/oracle-oci.md --json`
- Stale symbol check: `python3 -c 'import pathlib, re; pat = re.compile(r"SetOracleOutputValue|OCIStmtPrepare\b|OCIHandleAlloc\(envhp, &stmt|OCIHandleAlloc\(OCI_HTYPE_STMT\)|SQLT_STR|oracle_settings\.cpp::GetOracleSettings"); hits = [f"{p}:{i}" for p in [".agents/bundles/knowledge/domains/oracle-oci.md", ".agents/bundles/knowledge/patterns/oci-batch-operations.md", ".agents/bundles/knowledge/gotchas/oracle-oci.md"] for i, l in enumerate(pathlib.Path(p).read_text().splitlines(), 1) if pat.search(l)]; assert not hits, hits'`

## Acceptance Criteria

- [ ] `domains/oracle-oci.md`, `patterns/oci-batch-operations.md`, and `gotchas/oracle-oci.md` fix retired `SetOracleOutputValue` and stale `GetOracleSettings` URIs and remove stale `SQLT_STR`/`OCIStmtPrepare` claims.
- [ ] Both files accurately describe `OCIStmtPrepare2`/`PrepareOCIStatement`, `SQLT_CHR` + `SQLCS_NCHAR`, `ComputeOracleFetchBufferSize`, `PopulateOracleOutputColumn`, direct `TryDecimalStringCast`, 64-row metadata fetches, and 64B initial write buffer sizing.
- [ ] Both files refresh `verified[]` and pass `bb validate --okf --strict --workspace . --json` and `bb design check` with zero errors.
