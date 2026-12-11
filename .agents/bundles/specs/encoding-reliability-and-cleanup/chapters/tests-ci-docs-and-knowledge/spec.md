---
type: Spec
flow_id: encoding-reliability-and-cleanup
parent_flow: encoding-reliability-and-cleanup
chapter_id: tests-ci-docs-and-knowledge
title: "Regression Tests, CI Parity, Docs & OKF Knowledge Sync"
description: "Add UTF-8, NCHAR, trailing-0x00 binary, streaming JSON, and current_schema integration regressions with dual NLS_LANG verification, align CI exclusions, clean repo/doc drift, and sync OKF knowledge chapters."
status: stable
state: completed
planning_status: complete
depends_on_chapters:
  - oci-utf8-pooling-and-lifecycle
  - scan-write-pushdown-and-catalog
replan_trigger: null
current_task: null
planning_quality: standard
planning_degraded_reason: null
kind: Spec
parent_prd: null
plan_revision: 1
plan_commit: db141fb
state_revision: 1
last_reviewed_commit: 304f0bd
generated:
  by: "agent:bb-planner"
  at: "2026-12-11T01:16:07Z"
created_at: "2026-12-11T01:16:07Z"
tags: [oracle, encoding, testing, ci, docs, okf]
sources:
  - id: research-audit
    resource: "repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md"
    title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
  - id: test-rules
    resource: "repo:test/AGENTS.md"
    title: "Canonical SQLLogicTest placement and public-seam testing rules"
  - id: test-harness
    resource: "repo:scripts/test_integration.sh"
    title: "Containerized Oracle 23ai SQLLogicTest runner"
  - id: type-conv-test
    resource: "repo:test/integration_tests/oracle/type_conversion.test"
    title: "Oracle read-path type conversion integration baseline"
  - id: write-test
    resource: "repo:test/integration_tests/oracle/write.test"
    title: "Oracle attached INSERT integration baseline"
  - id: write-lobs-test
    resource: "repo:test/integration_tests/test_write_lobs.test"
    title: "Oracle LOB write and read round-trip integration baseline"
  - id: pushdown-test
    resource: "repo:test/integration_tests/oracle/pushdown.test"
    title: "Oracle projection and filter pushdown integration baseline"
  - id: streaming-test
    resource: "repo:test/integration_tests/oracle/streaming.test"
    title: "Bounded Oracle scan/write and JSON streaming integration baseline"
  - id: schema-test
    resource: "repo:test/integration_tests/oracle/schema_resolution.test"
    title: "Oracle schema resolution and cache clearing integration baseline"
  - id: dist-workflow
    resource: "repo:.github/workflows/main-distribution-pipeline.yml"
    title: "Main extension distribution workflow platform exclusions"
  - id: desc-yml
    resource: "repo:description.yml"
    title: "Canonical community extension descriptor and excluded platforms"
  - id: compat-doc
    resource: "repo:docs/COMPATIBILITY.md"
    title: "Oracle Instant Client search order and DuckDB compatibility matrix"
  - id: oci-api-cpp
    resource: "repo:src/oracle_oci_api.cpp::EnsureOCILoaded"
    title: "Lazy runtime OCI loader 3-step search order"
  - id: pushdown-cpp
    resource: "repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter"
    title: "Complex filter pushdown implementation"
  - id: funcs-cpp
    resource: "repo:src/oracle_functions.cpp::RegisterOracleFunctions"
    title: "TableFunction registration flags for oracle_scan and oracle_query"
  - id: conn-mgr-cpp
    resource: "repo:src/oracle_connection_manager.cpp::OracleContext::~OracleContext"
    title: "OCI handle teardown and session initialization"
  - id: catalog-cpp
    resource: "repo:src/storage/oracle_catalog.cpp::OracleCatalogState::ClearCaches"
    title: "Catalog cache clearing and attached current_schema handling"
---

# Regression Tests, CI Parity, Docs & OKF Knowledge Sync

