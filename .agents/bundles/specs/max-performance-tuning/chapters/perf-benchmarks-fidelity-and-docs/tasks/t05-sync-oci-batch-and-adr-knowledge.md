---
type: Task
id: "perf-benchmarks-fidelity-and-docs:t05"
chapter_id: perf-benchmarks-fidelity-and-docs
title: "OKF Knowledge Sync: OCI Subsystem, Batch Operations, Domain & ADRs"
description: "Synchronize oracle-oci-subsystem.md, oci-batch-operations.md, domains/oracle-oci.md, adr-001, and adr-002 with live post-Chapter-1/2 OCI C ABI symbols (29), zero-RTT read release, binary scan defines, async prefetch/write, atomic stats, and valid repo: URIs."
status: draft
worksheet_format: compact
state: completed
priority: P1
verification_strategy: documentation_validation
depends_on: []
read_set:
  - ".agents/bundles/knowledge/architecture/oracle-oci-subsystem.md:1-122"
  - ".agents/bundles/knowledge/patterns/oci-batch-operations.md:1-105"
  - ".agents/bundles/knowledge/domains/oracle-oci.md:1-140"
  - ".agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md:1-59"
  - ".agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md:1-75"
  - "src/oracle_oci_api.cpp::EnsureOCILoaded"
  - "src/oracle_connection_manager.cpp::OracleContext::~OracleContext"
  - "src/oracle_scan.cpp::OracleInitGlobal"
  - "src/oracle_type_conversion.cpp:1-250"
files:
  - .agents/bundles/knowledge/architecture/oracle-oci-subsystem.md
  - .agents/bundles/knowledge/patterns/oci-batch-operations.md
  - .agents/bundles/knowledge/domains/oracle-oci.md
  - .agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md
  - .agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md
tests: []
estimated_loc: 180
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
  at: "2026-12-11T01:58:00Z"
created_at: "2026-12-11T01:58:00Z"
commit: f2d9284
tags: [okf, knowledge, oracle, oci, adr]
sources:
  - id: oci-arch
    resource: "repo:.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md"
    title: "OKF Oracle OCI subsystem architecture knowledge"
  - id: oci-batch
    resource: "repo:.agents/bundles/knowledge/patterns/oci-batch-operations.md"
    title: "OKF OCI batch fetch and bind pattern knowledge"
  - id: oci-domain
    resource: "repo:.agents/bundles/knowledge/domains/oracle-oci.md"
    title: "OKF Oracle OCI domain reference"
  - id: adr-001
    resource: "repo:.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md"
    title: "ADR-001: In-tree OCI C ABI declarations and lazy runtime dynamic loading"
  - id: adr-002
    resource: "repo:.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md"
    title: "ADR-002: Configurable unconstrained NUMBER mapping and decimal text write binding"
  - id: oci-api-cpp
    resource: "repo:src/oracle_oci_api.cpp::EnsureOCILoaded"
    title: "Lazy runtime OCI symbol resolver"
  - id: conn-mgr
    resource: "repo:src/oracle_connection_manager.cpp::OracleContext::~OracleContext"
    title: "OCI context teardown and pool lifecycle"
completed_at: 2026-12-11T17:53:59Z
---

# OKF Knowledge Sync: OCI Subsystem, Batch Operations, Domain & ADRs

## Objective & Scope Boundary

Bring the five OCI-layer OKF `v0.3` knowledge documents (`oracle-oci-subsystem.md`, `oci-batch-operations.md`, `domains/oracle-oci.md`, `adr-001`, and `adr-002`) into alignment with live post-Chapter-1 and post-Chapter-2 `src/` code[^oci-arch][^oci-batch][^oci-domain][^adr-001][^adr-002][^oci-api-cpp][^conn-mgr]. Preserve ADR-001 lazy loading, ADR-002 decimal write rules, RAII teardown ordering, and OKF `v0.3` schema validation. Do not edit C++ source files or other knowledge documents.

## Bounded Read Manifest

- `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md:1-122`
- `.agents/bundles/knowledge/patterns/oci-batch-operations.md:1-105`
- `.agents/bundles/knowledge/domains/oracle-oci.md:1-140`
- `.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md:1-59`
- `.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md:1-75`
- `src/oracle_oci_api.cpp::EnsureOCILoaded`
- `src/oracle_connection_manager.cpp::OracleContext::~OracleContext`
- `src/oracle_scan.cpp::OracleInitGlobal`
- `src/oracle_type_conversion.cpp:1-250`

