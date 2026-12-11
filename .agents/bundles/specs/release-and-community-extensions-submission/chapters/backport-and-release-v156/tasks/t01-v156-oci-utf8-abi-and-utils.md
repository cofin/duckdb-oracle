---
type: Task
id: "backport-and-release-v156:t01"
chapter_id: backport-and-release-v156
title: "Sync branch off origin/feat/duckdb-v1.5.6, purge build caches, and backport C++11 OCI ABI and RAII utilities"
description: "Create the v1.5.6 backport branch from origin/feat/duckdb-v1.5.6 (30e2c0e), sync submodules and purge C++17 build/tidy caches, and backport C++11 OCIEnvNlsCreate, OCIStmtPrepare2, OCIStmtRelease, verified constants, PrepareOCIStatement, OracleDebugEnabled, and O(N) HasDuplicateColumnNames."
worksheet_format: full
status: draft
state: pending
priority: P1
verification_strategy: regression_tdd
depends_on: []
read_set:
  - "src/include/oracle_oci_api.hpp:64-200"
  - "src/oracle_oci_api.cpp:20-265"
  - "src/include/oracle_utils.hpp:1-144"
  - "CMakeLists.txt:1-55"
  - "Makefile:110-118"
files:
  - src/include/oracle_oci_api.hpp
  - src/oracle_oci_api.cpp
  - src/include/oracle_utils.hpp
tests: []
estimated_loc: 165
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
tags: [backport, cpp11, oci, abi, raii]
sources:
  - id: oci-api-hdr
    resource: "repo:src/include/oracle_oci_api.hpp"
    title: "In-tree OCI C ABI declarations and constants"
  - id: oci-api-cpp
    resource: "repo:src/oracle_oci_api.cpp::EnsureOCILoaded"
    title: "Lazy runtime OCI symbol resolver"
  - id: oracle-utils
    resource: "repo:src/include/oracle_utils.hpp::HasDuplicateColumnNames"
    title: "OCI RAII handle helpers and shared utilities"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Main branch OCI ABI and RAII contracts"
---

# Sync branch off origin/feat/duckdb-v1.5.6, purge build caches, and backport C++11 OCI ABI and RAII utilities

## Objective & Scope Boundary

Initialize the DuckDB `v1.5.6` backport workspace from `origin/feat/duckdb-v1.5.6` (`30e2c0e4588f7dbff54804666d773e2012ee2c90`, `tag: v0.2.4`) and purge stale C++17 CMake and `clang-tidy` caches. Backport the OCI C ABI constants, `OCIEnvNlsCreate`, `OCIStmtPrepare2`, `OCIStmtRelease`, and C++11 RAII statement, debug, and deduplication helpers[^oci-api-hdr][^oci-api-cpp][^oracle-utils][^encoding-spec].

Out of scope for this task:
- Do not switch `GetOrCreateEnv()` yet or touch `oracle_connection_manager.*` (`t02`; keep `OCIEnvCreate` compiling until `t02` switches `GetOrCreateEnv()`, or update `GetOrCreateEnv()` in `t02` and retire `OCIEnvCreate` in `t09` so every intermediate commit compiles cleanly).
- Do not delete `OCIStmtPrepare`, `AllocateOCIStatement`, `AllocateSharedOCIStatement`, or `#define OCI_ATTR_VECTOR_DATA_FORMAT` yet (`t09` retires them once callers in `t06`..`t08` migrate).
- Do not modify `CMakeLists.txt` linkage (stays `${CMAKE_DL_LIBS}` only).

## Bounded Read Manifest

- `src/include/oracle_oci_api.hpp:64-200`
- `src/oracle_oci_api.cpp:20-265`
- `src/include/oracle_utils.hpp:1-144`
- `CMakeLists.txt:1-55`
- `Makefile:110-118`

## Symbol & Signature Contracts

1. **Branch & Submodule Reset (mandatory pre-step)**:
   - Branch off `origin/feat/duckdb-v1.5.6` (`30e2c0e4588f7dbff54804666d773e2012ee2c90`, never stale local `51b09bd`), e.g. `fix/v1.5.6-encoding-and-reliability`.
   - Sync submodules (`duckdb` -> `069cc9f`, `extension-ci-tools` -> `3fd6109`) and purge stale build/tidy caches via `git submodule update --init --recursive && make clean-all && rm -rf build/tidy`.
