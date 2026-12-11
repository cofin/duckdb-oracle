---
type: Task
id: "tests-ci-docs-and-knowledge:t05"
chapter_id: tests-ci-docs-and-knowledge
title: "Sync OCI Subsystem, RAII Statement & Community Extension Knowledge"
description: "Update oracle-oci-subsystem.md, oci-raii-handles.md, and community-extensions.md to reflect EnsureOCILoaded, OCIEnvNlsCreate(873, 873), OCI_STMT_CACHE + PrepareOCIStatement, checkout attr sync, 30s idle OCIPing, and 23 OCI symbols."
status: draft
worksheet_format: compact
state: completed
priority: P2
verification_strategy: documentation_validation
depends_on: []
read_set:
  - ".agents/bundles/knowledge/architecture/oracle-oci-subsystem.md:1-122"
  - ".agents/bundles/knowledge/patterns/oci-raii-handles.md:1-109"
  - ".agents/bundles/knowledge/domains/community-extensions.md:1-35"
  - ".agents/bundles/knowledge/domains/community-extensions.md:96-122"
  - "src/oracle_oci_api.cpp::EnsureOCILoaded"
  - "src/oracle_connection_manager.cpp::OracleContext::~OracleContext"
  - "src/include/oracle_oci_api.hpp:164-199"
  - "src/include/oracle_utils.hpp:40-77"
files:
  - .agents/bundles/knowledge/architecture/oracle-oci-subsystem.md
  - .agents/bundles/knowledge/patterns/oci-raii-handles.md
  - .agents/bundles/knowledge/domains/community-extensions.md
tests: []
estimated_loc: 125
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
generated:
  by: "agent:bb-planner"
  at: "2026-12-11T01:16:07Z"
created_at: "2026-12-11T01:16:07Z"
commit: 304f0bd
tags: [okf, oracle, oci, raii, knowledge]
sources:
  - id: oci-subsys-kb
    resource: "repo:.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md"
    title: "Oracle OCI subsystem architecture knowledge chapter"
  - id: oci-raii-kb
    resource: "repo:.agents/bundles/knowledge/patterns/oci-raii-handles.md"
    title: "OCI RAII handle and statement management knowledge chapter"
  - id: comm-ext-kb
    resource: "repo:.agents/bundles/knowledge/domains/community-extensions.md"
    title: "DuckDB community extensions packaging knowledge chapter"
  - id: oci-api-cpp
    resource: "repo:src/oracle_oci_api.cpp::EnsureOCILoaded"
    title: "Lazy runtime OCI symbol loader"
  - id: conn-mgr-cpp
    resource: "repo:src/oracle_connection_manager.cpp::OracleContext::~OracleContext"
    title: "OCI handle teardown and connection pool implementation"
completed_at: 2026-12-11T05:23:46Z
---

# Sync OCI Subsystem, RAII Statement & Community Extension Knowledge

## Objective & Scope Boundary

Synchronize the three OCI architecture, RAII pattern, and community-extension OKF chapters with the final Chapter 1 and Chapter 2 implementation while preserving OKF `v0.3` schema validity, zero-SDK lazy loading, and `FP-OCI-01`..`FP-OCI-05` invariants[^oci-subsys-kb][^oci-raii-kb][^comm-ext-kb].

## Bounded Read Manifest

- `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md:1-122`
- `.agents/bundles/knowledge/patterns/oci-raii-handles.md:1-109`
- `.agents/bundles/knowledge/domains/community-extensions.md:1-35`
- `.agents/bundles/knowledge/domains/community-extensions.md:96-122`
- `src/oracle_oci_api.cpp::EnsureOCILoaded`
- `src/oracle_connection_manager.cpp::OracleContext::~OracleContext`
- `src/include/oracle_oci_api.hpp:164-199`
- `src/include/oracle_utils.hpp:40-77`

## Contracts & Edge Cases

1. **`.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md`**:
   - Fix `sources:` URIs:
     - `repo:src/oracle_oci_api.cpp::EnsureOCILoaded` (replaces dead `OCIInitClient`)[^oci-api-cpp].
     - `repo:src/oracle_connection_manager.cpp::OracleContext::~OracleContext` (replaces wrong file `src/oracle_connection.cpp`)[^conn-mgr-cpp].
   - Update factual claims across truth block, ASCII diagram, and body:
     - OCI symbol count: `23` lazily resolved OCI C ABI functions (verify exact count in `src/oracle_oci_api.cpp::OCIFunctionTable` after Chapters 1 and 2: `OCIEnvNlsCreate`, `OCIStmtPrepare2`, `OCIStmtRelease` added; `OCIEnvCreate`, `OCIStmtPrepare` retired).
     - `OCIEnv` creation: `OCIEnvNlsCreate(..., OCI_THREADED | OCI_OBJECT | OCI_NCHAR_LITERAL_REPLACE_ON, ..., 873, 873)` (`AL32UTF8` for both `charset` and `ncharset`).
     - `OCISessionBegin` passes `OCI_STMT_CACHE`; session initialization runs `ALTER SESSION SET TIME_ZONE = '+00:00' NLS_DATE_FORMAT = 'YYYY-MM-DD HH24:MI:SS' NLS_TIMESTAMP_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FF' NLS_TIMESTAMP_TZ_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FFTZH:TZM' NLS_NUMERIC_CHARACTERS = '.,' NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` (no space before `TZH:TZM`) prepared with `OCI_STRLS_CACHE_DELETE`.
     - Statement handles use `PrepareOCIStatement` (`OCIStmtPrepare2` + `OCIStmtRelease`, never `OCIHandleFree`), with `OCI_STRLS_CACHE_DELETE` on one-off `ALTER SESSION` and `oracle_execute` DDL.
     - `OraclePoolKey` hashes normalized `connection_string` and `wallet_path` (not settings); `Acquire()` checks zero-RTT `OCI_ATTR_SERVER_STATUS == OCI_SERVER_NORMAL`, runs `OCIPing` only after 30 seconds idle (`last_used`), and syncs `OCI_ATTR_CALL_TIMEOUT` (including `0`) and `OCI_ATTR_STMTCACHESIZE` against `ctx->applied_*` on checkout; `pool->stale` is `std::atomic<bool>`.
     - Library search order lists only the 3 steps implemented in `EnsureOCILoaded` (`OCI_LIB_DIR`, `ORACLE_HOME`, system loader paths; remove "and standard install locations").
   - Refresh `verified[]` (`agent:bb-learn`, UTC `at >= generated.at`, current `HEAD` short SHA).