<!-- truth: start -->
- Chapter 3 proves Chapter 1 and Chapter 2 fixes end to end through canonical `test/integration_tests/` suites without creating standalone remediation files or adding Python test tooling[^test-rules][^research-audit].
- `scripts/test_integration.sh` removes `LEGACY_INTEGRATION_TEMP_TEST_FILE` and runs the UTF-8/NCHAR encoding, pushdown, and write tests under both `env -u NLS_LANG` and `NLS_LANG=POLISH_POLAND.EE8MSWIN1250`[^test-harness].
- CI platform exclusions in `.github/workflows/main-distribution-pipeline.yml` match `description.yml` (`windows_amd64_mingw;windows_arm64` added), stale `.gitignore` entries are pruned, and `docs/COMPATIBILITY.md` documents the exact 3-step loader search order in `EnsureOCILoaded`[^dist-workflow][^desc-yml][^compat-doc][^oci-api-cpp].
- Living OKF knowledge chapters and product/ADR docs are synchronized with live `main` code while preserving all `FP-OCI-01`..`FP-OCI-05`, `FP-DDB-01`..`FP-DDB-05`, `SetChildCardinality`, zero-SDK lazy loading, and `.clang-format`/`.clang-tidy`/`.editorconfig` symlinks[^funcs-cpp][^pushdown-cpp][^conn-mgr-cpp].
- Execution runs in two steps: `t01`..`t05`, `t07`, and `t08` run in parallel on separate files, followed by `t06` once `t01` and `t02` complete.
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 Chapter Scope & Upstream Dependencies

This chapter closes the `encoding-reliability-and-cleanup` flow on `main` (DuckDB `v2.0.1`) after Chapters 1 (`oci-utf8-pooling-and-lifecycle`) and 2 (`scan-write-pushdown-and-catalog`) land[^research-audit]. It fulfills root requirements **R12** and **R13**:

- **R12 (Encoding, Binary, Catalog & Streaming Regression Tests)**:
  - Add end-to-end regressions for Polish diacritics (`'ąśćżźęółć'`, `'ĄŚĆŻŹĘÓŁĆ'`), 4-byte UTF-8 emoji (`'😀🚀🎉'`), `VARCHAR2(N CHAR)` 4-byte boundaries (`10 CHAR` and `1000 CHAR` = `4000` bytes exact under `SQLT_CHR`), and `NCHAR`/`NVARCHAR2`/`NCLOB` read, write, and pushdown under `NLS_SORT = 'BINARY'`[^type-conv-test][^write-test][^pushdown-test].
  - Add trailing-`0x00` `BLOB`, `RAW`, and `LONG RAW` byte-exact round-trip coverage so `RawSlice()` removal never regresses[^type-conv-test][^write-lobs-test].
  - Update `streaming.test` so a `64000`-byte JSON payload succeeds via `JSON_SERIALIZE(... RETURNING CLOB)` (enabled by the `DetectOracleVersionInternal` fallback fix) while a `> 65535`-byte JSON row (`68014` bytes inserted server-side via PL/SQL `CLOB` concatenation) raises the bounded fetch buffer error[^streaming-test].
  - Add an `ATTACH ... (current_schema 'SYS')` regression in `schema_resolution.test` verifying `current_schema` survives `SELECT oracle_clear_cache()` instead of reverting to `DUCKDB_TEST`[^schema-test][^catalog-cpp].
  - Extend `scripts/test_integration.sh` to execute the encoding, pushdown, and write tests under both `env -u NLS_LANG` and `env NLS_LANG=POLISH_POLAND.EE8MSWIN1250`[^test-harness].
