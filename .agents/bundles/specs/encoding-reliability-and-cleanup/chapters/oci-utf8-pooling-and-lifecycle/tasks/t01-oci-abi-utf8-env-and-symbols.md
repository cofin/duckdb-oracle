---
type: Task
id: "oci-utf8-pooling-and-lifecycle:t01"
chapter_id: oci-utf8-pooling-and-lifecycle
title: "Add UTF-8 and statement-cache OCI C ABI symbols and switch GetOrCreateEnv to OCIEnvNlsCreate"
description: "Declare and lazily load OCIEnvNlsCreate, OCIStmtPrepare2, and OCIStmtRelease with verified charset and cache constants, retire OCIEnvCreate, and initialize OCI environments with AL32UTF8 and OCI_NCHAR_LITERAL_REPLACE_ON."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: regression_tdd
depends_on: []
read_set:
  - "src/include/oracle_oci_api.hpp:64-126"
  - "src/include/oracle_oci_api.hpp:171-200"
  - "src/oracle_oci_api.cpp:22-46"
  - "src/oracle_oci_api.cpp:167-267"
  - "src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv"
  - "src/oracle_connection_manager.cpp:175-190"
files:
  - src/include/oracle_oci_api.hpp
  - src/oracle_oci_api.cpp
  - src/oracle_connection_manager.cpp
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
created_at: 2026-12-11T01:16:07Z
commit: 015fc9f
tags: [oracle, oci, encoding, utf8, abi]
sources:
  - id: oci-api-hdr
    resource: repo:src/include/oracle_oci_api.hpp
    title: "In-tree OCI C ABI declarations and constants"
  - id: oci-api-cpp
    resource: repo:src/oracle_oci_api.cpp::EnsureOCILoaded
    title: "Lazy runtime OCI symbol resolver"
  - id: conn-mgr
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv
    title: "OCI environment initialization"
completed_at: 2026-12-11T04:32:50Z
---

# Add UTF-8 and statement-cache OCI C ABI symbols and switch GetOrCreateEnv to OCIEnvNlsCreate

## Objective & Scope Boundary

Fix the root cause of GitHub Issue #50 by replacing `OCIEnvCreate` with `OCIEnvNlsCreate` configured for `AL32UTF8` (`873`) on both `charset` and `ncharset` plus `OCI_NCHAR_LITERAL_REPLACE_ON` (`0x00400000`), and expose the verified OCI charset/attribute constants and `OCIStmtPrepare2`/`OCIStmtRelease` symbols needed by subsequent tasks[^oci-api-hdr][^oci-api-cpp][^conn-mgr].

Out of scope for this task:
- Do not delete `#ifndef/#define/#endif OCI_ATTR_VECTOR_DATA_FORMAT` in `src/include/oracle_oci_api.hpp` yet (`t04` deletes both that macro and the matching `#ifdef` in `src/oracle_scan.cpp` atomically).
- Do not remove `OCIStmtPrepare` yet (Chapter 2 retires it once all callers migrate to `PrepareOCIStatement`).
- Do not modify `OracleContext`, `OracleConnectionPool`, `Acquire()`, or `CreateConnection()` in `src/oracle_connection_manager.cpp` (owned by `t03`).

## Bounded Read Manifest

- `src/include/oracle_oci_api.hpp:64-126` — OCI mode flags, attribute constants, and existing `OCI_ATTR_CHAR_SIZE` / `OCI_ATTR_VECTOR_DATA_FORMAT` block.
- `src/include/oracle_oci_api.hpp:171-200` — Dynamically dispatched OCI C API declarations (`OCIEnvCreate`..`OCIErrorGet`).
- `src/oracle_oci_api.cpp:22-46` — `OCIFunctionTable` member declarations.
- `src/oracle_oci_api.cpp:167-267` — `EnsureOCILoaded()` symbol resolution and `OCIEnvCreate` / `OCIHandleFree` / `OCIStmtPrepare` wrappers.
- `src/oracle_connection_manager.cpp:175-190` — `OracleConnectionManager::GetOrCreateEnv()`.

## Symbol & Signature Contracts

