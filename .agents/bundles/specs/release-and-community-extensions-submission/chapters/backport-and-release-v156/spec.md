---
type: Spec
flow_id: release-and-community-extensions-submission
parent_flow: release-and-community-extensions-submission
chapter_id: backport-and-release-v156
title: "DuckDB v1.5.6 Backport (C++11), Verification & v0.2.5 Release"
description: "Backport core Issue #50 UTF-8/NCHAR encoding, binary integrity, catalog/pool reliability, statement caching, performance fixes, and PR #52 approval workflow onto feat/duckdb-v1.5.6 (C++11, DuckDB v1.5.6), verify offline and dual-NLS_LANG Oracle integration suites, and cut/verify v0.2.5."
status: draft
state: planned
planning_status: complete
depends_on_chapters:
  - release-approval-and-main-v034
replan_trigger: null
current_task: "backport-and-release-v156:t01"
planning_quality: standard
planning_degraded_reason: null
kind: Spec
parent_prd: null
plan_revision: 1
plan_commit: db141fb
state_revision: 1
last_reviewed_commit: null
created_at: 2026-12-11T02:40:00Z
tags: [backport, duckdb-v1-5-6, cpp11, encoding, oci, release]
sources:
  - id: root-spec
    resource: "repo:.agents/bundles/specs/release-and-community-extensions-submission/spec.md"
    title: "Root multi-track release and community extensions specification"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Main branch encoding, reliability, performance, and cleanup contracts"
  - id: oci-api-hdr
    resource: "repo:src/include/oracle_oci_api.hpp"
    title: "In-tree OCI C ABI declarations and constants"
  - id: oci-api-cpp
    resource: "repo:src/oracle_oci_api.cpp::EnsureOCILoaded"
    title: "Lazy runtime OCI symbol resolver"
  - id: oracle-utils
    resource: "repo:src/include/oracle_utils.hpp::HasDuplicateColumnNames"
    title: "OCI RAII helpers and shared utilities"
  - id: conn-mgr-hdr
    resource: "repo:src/include/oracle_connection_manager.hpp::OracleConnectionPool"
    title: "Connection pool state, key, and context definitions"
  - id: conn-mgr
    resource: "repo:src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv"
    title: "OCI environment creation, session NLS setup, and pool lifecycle"
  - id: type-reg-hdr
    resource: "repo:src/include/oracle_type_registry.hpp::OracleTypeRegistry"
    title: "Oracle datatype metadata, column metadata, and type registry"
  - id: type-reg
    resource: "repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveOciDescribe"
    title: "Oracle datatype capability registry implementation"
  - id: type-conv
    resource: "repo:src/oracle_type_conversion.cpp::SetOracleOutputValue"
    title: "OCI buffer slicing and DuckDB vector population"
  - id: catalog-state
    resource: "repo:src/storage/oracle_catalog.cpp::OracleCatalogState::DetectOracleVersionInternal"
    title: "Catalog version detection, cache invalidation, and registry"
  - id: oracle-scan
    resource: "repo:src/oracle_scan.cpp::OracleInitGlobal"
    title: "Scan bind, define buffer sizing, and fetch loop"
  - id: oracle-conn
    resource: "repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds"
    title: "Metadata query execution and fetch loop"
  - id: table-entry
    resource: "repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction"
    title: "Attached table metadata hydration and scan binding"
  - id: oracle-write
    resource: "repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink"
    title: "Batched INSERT array bind and vector formatting"
  - id: pushdown
    resource: "repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter"
    title: "Complex filter pushdown SQL generation"
  - id: release-wf
    resource: "repo:.github/workflows/release-unsigned.yml"
    title: "Cross-platform release build and GitHub Release workflow"
  - id: makefile
    resource: "repo:Makefile"
    title: "Canonical clean-all, release, lint, test-unit, integration, and bump-version targets"
---

# DuckDB v1.5.6 Backport (C++11), Verification & v0.2.5 Release