- **R13 (CI Parity, Repo Hygiene, Docs & OKF Knowledge Sync)**:
  - Align `.github/workflows/main-distribution-pipeline.yml` `exclude_archs` with `description.yml` by adding `windows_amd64_mingw;windows_arm64`[^dist-workflow][^desc-yml].
  - Prune stale entries from `.gitignore` (`test/python/__pycache__/`, `test_connection.test`, `test/unit_tests/test_integration_temp.test`, `uv.toml`) and remove `LEGACY_INTEGRATION_TEMP_TEST_FILE` from `scripts/test_integration.sh`[^test-harness].
  - Align `docs/COMPATIBILITY.md` with the 3-step library search order implemented in `src/oracle_oci_api.cpp::EnsureOCILoaded`[^compat-doc][^oci-api-cpp].
  - Synchronize drifted OKF knowledge chapters and `FP-DDB-01` suppression references (`domains/duckdb-extension.md`, `patterns/duckdb-pushdown.md`, `architecture/oracle-oci-subsystem.md`, `patterns/oci-raii-handles.md`, `domains/community-extensions.md`, `domains/oracle-oci.md`, `patterns/oci-batch-operations.md`, and `review-duckdb-extension/references/false-positive-suppressions.md`)[^funcs-cpp][^pushdown-cpp][^conn-mgr-cpp].

### 1.2 Public Seams & Invariants Preserved

- Every test interacts exclusively through public DuckDB SQL surfaces (`ATTACH`, `CREATE SECRET`, `oracle_scan`, `oracle_query`, `oracle_execute`, `oracle_clear_cache`, `oracle_debug_last_query`, `INSERT INTO`, `duckdb_schemas()`)[^test-rules].
- `make test-unit` continues to pass on hosts with zero Oracle Instant Client libraries installed.
- All suppression IDs (`FP-OCI-01`..`FP-OCI-05`, `FP-DDB-01`..`FP-DDB-05`) stay intact.
- Repository symlinks `.clang-format`, `.clang-tidy`, and `.editorconfig` into `duckdb/` stay untouched.

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Concrete Test, Harness, Config & Knowledge Contracts

1. **UTF-8, `NCHAR` & Binary Read/Write Regressions (`t01`)**:
   - `test/integration_tests/oracle/type_conversion.test`:
     - Add table `utf8_encoding_test (id NUMBER, vc_byte VARCHAR2(100 BYTE), vc_char_10 VARCHAR2(10 CHAR), vc_char_1000 VARCHAR2(1000 CHAR), nc_col NCHAR(10), nvc_col NVARCHAR2(50), clob_col CLOB, nclob_col NCLOB)`.
     - Insert Polish diacritics (`'ąśćżźęółć'`, `'ĄŚĆŻŹĘÓŁĆ'`, 9 chars / 18 UTF-8 bytes) and 4-byte UTF-8 emoji (`'😀🚀🎉'`, 3 chars / 12 bytes).
     - Populate `vc_char_10` with 10 4-byte emoji (`'😀🚀🎉😀🚀🎉😀🚀🎉😀'`, 10 chars / 40 bytes) and `vc_char_1000` via a PL/SQL loop repeating `'😀'` 1000 times (`4000` UTF-8 bytes exact).
     - Assert exact string equality, `length()`, and `strlen()` for `VARCHAR` columns (keeping `octet_length()` strictly on `BLOB` columns, and `rtrim(nc_col)` for fixed-width `NCHAR(10)` blank-padding) through both attached `ora_types.duckdb_test.utf8_encoding_test` and `oracle_query(...)`.
     - Extend `binary_test` with trailing-`0x00` payloads (`HEXTORAW('010200')`, `HEXTORAW('00')`, `HEXTORAW('DEADBEEF00')`) and add `long_raw_test (id NUMBER, lr_col LONG RAW)` with `HEXTORAW('CAFE00')`; assert exact `BLOB` literals and `octet_length` (`3`, `1`, `5`, `3`).
   - `test/integration_tests/oracle/write.test`:
     - Add table `write_utf8_types (id NUMBER PRIMARY KEY, vc_col VARCHAR2(100 CHAR), vc_max VARCHAR2(1000 CHAR), nc_col NCHAR(10), nvc_col NVARCHAR2(50), nclob_col NCLOB)`.
     - Write Polish diacritics (`'ąśćżźęółć'`, `'ĄŚĆŻŹĘÓŁĆ'`), 4-byte emoji (`'😀🚀🎉'`), and `repeat('😀', 1000)` (`4000` UTF-8 bytes) via DuckDB `INSERT INTO ora.write_utf8_types`; verify round-trip values via attached `SELECT` (`strlen(vc_max) = 4000`) and Oracle-side `LENGTH()`/`LENGTHB()`/`LENGTH4(nvc_col)` via `oracle_query`.
   - `test/integration_tests/test_write_lobs.test`:
     - Add `val_nclob NCLOB` to `write_lobs` (or add rows for `val_blob`) writing `'\x01\x02\x00'::BLOB` and `'\x00'::BLOB` plus Polish diacritics and emoji into `val_nclob`; assert exact `BLOB` bytes, `octet_length(val_blob)` (`3`, `1`), Oracle `DBMS_LOB.GETLENGTH(val_blob)` (`3`, `1`), and exact `val_nclob` text.
