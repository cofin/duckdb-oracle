---
type: Task
id: "zero-rtt-pool-catalog-and-binary-scans:t01"
chapter_id: zero-rtt-pool-catalog-and-binary-scans
title: "Declare and lazily resolve binary datetime and transaction-state OCI C ABI symbols and add RAII OCIDateTimeArray"
description: "Add struct OCIDateTime, OCI_ATTR_TRANSACTION_IN_PROGRESS, OCI_DTYPE_TIMESTAMP* constants, and lazy resolution of OCIArrayDescriptorAlloc/Free and OCIDateTime* functions, plus an RAII OCIDateTimeArray wrapper in oracle_utils.hpp."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on: []
read_set:
  - "src/include/oracle_oci_api.hpp:22-35"
  - "src/include/oracle_oci_api.hpp:87-126"
  - "src/include/oracle_oci_api.hpp:171-200"
  - "src/oracle_oci_api.cpp:22-46"
  - "src/oracle_oci_api.cpp:167-230"
  - "src/include/oracle_utils.hpp:55-80"
files:
  - src/include/oracle_oci_api.hpp
  - src/oracle_oci_api.cpp
  - src/include/oracle_utils.hpp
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
created_at: 2026-12-11T01:56:26Z
commit: d90772d
tags: [oracle, oci, abi, datetime, raii]
sources:
  - id: oci-api-hdr
    resource: repo:src/include/oracle_oci_api.hpp
    title: "In-tree OCI C ABI declarations and constants"
  - id: oci-api-cpp
    resource: repo:src/oracle_oci_api.cpp::EnsureOCILoaded
    title: "Lazy runtime dlopen/LoadLibraryA OCI symbol loader"
  - id: oracle-utils
    resource: repo:src/include/oracle_utils.hpp::OCIDescriptorPtr
    title: "OCI RAII handle and descriptor helpers"
  - id: adr-001
    resource: repo:.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md
    title: "ADR-001: In-tree OCI C ABI declarations and lazy runtime dynamic loading"
completed_at: 2026-12-11T16:19:41Z
---

# Declare and lazily resolve binary datetime and transaction-state OCI C ABI symbols and add RAII OCIDateTimeArray

## Objective & Scope Boundary

Extend the in-tree OCI C ABI table with `struct OCIDateTime`, transaction-in-progress and timestamp descriptor constants, and six lazily resolved symbols (`OCIArrayDescriptorAlloc`, `OCIArrayDescriptorFree`, `OCIDateTimeGetDate`, `OCIDateTimeGetTime`, `OCIDateTimeGetTimeZoneOffset`, `OCIDateTimeConstruct`)[^oci-api-hdr][^oci-api-cpp][^adr-001]. Add an RAII `OCIDateTimeArray` wrapper in `src/include/oracle_utils.hpp` for binary scan and write timestamp arrays[^oracle-utils].

Out of scope:
- Do not re-add or alter `OCIEnvNlsCreate`, `OCIStmtPrepare2`, `OCIStmtRelease`, `PrepareOCIStatement`, or `OracleDebugEnabled()` already landed by `encoding-reliability-and-cleanup`.
- Do not modify `CMakeLists.txt` linkage (remains strictly `${CMAKE_DL_LIBS}`).
- Do not wire `OCI_ATTR_TRANSACTION_IN_PROGRESS` into `OracleConnectionHandle` (`t05`) or `OCIDateTimeArray` into `OracleScanState` (`t09`).

## Bounded Read Manifest

- `"src/include/oracle_oci_api.hpp:22-35"` — opaque OCI struct forward declarations (`OCIEnv`..`OCIParam`).
- `"src/include/oracle_oci_api.hpp:87-126"` — OCI handle/descriptor type and attribute constants.
- `"src/include/oracle_oci_api.hpp:171-200"` — dynamically dispatched OCI C API declarations.
- `"src/oracle_oci_api.cpp:22-46"` — `OCIFunctionTable` function pointer members.
- `"src/oracle_oci_api.cpp:167-230"` — `EnsureOCILoaded()` symbol resolution and free-wrapper safety guards.
- `"src/include/oracle_utils.hpp:55-80"` — `OCIHandlePtr` and `OCIDescriptorPtr` RAII wrappers.

## Symbol & Signature Contracts