<!-- truth: start -->
- Chapter 2 fulfills root requirements R4 through R6 on `feat/duckdb-v1.5.6` (DuckDB `v1.5.6`, C++11) starting from `origin/feat/duckdb-v1.5.6` (`30e2c0e4588f7dbff54804666d773e2012ee2c90`, `tag: v0.2.4`), never stale local `51b09bd`[^root-spec].
- Before compiling or linting after switching from `main` (C++17 / DuckDB `v2.0.1`), align submodules (`duckdb` at `069cc9f`, `extension-ci-tools` at `3fd6109`) and purge stale caches with `git submodule update --init --recursive && make clean-all && rm -rf build/tidy`[^makefile].
- Every backported C++ file honors C++11 syntax (no `if (init; cond)`, no structured bindings, no `std::string_view`) and DuckDB `v1.5.6` APIs (`FlatVector::GetData`, `FlatVector::Validity`, `output.SetCardinality`, `KeywordHelper::WriteQuoted`, `Date::IsFinite`/`Timestamp::IsFinite`, `expr.type`, `c.value`, `BoundComparisonExpression`, `time_part.micros`, `col.Name()`, no v2.0 `get_bind_info`/`get_table_entry`)[^oracle-scan][^oracle-write][^pushdown][^table-entry].
- `feat/duckdb-v1.5.6` `.github/workflows/release-unsigned.yml` adds the PR #52 `approve-release` job (`environment: release`) while keeping `vcpkgGitCommitId: 84bab45d415d22042bd0b9081aea57f362da3f35`, no `-light-mode` smoke flag, and `make_latest: false` so `v0.2.5` never displaces `v0.3.4` as GitHub Latest[^release-wf].
- Execution runs in six steps (`t01` -> `t02..t05` -> `t06, t08` -> `t07` -> `t09..t14` -> `t15`) and closes with human sign-off on PR merge, `v0.2.5` tag/approval, dual-`NLS_LANG` integration pass, and 40-char `V025_SHA` capture.
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 Chapter Scope & Toolchain Baseline

Upstream `duckdb/community-extensions` actively compiles and deploys DuckDB `v1.5.6` (`build_variegata.yml`) whenever `repo.variegata` changes[^root-spec]. Backporting the core Issue #50 encoding, `BLOB`/`RAW` binary integrity, catalog/pool reliability, statement caching, and performance fixes from `encoding-reliability-and-cleanup` onto `feat/duckdb-v1.5.6` delivers parity to DuckDB `v1.5.6` users via `v0.2.5`[^encoding-spec].

- **Base commit**: `origin/feat/duckdb-v1.5.6` at `30e2c0e4588f7dbff54804666d773e2012ee2c90` (`tag: v0.2.4`, containing PRs `#42` lazy OCI loader, `#46` numeric fidelity/`oracle_number_as`/UTC session fix, and `#48` `macos-15` + `auto-tag.yml` for `feat/duckdb-v1.5.6` + `make_latest: false`).
- **Compiler & SDK baseline**: C++11 (`CMakeLists.txt` has no C++17 force flag), DuckDB submodule `069cc9f` (`v1.5.6`), `extension-ci-tools` submodule `3fd6109` (`v1.5.6`), zero compile-time or load-time OCI SDK linkage (`${CMAKE_DL_LIBS}` only).
- **Mandatory cache reset**: `git submodule update --init --recursive && make clean-all && rm -rf build/tidy` before building or running `make lint`[^makefile].

### 1.2 Verified DuckDB v1.5.6 vs v2.0.1 API Delta Reference