## Contracts & Edge Cases

1. **`.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md`**:
   - Ensure `sources:` uses live verified URIs (`repo:src/oracle_oci_api.cpp::EnsureOCILoaded`, `repo:src/oracle_connection_manager.cpp::OracleConnectionManager::Acquire`, `repo:src/oracle_connection_manager.cpp::OracleContext::~OracleContext`, and `repo:src/include/oracle_utils.hpp::OCIDescriptorPtr` or `OCIDateTimeArray`), with zero stale `OCIInitClient` or `src/oracle_connection.cpp::OracleContext::~OracleContext` URIs.
   - Update the truth block (`<= 40` lines) and body to document:
     - `29` lazily resolved OCI C ABI functions (including `OCIEnvNlsCreate`, `OCIStmtPrepare2`, `OCIStmtRelease`, `OCIArrayDescriptorAlloc`, `OCIArrayDescriptorFree`, `OCIDateTimeGetDate`, `OCIDateTimeGetTime`, `OCIDateTimeGetTimeZoneOffset`, and `OCIDateTimeConstruct`) and 3-step library search order (`OCI_LIB_DIR`, `ORACLE_HOME/lib` + `ORACLE_HOME`, system loader paths).
     - Zero-RTT read-only connection release in `~OracleConnectionHandle()`: `OracleConnectionHandle::transaction_dirty` (`MarkTransactionDirty()` / `ClearTransactionDirty()`) paired with local zero-RTT `OCIAttrGet(ctx->authp, OCI_HTYPE_SESSION, &tx_in_progress, &val_len, OCI_ATTR_TRANSACTION_IN_PROGRESS, ctx->errhp)` (`484`, 4-byte `ub4`, never 1-byte `bool`), falling back to `OCITransRollback` when dirty, active, or on error.
     - `OCIDateTimeArray` RAII descriptor arrays (`OCI_DTYPE_TIMESTAMP = 68`, `OCI_DTYPE_TIMESTAMP_TZ = 69`, `OCI_DTYPE_TIMESTAMP_LTZ = 70`), `OCIArrayDescriptorFree` `IsOCILoaded() == false` destructor guard, dedicated worker `OCIHandlePtr<OCIError>` handles for async prefetch/write threads, and thread-join-first teardown order before `stmt`, descriptor arrays, and `conn_handle`.
     - Lock-free `std::atomic<idx_t>` numeric counters in `oracle_debug_stats` (mutex limited to `last_query`).
   - Update `verified:` with `by: agent:bb-learn`, current UTC timestamp `>= generated.at`, and live HEAD commit SHA.
2. **`.agents/bundles/knowledge/patterns/oci-batch-operations.md`**:
   - Update the truth block (`<= 40` lines), diagrams, and prose to document:
     - Native binary scan defines (`BIGINT` -> `SQLT_INT` 8B, `FLOAT` -> `SQLT_BFLOAT` 4B, `DOUBLE` -> `SQLT_BDOUBLE` 8B, `DATE` -> `SQLT_DAT` 7B, `DECIMAL` -> `SQLT_NUM` 21B pure-C++ base-100 direct decode into `int16_t`/`int32_t`/`int64_t`/`hugeint_t`, `TIMESTAMP`/`TZ`/`LTZ` -> pre-allocated `OCIDateTimeArray`, `BLOB`/`RAW` -> `SQLT_BIN`, text/`JSON`/`VECTOR`/`GEOMETRY`/`oracle_number_as = 'VARCHAR'` -> compact `SQLT_CHR` with `SQLCS_NCHAR` when applicable).
     - Branchless OR-reduction indicator scan (`ind_mask |= inds[r]`) enabling single `std::memcpy` for `BIGINT`/`FLOAT`/`DOUBLE` and direct `ListVector::Reserve` child buffer writes for `VECTOR`, preserving `output.SetChildCardinality(rows_fetched)`.
     - Direct execute-and-fetch (`OCIStmtExecute(..., iters = fetch_size, ...)` with initial batch recorded in `OracleDebugRecordFetch`) and double-buffered async prefetch thread (`OCI_THREADED`) activating after `full_batches >= 2`.
     - 256-row metadata batch fetch in `OracleConnection::QueryWithStringBinds()` matching `OCI_ATTR_PREFETCH_ROWS = 256`.
     - Updated array bind write summary: geometric `64B..65535B` buffers with selective column rebind, pre-allocated `OCIDateTimeArray` binary `TIMESTAMP`/`TZ`/`LTZ` binds, cross-chunk accumulation up to `max_batch_size`, final-batch `OCI_COMMIT_ON_SUCCESS` fusion, and async multi-batch execution (`write_batches >= 2`).
   - Verify all `sources:` URIs resolve to live symbols and update `verified:`.