1. **`src/include/oracle_oci_api.hpp`**:
   - Forward-declare `struct OCIDateTime;` immediately after `struct OCIParam;`.
   - Under `// OCI Handle and Descriptor Types`, add:
     ```cpp
     constexpr ub4 OCI_DTYPE_TIMESTAMP = 68;
     constexpr ub4 OCI_DTYPE_TIMESTAMP_TZ = 69;
     constexpr ub4 OCI_DTYPE_TIMESTAMP_LTZ = 70;
     ```
   - Under `// OCI Attribute Constants` (keep numeric ascending order between `OCI_ATTR_UB8_ROW_COUNT = 457` and `OCI_ATTR_CALL_TIMEOUT = 531`), add:
     ```cpp
     constexpr ub4 OCI_ATTR_TRANSACTION_IN_PROGRESS = 484;
     ```
   - Under `// Dynamically dispatched OCI C API entrypoints`, declare:
     ```cpp
     sword OCIArrayDescriptorAlloc(const dvoid *parenth, dvoid **descpp, const ub4 type, ub4 array_size,
                                   const size_t xtramem_sz, dvoid **usrmempp);
     sword OCIArrayDescriptorFree(dvoid **descp, const ub4 type);
     sword OCIDateTimeGetDate(dvoid *hndl, OCIError *err, const OCIDateTime *datetime, sb2 *year, ub1 *month, ub1 *day);
     sword OCIDateTimeGetTime(dvoid *hndl, OCIError *err, const OCIDateTime *datetime, ub1 *hour, ub1 *min, ub1 *sec,
                              ub4 *fsec);
     sword OCIDateTimeGetTimeZoneOffset(dvoid *hndl, OCIError *err, const OCIDateTime *datetime, sb1 *hour, sb1 *min);
     sword OCIDateTimeConstruct(dvoid *hndl, OCIError *err, OCIDateTime *datetime, sb2 year, ub1 month, ub1 day,
                                ub1 hour, ub1 min, ub1 sec, ub4 fsec, const OraText *timezone, size_t timezone_length);
     ```
2. **`src/oracle_oci_api.cpp`**:
   - Keep `#include "oracle_oci_api.hpp"` first and preserve existing symbols from `encoding-reliability-and-cleanup`.
   - In `OCIFunctionTable` (inside `namespace { ... }`), add six pointers:
     `pOCIArrayDescriptorAlloc`, `pOCIArrayDescriptorFree`, `pOCIDateTimeGetDate`, `pOCIDateTimeGetTime`, `pOCIDateTimeGetTimeZoneOffset`, `pOCIDateTimeConstruct`.
   - In `EnsureOCILoaded()`, resolve all six symbols via `ResolveOCISymbol<decltype(...)>(handle, "<Name>")` before publishing `g_oci` and setting `g_oci_loaded`.
   - Implement five forwarding wrappers (`OCIArrayDescriptorAlloc`, `OCIDateTimeGetDate`, `OCIDateTimeGetTime`, `OCIDateTimeGetTimeZoneOffset`, `OCIDateTimeConstruct`) calling `EnsureOCILoaded()` then `g_oci.p<Name>(...)`.
   - Implement destructor-safe `OCIArrayDescriptorFree`:
     ```cpp
     sword OCIArrayDescriptorFree(dvoid **descp, const ub4 type) {
         if (!IsOCILoaded()) {
             return OCI_SUCCESS;
         }
         return g_oci.pOCIArrayDescriptorFree(descp, type);
     }
     ```
3. **`src/include/oracle_utils.hpp`**:
   - Ensure `#include <vector>` is present.
   - Add RAII `class OCIDateTimeArray` ordered `public:` -> `private:` per `cpp-code`:
     ```cpp
     class OCIDateTimeArray {
     public:
         OCIDateTimeArray() = default;
         OCIDateTimeArray(OCIEnv *envhp, OCIError *errhp, ub4 descriptor_type, idx_t count) {
             Allocate(envhp, errhp, descriptor_type, count);
         }
         OCIDateTimeArray(const OCIDateTimeArray &) = delete;
         OCIDateTimeArray &operator=(const OCIDateTimeArray &) = delete;
         OCIDateTimeArray(OCIDateTimeArray &&other) noexcept
             : descriptors(std::move(other.descriptors)), dtype(other.dtype) {
             other.descriptors.clear();
             other.dtype = 0;
         }
         OCIDateTimeArray &operator=(OCIDateTimeArray &&other) noexcept {
             if (this != &other) {
                 Reset();
                 descriptors = std::move(other.descriptors);
                 dtype = other.dtype;
                 other.descriptors.clear();
                 other.dtype = 0;
             }
             return *this;
         }
         ~OCIDateTimeArray() noexcept {
             Reset();
         }

         void Allocate(OCIEnv *envhp, OCIError *errhp, ub4 descriptor_type, idx_t count) {
             Reset();
             if (count == 0) {
                 return;
             }
             dtype = descriptor_type;
             descriptors.assign(count, nullptr);
             auto status = OCIArrayDescriptorAlloc(envhp, reinterpret_cast<dvoid **>(descriptors.data()), dtype,
                                                   static_cast<ub4>(count), 0, nullptr);
             if (status != OCI_SUCCESS && status != OCI_SUCCESS_WITH_INFO) {
                 descriptors.clear();
                 dtype = 0;
                 CheckOCIError(status, errhp, "Failed to allocate OCI datetime descriptor array");
             }
         }
         void Reset() noexcept {
             if (!descriptors.empty() && descriptors[0] != nullptr) {
                 (void)OCIArrayDescriptorFree(reinterpret_cast<dvoid **>(descriptors.data()), dtype);
             }
             descriptors.clear();
             dtype = 0;
         }
         OCIDateTime **Data() noexcept {
             return descriptors.data();
         }
         const OCIDateTime *const *Data() const noexcept {
             return descriptors.data();
         }
         OCIDateTime *operator[](idx_t index) const noexcept {
             return descriptors[index];
         }
         idx_t Size() const noexcept {
             return descriptors.size();
         }
         bool Empty() const noexcept {
             return descriptors.empty();
         }

     private:
         std::vector<OCIDateTime *> descriptors;
         ub4 dtype = 0;
     };
     ```