| Surface | `main` (DuckDB `v2.0.1`, C++17) | `feat/duckdb-v1.5.6` (DuckDB `v1.5.6`, C++11) |
| --- | --- | --- |
| Init-statement `if` | `if (const char *x = ...; x)` | Declare variable before `if` (C++11) |
| Flat vector data & validity | `FlatVector::GetDataMutable<T>(v)`, `FlatVector::ValidityMutable(v)` | `FlatVector::GetData<T>(v)`, `FlatVector::Validity(v)` |
| Chunk cardinality | `output.SetChildCardinality(n)` | `output.SetCardinality(n)` |
| Identifier quoting | `KeywordHelper::WriteQuotedAndEscaped(s, '"')` | `KeywordHelper::WriteQuoted(s, '"')` |
| Column name accessor | `col.Name().GetIdentifierName()` | `col.Name()` |
| Date/timestamp finiteness | `duck_date.IsFinite()`, `duck_ts.IsFinite()` | `Date::IsFinite(duck_date)`, `Timestamp::IsFinite(duck_ts)` |
| Pushdown expression AST | `expr.GetExpressionType()`, `c.GetValue()`, `BoundComparisonExpression::Left(cmp)`, `time_part.value` | `expr.type`, `c.value`, `cmp.Cast<BoundComparisonExpression>()` (`cmp.left`/`cmp.right`), `time_part.micros` |
| Table function optimizer hooks | `tf.get_bind_info`, `tf.get_table_entry` | Omit (absent in DuckDB `v1.5.6`) |
| `release-unsigned.yml` | `vcpkgGitCommitId: cd61e1e...`, `-light-mode`, `make_latest: true` | `vcpkgGitCommitId: 84bab45...`, no `-light-mode`, `make_latest: false` |

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Chapter Requirements (R4–R6)

- **R4 (C++11 / DuckDB `v1.5.6` Core Backport — `t01`..`t10`)**:
  - OCI ABI & RAII (`t01`, `t09`): Add `OCIEnvNlsCreate`, `OCIStmtPrepare2`, `OCIStmtRelease`, and verified charset/cache constants (`873`, `SQLCS_IMPLICIT`, `SQLCS_NCHAR`, `OCI_ATTR_CHARSET_ID`, `OCI_ATTR_CHARSET_FORM`, `OCI_STMT_CACHE`, `OCI_STRLS_CACHE_DELETE`, `OCI_NCHAR_LITERAL_REPLACE_ON`), add `OCIStmtReleaseDeleter`/`OCIStmtPtr`/`PrepareOCIStatement`, `OracleDebugEnabled()`, and $O(N)$ `HasDuplicateColumnNames()`, then retire `OCIEnvCreate`, misnumbered `OCI_ATTR_CONN_TIMEOUT`, `OCIStmtPrepare`, `AllocateOCIStatement`, `AllocateSharedOCIStatement`, and duplicate `#define OCI_ATTR_VECTOR_DATA_FORMAT` once all callers migrate (`t09`)[^oci-api-hdr][^oci-api-cpp][^oracle-utils].
  - Connection manager & pooling (`t02`): Switch `GetOrCreateEnv()` to `OCIEnvNlsCreate(..., 873, 873)` with `OCI_NCHAR_LITERAL_REPLACE_ON`, enable `OCISessionBegin(..., OCI_STMT_CACHE)`, add `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'`, convert `pool->stale` to `std::atomic<bool>`, prime `OracleDebugEnabled()`, honor post-attach `call_timeout_ms = 0`, run `OCIPing` after 30s idle, and sync changed timeout/cache settings on checkout[^conn-mgr-hdr][^conn-mgr].
  - Type registry & binary-safe conversion (`t03`, `t04`, `t10`): Add `charset_form` and column sizing metadata to `OracleTypeMetadata`/`OracleTypeDecision`/`OracleColumnMetadata`, add `ComputeOracleFetchBufferSize`, fix `BLOB`/`RAW`/`LONG RAW` trailing-`0x00` truncation, add hoisted `PopulateOracleOutputColumn` with direct `TryDecimalStringCast` (using `FlatVector::GetData<T>`), and retire `SetOracleOutputValue` after scan migration (`t10`)[^type-reg-hdr][^type-reg][^type-conv].
  - Catalog, scan, metadata, execute, table entry, write & pushdown (`t05`..`t08`): Fix `DetectOracleVersionInternal()` `V$INSTANCE` fallback, preserve `configured_current_schema` across `ClearCaches()`, prune expired registry weak pointers, and drop dead `"oracle_current_schema"` insert. Switch text defines to `SQLT_CHR` + `SQLCS_NCHAR`, eliminate `OCI_DESCRIBE_ONLY` in `OracleTableEntry::GetScanFunction`, and batch-fetch 64 metadata rows. Apply write `SQLCS_NCHAR`, `Timestamp::IsFinite` guard, 64B initial buffers, `duckdb_fmt::memory_buffer`, `NVARCHAR2` `N'...'` pushdown, `OracleDebugEnabled()`, and `PrepareOCIStatement` while removing dead `TO_CHAR` and `"OCI CHARACTER"` checks[^catalog-state][^oracle-scan][^oracle-conn][^table-entry][^oracle-write][^pushdown].
