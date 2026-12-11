---
type: Task
id: "scan-write-pushdown-and-catalog:t10"
chapter_id: scan-write-pushdown-and-catalog
title: "Internalize OracleBindInternal in oracle_scan.cpp and drop dead parameters"
description: "Remove OracleBindInternal and unused OracleCatalogState forward declaration from oracle_table_function.hpp, move OracleBindInternal into oracle_scan.cpp anonymous namespace, and drop permanently dead bind_data_ptr, state, and reject_bare_identifier parameters once t07 removes the sole external caller."
worksheet_format: compact
status: draft
state: completed
priority: P2
verification_strategy: characterization
depends_on:
  - "scan-write-pushdown-and-catalog:t07"
read_set:
  - "src/include/oracle_table_function.hpp:12-20"
  - "src/include/oracle_table_function.hpp:73-97"
  - "src/oracle_scan.cpp:138-175"
  - "src/oracle_scan.cpp:370-424"
files:
  - src/include/oracle_table_function.hpp
  - src/oracle_scan.cpp
tests: []
estimated_loc: 35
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
created_at: 2026-12-11T02:02:00Z
updated_at: 2026-12-11T02:02:00Z
commit: 015fc9f
sources:
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleBindInternal
    title: "Cross-TU declaration of OracleBindInternal"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleBindInternal
    title: "OracleBindInternal implementation and scan/query call sites"
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction
    title: "External caller removed in t07"
tags: [oracle, scan, cleanup, linkage-hygiene]
completed_at: 2026-12-11T05:10:49Z
---

# Internalize OracleBindInternal in oracle_scan.cpp and drop dead parameters

## Objective & Scope Boundary

Fix cross-TU helper leakage (`CPP-02`) and remove dead parameters and branches (`CPP-05`) left behind once `t07` removes the sole external call to `OracleBindInternal` in `src/storage/oracle_table_entry.cpp:284`[^table-func-hdr][^oracle-scan][^table-entry].

Out of scope: modifying `OracleTableEntry::GetScanFunction` (completed in `t07`), modifying `ResolveOracleConnection` (still receives non-null `state` and `reject_bare_identifier = false` from `oracle_schema_entry.cpp` and `oracle_table_entry.cpp`), or changing OCI describe behavior in `oracle_scan` / `oracle_query`.

## Bounded Read Manifest

- `"src/include/oracle_table_function.hpp:12-20"`
- `"src/include/oracle_table_function.hpp:73-97"`
- `"src/oracle_scan.cpp:138-175"`
- `"src/oracle_scan.cpp:370-424"`

## Contracts & Edge Cases

- In `src/include/oracle_table_function.hpp`:
  - Remove the unused `class OracleCatalogState;` forward declaration (line 14).
  - Remove the `OracleBindInternal(...)` declaration (lines 81-85).
  - Retain all cross-TU declarations (`OracleBindData`, `OracleScanState`, `OracleGetBindInfo`, `OracleGetTableEntry`, `OracleCardinality`, `OracleToString`, `OracleQueryFunction`, `OracleInitGlobal`, `OracleScanBind`, `OracleQueryBind`).
- In `src/oracle_scan.cpp`:
  - Keep `#include "oracle_catalog_state.hpp"` because `resolved.catalog_state->GetVersionInfo()` dereferences `OracleCatalogState *`.
  - Move `OracleBindInternal` into the anonymous `namespace { ... }` with the narrowed 6-argument signature:
    ```cpp
    unique_ptr<FunctionData> OracleBindInternal(ClientContext &context, const string &connection_string,
                                                const string &query, vector<LogicalType> &return_types,
                                                vector<string> &names, const char *surface)
    ```
  - Inside `OracleBindInternal`:
    - Construct `auto result = make_uniq<OracleBindData>();` directly (removing the dead `bind_data_ptr` parameter and ternary).
    - Call `auto resolved = ResolveOracleConnection(context, connection_string, nullptr, true, surface);` (removing dead `state` and `reject_bare_identifier` parameters, since both remaining callers always pass `nullptr` and `true`).
    - Remove the dead `if (state) { conversion_version = state->GetVersionInfo(); } else` branch while keeping `if (resolved.catalog_state) { conversion_version = resolved.catalog_state->GetVersionInfo(); } else { ... }`.
  - Update the two remaining call sites in `OracleScanBind` (`"oracle_scan"`) and `OracleQueryBind` (`"oracle_query"`) to invoke the 6-argument helper.
- Edge case: `oracle_scan` and `oracle_query` continue rejecting bare identifiers (`reject_bare_identifier = true`) and resolving `resolved.catalog_state->GetVersionInfo()` before acquiring `conn_handle` so `oracle_connection_limit = 1` remains deadlock-free.

## Test Matrix

| Case | Check | Expected Outcome |
| --- | --- | --- |
| Zero external `OracleBindInternal` references | `grep -rn "OracleBindInternal" src/include/ src/storage/ src/*.cpp` | Matches appear only inside `src/oracle_scan.cpp` |
| No unused `OracleCatalogState` forward decl | `grep -rn "OracleCatalogState" src/include/oracle_table_function.hpp` | Zero matches (exit `1` from `grep`) |
| Offline compile & static analysis | `make release && make lint` | Clean C++17 build with `clang-format` and `clang-tidy` exit `0` |
| Offline scan/query unit surface | `./build/release/test/unittest "test/unit_tests/test_query_function.test"` and `make test-unit` | All 17 unit `.test` files pass without Instant Client installed |

## Verification

- Linkage check: `test -z "$(grep -rn 'OracleBindInternal' src/include/ src/storage/)" && test -z "$(grep -rn 'OracleCatalogState' src/include/oracle_table_function.hpp)"`
- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_table_function.hpp src/oracle_scan.cpp && make lint`
- Build and offline unit checks: `make release && ./build/release/test/unittest "test/unit_tests/test_query_function.test" && make test-unit`

## Acceptance Criteria

- [ ] Maps to R11: `OracleBindInternal` and unused `class OracleCatalogState;` are removed from `src/include/oracle_table_function.hpp`.
- [ ] `OracleBindInternal` lives inside `namespace { ... }` in `src/oracle_scan.cpp` with dead `bind_data_ptr`, `state`, and `reject_bare_identifier` parameters and the dead `if (state)` branch removed.
- [ ] Both `OracleScanBind` and `OracleQueryBind` call the simplified 6-argument helper and preserve `reject_bare_identifier = true` and `resolved.catalog_state->GetVersionInfo()`.
- [ ] `make release && make lint && make test-unit` exits `0`.