2. **Pushdown, Streaming JSON & `current_schema` Regressions (`t02`)**:
   - `test/integration_tests/oracle/pushdown.test`:
     - Add table `read_pushdown_utf8 (id NUMBER(10), vc_col VARCHAR2(100 CHAR), nvc_col NVARCHAR2(100))` containing `(1, 'ąśćżźęółć', N'ąśćżźęółć')`, `(2, 'b_ascii', N'b_ascii')`, `(3, '😀🚀🎉', N'😀🚀🎉')`, and `(4, 'ĄŚĆŻŹĘÓŁĆ', N'ĄŚĆŻŹĘÓŁĆ')`.
     - Assert identical results between `ora_pushdown_on` and `ora_pushdown_off` for `=`, `IN`, `LIKE 'ąść%'`, `LIKE 'ą%ć'`, `prefix`, `contains`, and range comparisons (`vc_col > 'b_ascii'`, `vc_col < 'b_ascii'`, `nvc_col BETWEEN 'ĄŚĆŻŹĘÓŁĆ' AND '😀🚀🎉'`).
     - Assert `contains(oracle_debug_last_query(), 'N''ąśćżźęółć''')`, `contains(oracle_debug_last_query(), 'LIKE N''ąść%''')`, and `contains(oracle_debug_last_query(), 'LIKE N''ą%ć''')` immediately after each `ora_pushdown_on` query to confirm `N'...'` literal pushdown on `NVARCHAR2`.
   - `test/integration_tests/oracle/streaming.test`:
     - Replace lines 190-195 (`ORA-40478`) with a `query I` asserting `SELECT LENGTH(payload->>'payload') FROM ora_streaming.duckdb_test.streaming_json_docs WHERE id = 2;` returns `64000`.
     - Insert row `id = 3` (`68014` bytes, exceeding the `65535`-byte `FP-OCI-02` cap) via a PL/SQL block in `oracle_execute` concatenating `17` chunks of `TO_CLOB(RPAD('x', 4000, 'x'))` inside `JSON(v_payload)`, then assert `statement error` matching `bounded fetch buffer` when querying `WHERE id = 3`.
   - `test/integration_tests/oracle/schema_resolution.test`:
     - Attach `ora_pinned` with `ATTACH '' AS ora_pinned (TYPE oracle, SECRET oracle_schema_test, current_schema 'SYS')`.
     - Before and after `SELECT oracle_clear_cache()`, assert `SELECT schema_name FROM duckdb_schemas() WHERE database_name = 'ora_pinned' ORDER BY schema_name` returns `SYS` and `main`, `SELECT COUNT(*) FROM ora_pinned.dual` returns `1`, and `SELECT COUNT(*) FROM ora_pinned.schema_test_table1` errors (confirming `current_schema` did not revert to `DUCKDB_TEST`).
3. **CI Parity, `.gitignore` Hygiene & Compatibility Docs (`t03`)**:
   - `.github/workflows/main-distribution-pipeline.yml:26`: set `exclude_archs: 'wasm_mvp;wasm_eh;wasm_threads;windows_amd64_mingw;windows_arm64;linux_amd64_musl;linux_arm64_musl;osx_amd64'` matching `description.yml:8`.
   - `.gitignore`: delete stale lines `test/python/__pycache__/`, `test_connection.test` (and its duplicate `# Gemini Agent System` comment line), `test/unit_tests/test_integration_temp.test`, and `uv.toml`.
   - `docs/COMPATIBILITY.md:11-17`: delete step 4 (`Common installation directories (...)`) so the documented search order matches the 3 steps in `src/oracle_oci_api.cpp::EnsureOCILoaded`.