1. **`src/include/oracle_oci_api.hpp` constants**:
   - Under `// OCI Modes and Flags`:
     ```cpp
     constexpr ub4 OCI_STMT_CACHE = 0x00000040;
     constexpr ub4 OCI_STRLS_CACHE_DELETE = 0x0010;
     constexpr ub4 OCI_NCHAR_LITERAL_REPLACE_ON = 0x00400000;
     ```
   - Add a `// OCI Character Set IDs and Forms` section:
     ```cpp
     constexpr ub2 OCI_CHARSET_AL32UTF8 = 873;
     constexpr ub1 SQLCS_IMPLICIT = 1;
     constexpr ub1 SQLCS_NCHAR = 2;
     ```
   - Under `// OCI Attribute Constants` (keep numeric ascending order with existing entries, remove the misnumbered `OCI_ATTR_CONN_TIMEOUT = 177` constant — `177` is `OCI_ATTR_SESSGET_FLAGS` in `oci.h` while `OCI_ATTR_CONN_TIMEOUT` is `181` on `OCI_HTYPE_CPOOL` — and preserve `OCI_ATTR_CHAR_SIZE = 286` and lines 122–125):
     ```cpp
     constexpr ub4 OCI_ATTR_CHARSET_ID = 31;
     constexpr ub4 OCI_ATTR_CHARSET_FORM = 32;
     ```
2. **`src/include/oracle_oci_api.hpp` function declarations**:
   - Remove `OCIEnvCreate(...)`.
   - Declare `OCIEnvNlsCreate`, `OCIStmtPrepare2`, and `OCIStmtRelease` (keeping `OCIStmtPrepare`):
     ```cpp
     sword OCIEnvNlsCreate(OCIEnv **envhpp, ub4 mode, dvoid *ctxp, dvoid *(*malocfp)(dvoid *ctxp, size_t size),
                           dvoid *(*ralocfp)(dvoid *ctxp, dvoid *memptr, size_t newsize),
                           void (*mfreefp)(dvoid *ctxp, dvoid *memptr), size_t xtramemsz, dvoid **usrmempp, ub2 charset,
                           ub2 ncharset);
     sword OCIStmtPrepare2(OCISvcCtx *svchp, OCIStmt **stmthp, OCIError *errhp, const OraText *stmttext, ub4 stmt_len,
                           const OraText *key, ub4 keylen, ub4 language, ub4 mode);
     sword OCIStmtRelease(OCIStmt *stmthp, OCIError *errhp, const OraText *key, ub4 keylen, ub4 mode);
     ```
3. **`src/oracle_oci_api.cpp` function table, loader, and wrappers**:
   - In `OCIFunctionTable`: replace `pOCIEnvCreate` with `decltype(&::duckdb::OCIEnvNlsCreate) pOCIEnvNlsCreate = nullptr;`; add `decltype(&::duckdb::OCIStmtPrepare2) pOCIStmtPrepare2 = nullptr;` and `decltype(&::duckdb::OCIStmtRelease) pOCIStmtRelease = nullptr;`.
   - In `EnsureOCILoaded()`: replace `"OCIEnvCreate"` resolution with `resolved.pOCIEnvNlsCreate = ResolveOCISymbol<decltype(resolved.pOCIEnvNlsCreate)>(handle, "OCIEnvNlsCreate");`; add `ResolveOCISymbol` calls for `"OCIStmtPrepare2"` and `"OCIStmtRelease"`.
   - Replace `OCIEnvCreate(...)` wrapper with `OCIEnvNlsCreate(...)` calling `EnsureOCILoaded()` then `g_oci.pOCIEnvNlsCreate(...)`.
   - Add `OCIStmtPrepare2(...)` wrapper calling `EnsureOCILoaded()` then `g_oci.pOCIStmtPrepare2(...)`.
   - Add destructor-safe `OCIStmtRelease(...)` wrapper:
     ```cpp
     sword OCIStmtRelease(OCIStmt *stmthp, OCIError *errhp, const OraText *key, ub4 keylen, ub4 mode) {
         if (!IsOCILoaded()) {
             return OCI_SUCCESS;
         }
         return g_oci.pOCIStmtRelease(stmthp, errhp, key, keylen, mode);
     }
     ```