3. **`.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md`**:
   - Replace the dead `OCIInitClient` source URI in `sources:` with `repo:src/oracle_oci_api.cpp::EnsureOCILoaded` and replace `ResolveSymbols` / `OCIEnvCreate` references with `ResolveOCISymbol` / `OCIEnvNlsCreate`.
   - Update the in-tree OCI function count from `22` to `29`, enumerating the 6 `OCIArrayDescriptor*`/`OCIDateTime*` functions alongside `OCIEnvNlsCreate`, `OCIStmtPrepare2`, and `OCIStmtRelease`, and adding `OCIDateTime` to the C ABI type alias list.
   - Update DuckDB and extension versions to DuckDB `v2.0.1` (`main`, `v0.3.3`) while keeping the `${CMAKE_DL_LIBS}`-only linkage invariant intact.
   - Update `verified:` with `agent:bb-learn`, current UTC timestamp, and live HEAD commit SHA.
4. **`.agents/bundles/knowledge/domains/oracle-oci.md`**:
   - Update the fetch datatype table from text-only `SQLT_CHR` to native binary defines (`SQLT_INT`, `SQLT_BFLOAT`, `SQLT_BDOUBLE`, `SQLT_DAT`, `SQLT_NUM`, `OCIDateTimeArray`), update `OCI_COMMIT_ON_SUCCESS` scope to cover both `oracle_execute` and final-batch `OracleWriteFinalize` commit fusion, and refresh `sources:` and `verified:`.
5. **`.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md`**:
   - Update read-path references to reflect native 21-byte `SQLT_NUM` binary decoding for `DECIMAL` columns alongside `SQLT_CHR` preservation for `oracle_number_as = 'VARCHAR'` while keeping the write-path ADR-002 shortest decimal text `SQLT_CHR` (`duckdb_fmt::format`) decision for `FLOAT`/`DOUBLE` -> `NUMBER` intact, and refresh `sources:` and `verified:`.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| OKF `v0.3` strict bundle validation | `bb validate --okf --strict --workspace . --json` | `"valid": true`, zero broken `repo:` URIs, zero `BUNDLE_*` errors |
| Knowledge prose & link lint | `bb design check .agents/bundles/knowledge` | Zero findings, zero retired vocabulary words, zero standalone `---` rules |
| Symbol & count parity against live `src/` | Count `ResolveOCISymbol` calls in `src/oracle_oci_api.cpp` | Matches `29` documented in `oracle-oci-subsystem.md` and `adr-001-in-tree-oci-c-abi-lazy-loading.md` |

## Verification

- Symbol count parity check: `grep -c 'ResolveOCISymbol<' src/oracle_oci_api.cpp`
- OKF strict validation: `bb validate --okf --strict --workspace . --json`
- Knowledge prose check: `bb design check .agents/bundles/knowledge`

## Acceptance Criteria

- [ ] `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md`, `.agents/bundles/knowledge/patterns/oci-batch-operations.md`, `.agents/bundles/knowledge/domains/oracle-oci.md`, `.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md`, and `.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md` accurately reflect all Chapter 1 and Chapter 2 OCI changes with live `repo:` URIs and refreshed `verified[]`.
- [ ] Zero stale `OCIInitClient`, `OCIEnvCreate`, `OCIStmtPrepare`, `ResolveSymbols`, or `22` symbol-count references remain across the five files.
- [ ] `bb validate --okf --strict --workspace . --json` reports `"valid": true` and `bb design check .agents/bundles/knowledge` reports zero findings.