- **R5 (Tests, `0.2.5` Bump, Approval Workflow & Docs — `t11`..`t14`)**:
  - Backport UTF-8 Polish diacritics, emoji, `NCHAR`/`NVARCHAR2`/`NCLOB`, trailing-`0x00` `BLOB`/`RAW`/`LONG RAW`, `NLS_SORT = 'BINARY'` pushdown, 64KB JSON streaming, and `current_schema` cache-clear tests (`t11`, `t12`).
  - Bump `feat/duckdb-v1.5.6` `0.2.4` -> `0.2.5` via `make bump-version bump=patch` (`t13`).
  - Port PR #52 `approve-release` to `.github/workflows/release-unsigned.yml` preserving v1.5.6 `vcpkgGitCommitId`, no `-light-mode`, and `make_latest: false`, and update `CHANGELOG.md` and `docs/COMPATIBILITY.md` for `v0.2.5` (`t14`)[^release-wf].
- **R6 (Clean Rebuild, Dual-`NLS_LANG` Integration & Human-Approved `v0.2.5` Cut — `t15`)**:
  - Rebuild after `make clean-all && rm -rf build/tidy`, pass `make release && make lint && make test-unit`, pass `make integration` under both `env -u NLS_LANG` and `NLS_LANG=POLISH_POLAND.EE8MSWIN1250`, pause for explicit human merge into `feat/duckdb-v1.5.6` and `release` environment approval, verify GitHub Release `v0.2.5` (`latest: false`, 9 assets) and `gh-pages/v1.5.6/` (4 platforms), verify `gh-pages/v2.0.1/` remains intact, and record peeled 40-char `V025_SHA`.

### 2.2 Concrete Execution Ordering

- **Step 1**: `t01` (branch reset from `origin/feat/duckdb-v1.5.6` `30e2c0e`, cache clean, OCI ABI + utils)
- **Step 2 (4 parallel jobs on separate files)**: `t02`, `t03`, `t04`, `t05`
- **Step 3 (2 parallel jobs on separate files)**: `t06`, `t08`
- **Step 4**: `t07` (depends on `t06` for `OracleBindData::charset_forms`)
- **Step 5 (6 parallel jobs on separate files)**: `t09`, `t10`, `t11`, `t12`, `t13`, `t14`
- **Step 6**: `t15` (clean build, unit + dual-`NLS_LANG` integration pass, human-approved `v0.2.5` cut & artifact verification)

### 2.3 Non-Goals

- Backporting DuckDB `v2.0.1`-only optimizer callbacks (`get_bind_info`, `get_table_entry`), C++17 syntax, or `max-performance-tuning` features onto `feat/duckdb-v1.5.6`.
- Touching `andium` (`v1.4.5`) or `ref_next` branches.
- Merging PRs, pushing branches, creating/pushing tags, or approving GitHub Environments automatically.