4. **OKF Knowledge & Suppression Sync (`t04`, `t05`, `t07`)**:
   - `.agents/bundles/knowledge/domains/duckdb-extension.md`: correct `filter_pushdown = false`, remove retired `OraclePushdownFilterSet` and `filter_prune = true` claims, document routing through `pushdown_complex_filter = OraclePushdownComplexFilter`, and update `verified[]`.
   - `.agents/bundles/knowledge/patterns/duckdb-pushdown.md`: replace the dead `OraclePushdownFilterSet` source URI on line 24 with `repo:src/oracle_pushdown.cpp::ConstantToSQL`, remove `TableFilterSet` / `filter_prune` / `OCIStmtPrepare` drift, document `NVARCHAR2` `N'...'` literal pushdown and `NLS_SORT = 'BINARY'`, and update `verified[]`.
   - `.agents/skills/review-duckdb-extension/references/false-positive-suppressions.md`: keep `FP-DDB-01`..`FP-DDB-05` numbering and intent while updating `FP-DDB-01` to reference `filter_pushdown = false` and `OraclePushdownComplexFilter` (`src/oracle_pushdown.cpp`) instead of retired `FilterToSQL`.
   - `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md`, `patterns/oci-raii-handles.md`, and `domains/community-extensions.md`: replace dead `OCIInitClient` with `EnsureOCILoaded` and move the `OracleContext::~OracleContext` source URI from `src/oracle_connection.cpp` to `src/oracle_connection_manager.cpp::OracleContext::~OracleContext`; update OCI symbol count (`22` -> `23`), `OCIEnvNlsCreate(..., OCI_THREADED | OCI_OBJECT | OCI_NCHAR_LITERAL_REPLACE_ON, ..., 873, 873)`, `OCISessionBegin(..., OCI_STMT_CACHE)` + `PrepareOCIStatement` (`OCIStmtPrepare2` + `OCIStmtRelease`), `ALTER SESSION SET TIME_ZONE = '+00:00' ... NLS_TIMESTAMP_TZ_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FFTZH:TZM' ... NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'`, atomic `pool->stale`, checkout attr sync, 30-second idle `OCIPing` + zero-RTT `OCI_ATTR_SERVER_STATUS`, zero-RTT `OracleTableEntry::GetScanFunction` bind, and 3-step library search order.
   - `.agents/bundles/knowledge/domains/oracle-oci.md`, `patterns/oci-batch-operations.md`, and `gotchas/oracle-oci.md` (`t07`), plus `product/product.md`, `architecture/duckdb-extension-architecture.md`, and `decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md` (`t08`), and `testing/duckdb-test-harness.md` (`t06`): replace retired `SetOracleOutputValue`, `OCIInitClient`, `oracle_settings.cpp::GetOracleSettings`, `OCIEnvCreate`, `OCIStmtPrepare`, `SQLT_STR`, and `filter_prune` URIs/prose and refresh `verified[]`.
5. **Integration Harness Cleanup & Dual `NLS_LANG` Matrix (`t06`)**:
   - `scripts/test_integration.sh`: delete `LEGACY_INTEGRATION_TEMP_TEST_FILE`, use `${INTEGRATION_TEMP_TEST_FILE}` in `cleanup()` and the fallback smoke test, factor out `run_integration_test_file()`, and after the main sorted loop execute `type_conversion.test`, `pushdown.test`, and `write.test` under both `env -u NLS_LANG` and `env NLS_LANG=POLISH_POLAND.EE8MSWIN1250`.

### 2.2 Non-Goals