2. **`.agents/bundles/knowledge/patterns/oci-raii-handles.md`**:
   - Fix `sources:` URI `repo:src/oracle_connection_manager.cpp::OracleContext::~OracleContext` (replaces wrong file `src/oracle_connection.cpp`).
   - Update truth block, helper code block, and pipeline lifecycle prose from retired `AllocateOCIStatement`/`AllocateSharedOCIStatement`/`OCIStmtPrepare`/`OCIHandleFree(stmt, OCI_HTYPE_STMT)` to `OCIStmtReleaseDeleter`, `OCIStmtPtr`, and `PrepareOCIStatement` (`OCIStmtPrepare2` + `OCIStmtRelease`), noting that `OCIStmtPtr` members must be declared after `conn_handle`/`connection` so `OCIStmtRelease` runs while `errhp` and `svchp` are still live. Update the Bind Phase bullet (line 105) to note attached tables build `OracleBindData` directly in `OracleTableEntry::GetScanFunction` with zero `OCI_DESCRIBE_ONLY` round-trip while ad-hoc `oracle_scan`/`oracle_query` bind via file-local `OracleBindInternal` in `src/oracle_scan.cpp`.
   - Keep `OCIHandleFreeDeleter` / `OCIDescriptorFreeDeleter` and `std::shared_ptr<OCIEnv> env_owner` first-member invariants intact; refresh `verified[]`.
3. **`.agents/bundles/knowledge/domains/community-extensions.md`**:
   - Replace the dead `OCIInitClient` source URI (line 24) and prose mention `OCIInitClient()` (line 108) with `repo:src/oracle_oci_api.cpp::EnsureOCILoaded` and `EnsureOCILoaded`.
   - Refresh `verified[]` (`agent:bb-learn`, UTC `at >= generated.at`, current `HEAD` short SHA).
4. **OKF & Suppression Hygiene**:
   - Keep every truth block under 40 lines, zero standalone `---` body rules, and zero changes to `.agents/skills/review-oracle-oci/references/false-positive-suppressions.md` (`FP-OCI-01`..`FP-OCI-05` stay intact).

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| OKF strict validation | `bb validate --okf --strict --workspace . --json` | `"valid": true` and zero `findings` |
| Retired OCI doc symbol check | Inspect the 3 edited chapters for `OCIInitClient`, `OCIEnvCreate`, `AllocateOCIStatement`, `OCIStmtPrepare `, `standard install locations` | Zero stale matches |
| OCI symbol count match | Compare symbol count in `oracle-oci-subsystem.md` against `OCIFunctionTable` entries in `src/oracle_oci_api.cpp` | Exact numeric match (`23`) |
| Prose lint | `bb design check` on the 3 edited chapters | Zero errors |

## Verification

- OKF bundle validation: `bb validate --okf --strict --workspace . --json`
- Prose lint: `bb design check .agents/bundles/knowledge/architecture/oracle-oci-subsystem.md .agents/bundles/knowledge/patterns/oci-raii-handles.md .agents/bundles/knowledge/domains/community-extensions.md --json`
- Stale symbol grep: `python3 -c 'import pathlib, re; pat = re.compile(r"OCIInitClient|OCIEnvCreate|AllocateOCIStatement|AllocateSharedOCIStatement|OCIStmtPrepare\b|TableFilterSet|standard install locations|oracle_connection\.cpp::OracleContext"); hits = [f"{p}:{i}" for p in [".agents/bundles/knowledge/architecture/oracle-oci-subsystem.md", ".agents/bundles/knowledge/patterns/oci-raii-handles.md", ".agents/bundles/knowledge/domains/community-extensions.md"] for i, l in enumerate(pathlib.Path(p).read_text().splitlines(), 1) if pat.search(l)]; assert not hits, hits'`

## Acceptance Criteria

- [ ] `architecture/oracle-oci-subsystem.md` reflects `EnsureOCILoaded`, `OracleContext::~OracleContext` in `src/oracle_connection_manager.cpp`, exact OCI symbol count, `OCIEnvNlsCreate(873, 873)`, `OCI_STMT_CACHE` + `PrepareOCIStatement`, `TIME_ZONE = '+00:00'` + `NLS_SORT = 'BINARY'`, atomic `pool->stale`, checkout attr sync, 30s idle `OCIPing`, and 3-step library search order.
- [ ] `patterns/oci-raii-handles.md` documents `OCIStmtReleaseDeleter`, `OCIStmtPtr`, and `PrepareOCIStatement` (`OCIStmtPrepare2` + `OCIStmtRelease`) and fixes the `OracleContext` file path.
- [ ] `domains/community-extensions.md` updates `OCIInitClient` to `EnsureOCILoaded` and refreshes `verified[]`.
- [ ] `bb validate --okf --strict --workspace . --json` passes with zero errors and `FP-OCI-01`..`FP-OCI-05` stay intact.