### 2.4 Failure Modes & Edge-Case Invariants

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| Missing `v0.2.4` commits (`#42`, `#46`, `#48`) | Branching from stale local `feat/duckdb-v1.5.6` (`51b09bd`) | Verify `git rev-parse HEAD` starts at `30e2c0e4588f7dbff54804666d773e2012ee2c90` in `t01` |
| C++17 / DuckDB `v2.0.1` API leak breaking `v1.5.6` CI | Pasting `main` code using `GetDataMutable`, `SetChildCardinality`, `WriteQuotedAndEscaped`, `.IsFinite()`, or `if (init; cond)` | Follow Section 1.2 API delta table in `t01`..`t08` and verify with `make clean-all && rm -rf build/tidy && make release && make lint` |
| `v0.2.5` overwriting GitHub Latest release or breaking Windows vcpkg / smoke check | Overwriting `feat/duckdb-v1.5.6`'s `release-unsigned.yml` from `main` | Apply only the `approve-release` block in `t14`, asserting `vcpkgGitCommitId == 84bab45d415d22042bd0b9081aea57f362da3f35`, no `-light-mode`, and `make_latest: false` |
| `SQLT_VEC` format detection silently disabled mid-backport | Deleting `#define OCI_ATTR_VECTOR_DATA_FORMAT` before removing `#ifdef` in `src/oracle_scan.cpp` | Remove `#ifdef` in `t06` first, then delete `#define` in `t09` |
| `V025_SHA` accidentally capturing tag object SHA or `vcpkg_commit` | Copying unpeeled tag ref or vcpkg hash | Peel with `git rev-parse v0.2.5^{commit}` and assert commit exists in `cofin/duckdb-oracle` history |

### 2.5 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Surgical C++11 module-by-module backport with `approve-release` parity** | Backport `encoding-reliability-and-cleanup` across `repo:src/oracle_oci_api.cpp::EnsureOCILoaded`, `repo:src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv`, `repo:src/oracle_scan.cpp::OracleInitGlobal`, `repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink`, `repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter`, and `repo:.github/workflows/release-unsigned.yml` using explicit v1.5.6 API rules | High — keeps every intermediate commit green under C++11 and DuckDB `v1.5.6` | High — separates OCI/pool/registry/scan/write/pushdown/tests/docs onto clean file boundaries | `4` parallelizable implementation steps + `1` verification step | Chosen: zero merge-conflict guesswork, full Issue #50 and binary-integrity parity on `v1.5.6`, and consistent `release` environment approval |
| **Option 2: Minimal UTF-8 env-only patch (`OCIEnvNlsCreate` only) on `feat/duckdb-v1.5.6`** | Backport only `OCIEnvNlsCreate` in `repo:src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv` without `SQLCS_NCHAR`, `SQLT_CHR`, `BLOB` `RawSlice`, or catalog/pool fixes | Low — shallow fix leaving critical sibling bugs unfixed | High — touches only 3 files | `1` small patch | Rejected: leaves `NCHAR`/`NVARCHAR2` diacritic loss, `VARCHAR2(N CHAR)` `ORA-01406` overflow, silent `BLOB`/`RAW` trailing-`0x00` truncation, and non-DBA `V$INSTANCE` failure broken on DuckDB `v1.5.6` |
| **Option 3: Cherry-pick `main` PR commits directly onto `feat/duckdb-v1.5.6`** | Run `git cherry-pick` across `main` commits touching DuckDB `v2.0.1` APIs (`repo:src/oracle_scan.cpp::OracleInitGlobal`, `repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter`, `repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction`) | Low — mechanical conflict resolution across incompatible DuckDB AST/vector APIs | Low — conflicts span every major `.cpp` file and risk introducing `SetChildCardinality` or `-light-mode` regressions | `10+` conflict merges | Rejected: slower and error-prone compared to bounded C++11 worksheets targeting exact `v1.5.6` seams |

## 3. Documentation & OKF Knowledge Plan