- Adding Python, `pytest`, or `pytest-databases` dependencies or test files.
- Backporting tests or docs to `feat/duckdb-v1.5.6`, bumping `description.yml` version, creating Git tags, or editing `CHANGELOG.md`.
- Changing C++ production code under `src/` (owned by Chapters 1 and 2).
- Modifying `.clang-format`, `.clang-tidy`, or `.editorconfig` symlinks.

### 2.3 Failure Modes & Edge-Case Invariants

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| Tautological `current_schema` test passes even if bug returns | Testing `current_schema 'DUCKDB_TEST'` when logged in as `duckdb_test` | Pin `current_schema 'SYS'` (different from session user `DUCKDB_TEST`), verify `SYS` in `duckdb_schemas()` and `ora_pinned.dual` succeed while `ora_pinned.schema_test_table1` fails after `oracle_clear_cache()` |
| Server-side `> 65535`-byte JSON insert fails with `ORA-01704` or `ORA-01489` | Building a `> 4000`-byte string literal directly in SQL or exceeding DuckDB's `65535`-byte `INSERT` bind cap | Construct the `68014`-byte payload inside a PL/SQL `CLOB` loop (`17` iterations of `TO_CLOB(RPAD('x', 4000, 'x'))`) via `oracle_execute` |
| `NCHAR(10)` equality fails on trailing Oracle space padding | Comparing raw `NCHAR(10)` (`'ąśćżźęółć '`, 10 chars) against unpadded 9-char `'ąśćżźęółć'` | Assert both `length(nc_col) = 10` and `rtrim(nc_col) = 'ąśćżźęółć'` on `NCHAR(10)`, and exact unpadded equality on `NVARCHAR2(50)` and `NCLOB` |
| `NLS_LANG` environment leaks across tests in `scripts/test_integration.sh` | Exporting `NLS_LANG` into the parent shell instead of scoping per invocation | Scope locale overrides per `unittest` subprocess via `env -u NLS_LANG ...` and `env NLS_LANG=POLISH_POLAND.EE8MSWIN1250 ...` |
| OKF `v0.3` validation fails on stale `verified[]` timestamps or dead `repo:` URIs | Editing knowledge claims without updating `verified[]` commit/timestamp or leaving `OCIInitClient` / `OraclePushdownFilterSet` URIs | Update `verified[]` with `agent:bb-learn` (UTC timestamp `>= generated.at`, current commit SHA) and verify every `repo:` URI resolves via `bb validate --okf --strict --workspace . --json` |

### 2.4 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Canonical SQLLogicTest expansion + dual `NLS_LANG` passes in `scripts/test_integration.sh` + targeted OKF chapter sync** | Extend `repo:test/integration_tests/oracle/type_conversion.test`, `pushdown.test`, `write.test`, `streaming.test`, `schema_resolution.test`, and `test_write_lobs.test`; factor `run_integration_test_file` in `repo:scripts/test_integration.sh:269-318` for `env -u NLS_LANG` and `NLS_LANG=POLISH_POLAND.EE8MSWIN1250`; align `repo:docs/COMPATIBILITY.md:11-16` with `repo:src/oracle_oci_api.cpp::EnsureOCILoaded` and sync drifted OKF chapters | High — tests real DuckDB SQL seams and real OCI client locale overrides inside the existing single-container runner | High — assertions live in their owning canonical suites and keep CI runtime bounded to one Oracle container startup | `1` shell helper (`run_integration_test_file`) | Chosen: follows `test/AGENTS.md` canonical file rules, avoids second container boot latency, and repairs all drifted CI/doc/OKF files in parallel |
| **Option 2: New standalone Issue #50 test suite + separate CI workflow** | Add `test/integration_tests/oracle/test_issue50_encoding.test` and a dedicated `.github/workflows/encoding-matrix.yml` booting an extra Oracle container | Low — duplicates Oracle Free 23ai startup and setup scripts across two CI workflows | Low — splits UTF-8, pushdown, write, and LOB regressions away from canonical feature test files | `2` (second workflow + standalone fixture file) | Rejected: violates `test/AGENTS.md` canonical placement rule and doubles CI container startup time |
| **Option 3: Add step-4 directory probing in `EnsureOCILoaded` instead of fixing `docs/COMPATIBILITY.md`, and keep `NLS_LANG` checks manual** | Implement hardcoded directory globbing in `repo:src/oracle_oci_api.cpp::EnsureOCILoaded` to match `docs/COMPATIBILITY.md:16`, and document manual `NLS_LANG` commands without modifying `scripts/test_integration.sh` | Low — mixes production loader changes into Chapter 3 and leaves single-byte `NLS_LANG` regressions unguarded in CI | Low — crosses into Chapter 1 C++ code and adds platform-specific filesystem probing | `2` (OS path scanner + manual runbook) | Rejected: expands C++ surface with fragile hardcoded paths and misses automated CI verification of Issue #50 |