4. **`src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv()`**:
   - Replace the `OCIEnvCreate(...)` call with:
     ```cpp
     CheckOCIError(OCIEnvNlsCreate(&raw_env, OCI_THREADED | OCI_OBJECT | OCI_NCHAR_LITERAL_REPLACE_ON, nullptr, nullptr,
                                   nullptr, nullptr, 0, nullptr, OCI_CHARSET_AL32UTF8, OCI_CHARSET_AL32UTF8),
                   nullptr, "Failed to create OCI environment");
     ```

## Edge Cases & Error Semantics

- **Both charset arguments non-zero**: Passing `0` for either `charset` or `ncharset` when the other is non-zero triggers Oracle `ORA-24820`. Passing `OCI_CHARSET_AL32UTF8` (`873`) for both guarantees UTF-8 encoding for both database and national character sets and preserves 4-byte UTF-8 sequences (unlike legacy `871` / `UTF8` CESU-8).
- **Destructor safety**: `OCIStmtRelease` must never invoke `EnsureOCILoaded()`, because throwing from a smart-pointer destructor calls `std::terminate()`. Returning `OCI_SUCCESS` when `!IsOCILoaded()` mirrors `OCIHandleFree`, `OCIDescriptorFree`, `OCIServerDetach`, `OCISessionEnd`, and `OCITransRollback`.
- **Missing symbol cleanup**: `ResolveOCISymbol` closes `handle` and throws `IOException` if an Instant Client library lacks `OCIEnvNlsCreate`, `OCIStmtPrepare2`, or `OCIStmtRelease`, leaving `g_oci_loaded == false`.
- **Zero compile-time/load-time OCI dependency**: Do not include `<oci.h>` or change `CMakeLists.txt`. `LOAD oracle;` and `make test-unit` must succeed on hosts without `libclntsh`.

## Public-Seam Test Blueprint

- **Offline unit seam (`make test-unit`)**: Confirms the extension compiles cleanly, links without `libclntsh`, loads via `LOAD oracle;`, and surfaces clean `IO Error` on missing Instant Client in `test/unit_tests/test_wallet_and_settings.test` and `test/unit_tests/test_attach_and_scan.test`.
- **Symbol hygiene check**: `grep -rn "OCIEnvCreate" src/` must return zero matches after this task.
- **Live Oracle verification (optional per-task, required at chapter/integration stage)**: Running `make integration` resolves `OCIEnvNlsCreate`, `OCIStmtPrepare2`, and `OCIStmtRelease` against Oracle Instant Client `23.26.2.0.0` and passes existing suites.

## Verification

```bash
make release
make lint
make test-unit
! grep -rn "OCIEnvCreate" src/
```

## Acceptance Criteria

- [ ] `src/include/oracle_oci_api.hpp` declares the 8 new verified OCI constants plus `OCIEnvNlsCreate`, `OCIStmtPrepare2`, and `OCIStmtRelease`, removes `OCIEnvCreate` and the misnumbered `OCI_ATTR_CONN_TIMEOUT = 177`, and keeps `OCIStmtPrepare` and `OCI_ATTR_VECTOR_DATA_FORMAT` intact.
- [ ] `src/oracle_oci_api.cpp` resolves `OCIEnvNlsCreate`, `OCIStmtPrepare2`, and `OCIStmtRelease` lazily via `EnsureOCILoaded()`, removes `OCIEnvCreate`, and guards `OCIStmtRelease` with `if (!IsOCILoaded()) { return OCI_SUCCESS; }`.
- [ ] `OracleConnectionManager::GetOrCreateEnv()` initializes `OCIEnv` via `OCIEnvNlsCreate` with `OCI_THREADED | OCI_OBJECT | OCI_NCHAR_LITERAL_REPLACE_ON` and `(OCI_CHARSET_AL32UTF8, OCI_CHARSET_AL32UTF8)`.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0` with zero warnings and zero compile-time/load-time OCI library dependency.

## Notes & Discoveries

- `FP-OCI-04` explicitly permits in-tree C ABI declarations and `reinterpret_cast` function-pointer casts inside `src/include/oracle_oci_api.hpp` and `src/oracle_oci_api.cpp`.