2. **`src/include/oracle_oci_api.hpp` (C++11)**:
   - Add constants: `constexpr ub4 OCI_STMT_CACHE = 0x00000040;`, `constexpr ub4 OCI_STRLS_CACHE_DELETE = 0x0010;`, `constexpr ub4 OCI_NCHAR_LITERAL_REPLACE_ON = 0x00400000;`, `constexpr ub2 OCI_CHARSET_AL32UTF8 = 873;`, `constexpr ub1 SQLCS_IMPLICIT = 1;`, `constexpr ub1 SQLCS_NCHAR = 2;`, `constexpr ub4 OCI_ATTR_CHARSET_ID = 31;`, `constexpr ub4 OCI_ATTR_CHARSET_FORM = 32;` (retain `OCI_ATTR_CHAR_SIZE = 286`, `OCI_ATTR_CONN_TIMEOUT`, and `#define OCI_ATTR_VECTOR_DATA_FORMAT` until `t09` so `t01` compiles cleanly before `t02` removes the `OCI_ATTR_CONN_TIMEOUT` call).
   - Declare `OCIEnvNlsCreate`, `OCIStmtPrepare2`, and `OCIStmtRelease` (keeping `OCIEnvCreate` and `OCIStmtPrepare` compiling until `t09`).
3. **`src/oracle_oci_api.cpp` (strictly C++11)**:
   - Keep `const char *oci_lib_dir = std::getenv("OCI_LIB_DIR"); if (oci_lib_dir && ...)` C++11 form (no C++17 `if (init; cond)`).
   - Add `pOCIEnvNlsCreate`, `pOCIStmtPrepare2`, and `pOCIStmtRelease` to `OCIFunctionTable`, resolve them in `EnsureOCILoaded()`, add `OCIEnvNlsCreate` and `OCIStmtPrepare2` wrappers, and guard `OCIStmtRelease` with `if (!IsOCILoaded()) { return OCI_SUCCESS; }`.
4. **`src/include/oracle_utils.hpp` (C++11)**:
   - Add `OCIStmtReleaseDeleter`, `OCIStmtPtr`, and `PrepareOCIStatement` backed by `OCIStmtPrepare2`/`OCIStmtRelease`.
   - Add `inline bool OracleDebugEnabled() noexcept` using a function-local `static const bool` initialized once from `std::getenv("ORACLE_DEBUG")`.
   - Replace the nested loop in `HasDuplicateColumnNames()` with an `unordered_set<string>` lookup.
   - Keep `AllocateOCIStatement` and `AllocateSharedOCIStatement` compiling until `t09`.

## Edge Cases & Error Semantics

- **C++11 compliance**: `feat/duckdb-v1.5.6` builds with C++11 (`-std=c++11`); avoid `if (init; cond)`, structured bindings, `std::string_view`, and `inline` namespace variables.
- **Destructor safety**: `OCIStmtRelease` must return `OCI_SUCCESS` when `!IsOCILoaded()` without calling `EnsureOCILoaded()`.
- **Intermediate buildability**: Retaining `OCIEnvCreate` and `OCIStmtPrepare` through Step 3 guarantees every task commit compiles cleanly under `make release && make lint && make test-unit`.

## Public-Seam Test Blueprint

- Verify `git rev-parse HEAD` starts from `30e2c0e4588f7dbff54804666d773e2012ee2c90` before editing.
- Verify `make clean-all && rm -rf build/tidy && make release && make lint && make test-unit` passes with zero OCI SDK installed and `test_extension_metadata.test` still passes at `0.2.4`.

## Verification

```bash
git submodule update --init --recursive
make clean-all && rm -rf build/tidy
make release
make lint
make test-unit
```

## Acceptance Criteria

- [ ] Backport branch starts from `origin/feat/duckdb-v1.5.6` (`30e2c0e`), submodules align to DuckDB `v1.5.6`, and C++17 build/tidy caches are purged.
- [ ] `oracle_oci_api.hpp`, `oracle_oci_api.cpp`, and `oracle_utils.hpp` expose the new OCI constants, `OCIEnvNlsCreate`, `OCIStmtPrepare2`, destructor-safe `OCIStmtRelease`, `PrepareOCIStatement`, `OracleDebugEnabled()`, and $O(N)$ `HasDuplicateColumnNames()` in C++11.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0` with zero OCI SDK installed.

## Notes & Discoveries

- Remember `origin/feat/duckdb-v1.5.6` (`30e2c0e`) is 3 commits ahead of stale local `feat/duckdb-v1.5.6` (`51b09bd`); always branch from `origin/feat/duckdb-v1.5.6`.