## 3. Documentation & OKF Knowledge Plan

- `[0/14 files documented]` `docs/COMPATIBILITY.md` (`t03`) — remove unimplemented step 4 from Library Search Order so it matches `src/oracle_oci_api.cpp::EnsureOCILoaded`.
- `[0/14 files documented]` `.agents/bundles/knowledge/domains/duckdb-extension.md`, `patterns/duckdb-pushdown.md`, and `.agents/skills/review-duckdb-extension/references/false-positive-suppressions.md` (`t04`) — fix `filter_pushdown = false`, remove retired `OraclePushdownFilterSet` / `FilterToSQL` / `filter_prune` claims, document `NVARCHAR2` `N'...'` pushdown and `NLS_SORT = 'BINARY'`, preserve `FP-DDB-01`..`FP-DDB-05`.
- `[0/14 files documented]` `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md`, `patterns/oci-raii-handles.md`, and `domains/community-extensions.md` (`t05`) — sync `EnsureOCILoaded`, `OracleContext::~OracleContext` path, 23 OCI symbols, `OCIEnvNlsCreate(873, 873)`, `OCI_STMT_CACHE` + `PrepareOCIStatement`, `TIME_ZONE = '+00:00'` + `NLS_SORT = 'BINARY'`, atomic `pool->stale`, checkout attr sync, 30s idle `OCIPing`, and 3-step library search order.
- `[0/14 files documented]` `.agents/bundles/knowledge/testing/duckdb-test-harness.md` (`t06`) — document the dual `NLS_LANG` encoding pass and removal of `LEGACY_INTEGRATION_TEMP_TEST_FILE`.
- `[0/14 files documented]` `.agents/bundles/knowledge/domains/oracle-oci.md`, `patterns/oci-batch-operations.md`, and `gotchas/oracle-oci.md` (`t07`) — replace retired `SetOracleOutputValue`, `oracle_settings.cpp::GetOracleSettings`, `OCIStmtPrepare`, and `SQLT_STR` claims/URIs with `PopulateOracleOutputColumn`, `oracle_connection_resolver.cpp::GetOracleSettings`, `PrepareOCIStatement`, `SQLT_CHR` + `SQLCS_NCHAR`, and `ComputeOracleFetchBufferSize`.
- `[0/14 files documented]` `.agents/bundles/product/product.md`, `knowledge/architecture/duckdb-extension-architecture.md`, and `knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md` (`t08`) — replace dead `OCIInitClient`, `OCIEnvCreate`, and `filter_prune` references and refresh `verified[]`.
- Note: project-local skills (`.agents/skills/oracle-oci/SKILL.md`, `.agents/skills/duckdb-extension/SKILL.md`) are refreshed during closeout `/black_belt_studio:learn` once implementation commits land.

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Task | Verification Strategy | Canonical Check |
| --- | --- | --- | --- |
| R12 (UTF-8, `NCHAR`, `VARCHAR2(N CHAR)`, trailing-`0x00` `BLOB`/`RAW`/`LONG RAW` read & write) | `tests-ci-docs-and-knowledge:t01` | `integration_acceptance` | `make test-unit` and `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh` |
| R12 (`NVARCHAR2` `N'...'` & binary sort pushdown, `JSON_SERIALIZE` streaming bounds, `ATTACH current_schema` persistence) | `tests-ci-docs-and-knowledge:t02` | `integration_acceptance` | `make test-unit` and `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh` |
| R13 (CI `exclude_archs` parity, `.gitignore` cleanup, `docs/COMPATIBILITY.md` 3-step search order) | `tests-ci-docs-and-knowledge:t03` | `static_validation` | `python3` parity check between `description.yml` and workflow, symlink check, `make test-unit` |
| R13 (`duckdb-extension.md`, `duckdb-pushdown.md`, `FP-DDB-01` suppression sync) | `tests-ci-docs-and-knowledge:t04` | `documentation_validation` | `bb validate --okf --strict --workspace . --json` and `bb design check` |
| R13 (`oracle-oci-subsystem.md`, `oci-raii-handles.md`, `community-extensions.md` sync) | `tests-ci-docs-and-knowledge:t05` | `documentation_validation` | `bb validate --okf --strict --workspace . --json` and `bb design check` |
| R12, R13 (`scripts/test_integration.sh` legacy cleanup + `env -u NLS_LANG` & `NLS_LANG=POLISH_POLAND.EE8MSWIN1250` runs) | `tests-ci-docs-and-knowledge:t06` | `integration_acceptance` | `bash -n scripts/test_integration.sh` and `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh` |
| R13 (`domains/oracle-oci.md`, `patterns/oci-batch-operations.md`, `gotchas/oracle-oci.md` sync) | `tests-ci-docs-and-knowledge:t07` | `documentation_validation` | `bb validate --okf --strict --workspace . --json` and `bb design check` |
| R13 (`product/product.md`, `architecture/duckdb-extension-architecture.md`, `decisions/adr-001` sync) | `tests-ci-docs-and-knowledge:t08` | `documentation_validation` | `bb validate --okf --strict --workspace . --json` and `bb design check` |