## Edge Cases & Error Semantics

- **Destructor safety**: `OCIArrayDescriptorFree` must never invoke `EnsureOCILoaded()`; returning `OCI_SUCCESS` when `!IsOCILoaded()` prevents throwing out of `~OCIDateTimeArray()` and terminating the process.
- **Allocation failure hygiene**: If `OCIArrayDescriptorAlloc` fails, `OCIDateTimeArray`'s constructor clears `descriptors` and zeroes `dtype` before `CheckOCIError` throws, ensuring no dangling array is passed to `OCIArrayDescriptorFree`.
- **Zero-length arrays**: `OCIDateTimeArray(envhp, errhp, dtype, 0)` performs zero OCI calls and leaves `Empty() == true`.
- **Move semantics**: Self-move-assignment is guarded (`if (this != &other)`), and moved-from objects clear `descriptors` and `dtype` so only one owner frees the descriptor array.
- **Zero compile-time or load-time OCI linkage**: Never `#include <oci.h>` or change `CMakeLists.txt`; `LOAD oracle;` and `make test-unit` must succeed without Instant Client installed.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean C++17 build, `clang-format` and `clang-tidy` exit `0` |
| Offline unit surface | `make test-unit` | All unit tests pass without Oracle Instant Client installed (`LOAD oracle;` succeeds; connection tests report missing Instant Client cleanly) |
| Live symbol resolution | `make integration` (verified at chapter checkpoint) | `EnsureOCILoaded()` resolves all six new symbols against Oracle Instant Client |

## Verification

```bash
clang-format --dry-run --Werror src/include/oracle_oci_api.hpp src/oracle_oci_api.cpp src/include/oracle_utils.hpp
make release
make lint
make test-unit
```

## Acceptance Criteria

- [ ] Maps to R1: `src/include/oracle_oci_api.hpp` declares `struct OCIDateTime`, `OCI_DTYPE_TIMESTAMP` (`68`), `OCI_DTYPE_TIMESTAMP_TZ` (`69`), `OCI_DTYPE_TIMESTAMP_LTZ` (`70`), `OCI_ATTR_TRANSACTION_IN_PROGRESS` (`484`), and all six OCI function signatures.
- [ ] `src/oracle_oci_api.cpp` resolves all six symbols lazily inside `EnsureOCILoaded()` and guards `OCIArrayDescriptorFree` with `if (!IsOCILoaded()) { return OCI_SUCCESS; }`.
- [ ] `src/include/oracle_utils.hpp` provides movable, non-copyable RAII `OCIDateTimeArray` (with `Allocate(...)` and `Reset()`) using `public:` before `private:` layout.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0` with zero compile-time or load-time OCI library dependency.

## Notes & Discoveries

- `FP-OCI-04` explicitly permits in-tree C ABI declarations and `reinterpret_cast` function-pointer conversions inside `src/include/oracle_oci_api.hpp` and `src/oracle_oci_api.cpp`.
- `OCIDateTimeArray::Allocate` includes an overflow check (`count > static_cast<idx_t>(std::numeric_limits<ub4>::max())`) matching `PrepareOCIStatement` before casting `count` to `ub4`.
- `make lint` fails in the offline sandbox because `duckdb`'s `format-check` tries to install `black==24.*` via pip; verified with `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && CCACHE_DISABLE=1 make tidy-check` (0 warnings across all 16 files), `CCACHE_DISABLE=1 make release`, `make test-unit` (17/17 passed), and `ldd build/release/extension/oracle/oracle.duckdb_extension` (zero OCI linkage).
- Live Instant Client resolution of the six new OCI symbols (`make integration`) is deferred to the chapter integration checkpoint per the test blueprint.