- `[0/2 files documented]` `CHANGELOG.md` (`feat/duckdb-v1.5.6`) — add `## [0.2.5]` release notes in `t14`.
- `[0/2 files documented]` `docs/COMPATIBILITY.md` (`feat/duckdb-v1.5.6`) — append `v1.5.6` / `v0.2.5` compatibility row in `t14`.

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Task ID | Verification Strategy | Canonical Test / Check |
| --- | --- | --- | --- |
| R4 (branch reset, cache clean, OCI ABI & RAII utils) | `"backport-and-release-v156:t01"` | `regression_tdd` | `make clean-all && rm -rf build/tidy && make release && make lint && make test-unit` |
| R4 (UTF-8 env, `OCI_STMT_CACHE`, `NLS_SORT=BINARY`, atomic stale, pool sync) | `"backport-and-release-v156:t02"` | `regression_tdd` | `make release && make lint && make test-unit`; `test_connection_pool_lifecycle.test` |
| R4 (`charset_form`, `ComputeOracleFetchBufferSize`) | `"backport-and-release-v156:t03"` | `characterization` | `make release && make lint && make test-unit` |
| R4 (trailing-`0x00` `BLOB` fix, hoisted `PopulateOracleOutputColumn`, `TryDecimalStringCast`) | `"backport-and-release-v156:t04"` | `regression_tdd` | `make release && make lint && make test-unit` |
| R4 (catalog `V$INSTANCE` fallback, `configured_current_schema`, weak_ptr pruning) | `"backport-and-release-v156:t05"` | `regression_tdd` | `make release && make lint && make test-unit` |
| R4 (scan `SQLT_CHR`, `SQLCS_NCHAR`, `OracleBindData::Equals`, `PrepareOCIStatement`) | `"backport-and-release-v156:t06"` | `regression_tdd` | `make release && make lint && make test-unit` |
| R4 (metadata 64-row batch, `oracle_execute` cache delete, zero-RTT table entry bind) | `"backport-and-release-v156:t07"` | `characterization` | `make release && make lint && make test-unit` |
| R4 (write `SQLCS_NCHAR`, `Timestamp::IsFinite`, `duckdb_fmt`, `NVARCHAR2` `N'...'` pushdown) | `"backport-and-release-v156:t08"` | `regression_tdd` | `make release && make lint && make test-unit` |
| R4 (retire legacy `OCIStmtPrepare`, `AllocateOCIStatement`, duplicate vector macro) | `"backport-and-release-v156:t09"` | `characterization` | `make release && make lint && make test-unit` |
| R4 (retire legacy `SetOracleOutputValue` & temporary `Legacy*` shims) | `"backport-and-release-v156:t10"` | `characterization` | `make release && make lint && make test-unit` |
| R5 (UTF-8, NCHAR, trailing-`0x00` read/write integration tests) | `"backport-and-release-v156:t11"` | `integration_acceptance` | `test/integration_tests/oracle/{type_conversion,write}.test`, `test_write_lobs.test` |
| R5 (pushdown, JSON streaming, `current_schema` integration tests) | `"backport-and-release-v156:t12"` | `integration_acceptance` | `test/integration_tests/oracle/{pushdown,streaming,schema_resolution}.test` |
| R5 (`0.2.5` version bump lockstep) | `"backport-and-release-v156:t13"` | `static_validation` | `make bump-version bump=patch && make release && make test-unit` (`0.2.5`) |
| R5 (`approve-release` workflow parity, `CHANGELOG.md`, `docs/COMPATIBILITY.md`) | `"backport-and-release-v156:t14"` | `documentation_validation` | PyYAML workflow check + `bb design check CHANGELOG.md docs/COMPATIBILITY.md` |
| R6 (clean rebuild, dual-`NLS_LANG` integration, human-approved `v0.2.5` cut & verify) | `"backport-and-release-v156:t15"` | `integration_acceptance` | Dual-`NLS_LANG` `make integration`, GitHub Release `v0.2.5` (`latest: false`), `gh-pages/v1.5.6/`, `V025_SHA` |

## 5. Implementation Plan