## 5. Implementation Plan

- [x] [015fc9f] t01 — UTF-8, NCHAR & Trailing-Zero Binary Read/Write Regression Tests (tasks/t01-encoding-and-binary-read-write-tests.md)
- [x] [015fc9f] t02 — Pushdown, Streaming JSON & Attached Schema Persistence Regression Tests (tasks/t02-pushdown-streaming-and-schema-tests.md)
- [x] [015fc9f] t03 — CI Platform Exclusions, `.gitignore` Hygiene & Compatibility Docs (tasks/t03-ci-parity-gitignore-and-compat-docs.md)
- [x] [304f0bd] t04 — Sync DuckDB Extension, Pushdown Knowledge & Suppression References (tasks/t04-sync-duckdb-extension-and-pushdown-knowledge.md)
- [x] [304f0bd] t05 — Sync OCI Subsystem, RAII Statement & Community Extension Knowledge (tasks/t05-sync-oci-subsystem-and-raii-knowledge.md)
- [x] [304f0bd] t06 — Integration Harness Cleanup & Dual `NLS_LANG` Encoding Verification (tasks/t06-integration-harness-nls-lang-matrix.md)
- [x] [304f0bd] t07 — Sync Oracle OCI Domain, Batch & Gotchas Knowledge Chapters (tasks/t07-sync-oracle-oci-domain-and-batch-knowledge.md)
- [x] [304f0bd] t08 — Sync Product Docs, Extension Architecture & ADR-001 URIs (tasks/t08-sync-product-and-adr-knowledge.md)

## 6. Current State & Remaining Plan Snapshot

- Active state: `planned` (`status: stable`, `planning_status: complete`, `planning_quality: standard`)
- Depends on chapters: `oci-utf8-pooling-and-lifecycle`, `scan-write-pushdown-and-catalog`
- Step 1 ready tasks (separate files/tests): `t01`, `t02`, `t03`, `t04`, `t05`, `t07`, `t08`
- Step 2 task: `t06` (depends on `t01`, `t02`)
- Completed tasks: `0/8`
- Chapter recovery check: `make release && make lint && make test-unit && SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh && bb validate --okf --strict --workspace . --json`