- [ ] t01 — Sync branch off origin/feat/duckdb-v1.5.6, purge build caches, and backport C++11 OCI ABI and RAII utilities (tasks/t01-v156-oci-utf8-abi-and-utils.md)
- [ ] t02 — Backport AL32UTF8 env, OCI_STMT_CACHE, NLS_SORT=BINARY, atomic pool stale, and checkout sync to v1.5.6 (tasks/t02-v156-pool-lifecycle-and-session-nls.md)
- [ ] t03 — Backport NCHAR charset_form metadata and ComputeOracleFetchBufferSize to v1.5.6 (tasks/t03-v156-type-registry-and-sizing.md)
- [ ] t04 — Backport binary-safe RawSlice and hoisted PopulateOracleOutputColumn with v1.5.6 FlatVector APIs (tasks/t04-v156-binary-safe-conversion.md)
- [ ] t05 — Backport catalog version fallback, configured_current_schema preservation, and weak_ptr pruning to v1.5.6 (tasks/t05-v156-catalog-and-settings.md)
- [ ] t06 — Backport scan SQLT_CHR/SQLCS_NCHAR defines, OracleBindData::Equals, and PrepareOCIStatement to v1.5.6 (tasks/t06-v156-scan-utf8-nchar-and-stmt-cache.md)
- [ ] t07 — Backport 64-row metadata fetch, oracle_execute statement cache, and zero-RTT attached table bind to v1.5.6 (tasks/t07-v156-metadata-execute-and-table-entry.md)
- [ ] t08 — Backport write SQLCS_NCHAR, Timestamp::IsFinite guard, duckdb_fmt formatting, and NVARCHAR2 pushdown to v1.5.6 (tasks/t08-v156-write-nchar-and-pushdown.md)
- [ ] t09 — Retire legacy OCIStmtPrepare, AllocateOCIStatement, and duplicate vector macro on v1.5.6 (tasks/t09-v156-retire-legacy-oci-helpers.md)
- [ ] t10 — Retire legacy SetOracleOutputValue and Legacy shims on v1.5.6 (tasks/t10-v156-retire-legacy-output-conversion.md)
- [ ] t11 — Backport UTF-8, NCHAR, and trailing-0x00 binary read/write integration tests to v1.5.6 (tasks/t11-v156-encoding-binary-write-tests.md)
- [ ] t12 — Backport pushdown, streaming JSON, and current_schema cache-clear integration tests to v1.5.6 (tasks/t12-v156-pushdown-streaming-schema-tests.md)
- [ ] t13 — Bump feat/duckdb-v1.5.6 extension version lockstep to 0.2.5 (tasks/t13-v156-bump-version-025.md)
- [ ] t14 — Port approve-release workflow job and update CHANGELOG.md and docs/COMPATIBILITY.md for v0.2.5 (tasks/t14-v156-approval-workflow-changelog-compat.md)
- [ ] t15 — Run clean C++11 rebuild, dual-NLS_LANG integration suite, human-approved v0.2.5 release cut, and artifact check (tasks/t15-v156-verify-and-cut-v025-release.md)

**Chapter Recovery Checkpoint**: `make clean-all && rm -rf build/tidy && make release && make lint && make test-unit`, dual-`NLS_LANG` `make integration`, and verified GitHub Release `v0.2.5` (`latest: false`), `gh-pages/v1.5.6/` (4 platforms), and recorded 40-char `V025_SHA`.

## 6. Current State & Remaining Plan Snapshot

- Active state: `planned` (`status: draft`, `planning_status: complete`, `planning_quality: standard`)
- Current task: `"backport-and-release-v156:t01"`
- Execution order: Step 1 (`t01`) -> Step 2 (`t02`..`t05`) -> Step 3 (`t06`, `t08`) -> Step 4 (`t07`) -> Step 5 (`t09`..`t14`) -> Step 6 (`t15`)
- Completed tasks: `0/15`
- Last reviewed commit: `null`
- Next step: Begin `"backport-and-release-v156:t01"` once Chapter 1 (`v0.3.4`) completes.
