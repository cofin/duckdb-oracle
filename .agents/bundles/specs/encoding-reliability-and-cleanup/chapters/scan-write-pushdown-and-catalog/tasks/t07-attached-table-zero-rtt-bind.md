---
type: Task
id: "scan-write-pushdown-and-catalog:t07"
chapter_id: scan-write-pushdown-and-catalog
title: "Persist column sizing and charset metadata for zero-RTT OracleTableEntry::GetScanFunction bind"
description: "Persist data_length, char_length, and charset_form on OracleColumnMetadata during LoadColumns and construct OracleBindData directly in OracleTableEntry::GetScanFunction without calling OracleBindInternal or OCI_DESCRIBE_ONLY."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: characterization
depends_on:
  - "scan-write-pushdown-and-catalog:t01"
  - "scan-write-pushdown-and-catalog:t04"
read_set:
  - "src/include/oracle_table_entry.hpp:10-42"
  - "src/include/oracle_type_registry.hpp:71-92"
  - "src/include/oracle_table_function.hpp:17-42"
  - "src/include/oracle_connection_resolver.hpp:1-24"
  - "src/storage/oracle_table_entry.cpp:72-193"
  - "src/storage/oracle_table_entry.cpp:241-318"
files:
  - src/storage/oracle_table_entry.cpp
tests: []
estimated_loc: 95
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
updated_at: 2026-12-11T02:02:00Z
commit: 015fc9f
sources:
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction
    title: "Attached table metadata hydration and scan binding"
  - id: type-reg-hdr
    resource: repo:src/include/oracle_type_registry.hpp::OracleTypeRegistry
    title: "Column metadata and fetch buffer sizing header"
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleBindData
    title: "Scan bind data fields"
  - id: research-audit
    resource: repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md
    title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
tags: [oracle, catalog, scan, performance, zero-rtt]
completed_at: 2026-12-11T05:06:38Z
---

# Persist column sizing and charset metadata for zero-RTT OracleTableEntry::GetScanFunction bind

## Objective & Scope Boundary

Eliminate the redundant `OCI_DESCRIBE_ONLY` Oracle round-trip on every cached attached-table scan by persisting `data_length`, `char_length`, and `charset_form` onto `OracleColumnMetadata` inside `LoadColumns`, and constructing `OracleBindData` directly inside `OracleTableEntry::GetScanFunction` using `ResolveOracleConnection` and `ComputeOracleFetchBufferSize`[^table-entry][^type-reg-hdr][^table-func-hdr][^research-audit].

Out of scope: internalizing `OracleBindInternal` and dropping its dead parameters from `src/include/oracle_table_function.hpp` and `src/oracle_scan.cpp` (owned by `t10` once this task removes the sole external caller) or modifying `OracleSchemaEntry`.

## Bounded Read Manifest

- `"src/include/oracle_table_entry.hpp:10-42"`
- `"src/include/oracle_type_registry.hpp:71-92"`
- `"src/include/oracle_table_function.hpp:17-42"`
- `"src/include/oracle_connection_resolver.hpp:1-24"`
- `"src/storage/oracle_table_entry.cpp:72-193"`
- `"src/storage/oracle_table_entry.cpp:241-318"`

## Symbol & Signature Contracts

1. In `src/storage/oracle_table_entry.cpp`:
   - Include `"oracle_table_entry.hpp"` first, and add `"oracle_connection_resolver.hpp"` and `"oracle_utils.hpp"` (keeping existing headers minimal).
   - Place file-private helpers (`LoadSpatialSRIDs`, `LoadVectorColumnTypes`, `LoadColumns`) inside an anonymous `namespace { ... }` per `cpp-code`.
   - In `LoadColumns`:
     - Keep the existing `ALL_TAB_COLUMNS` + `ALL_TABLES` metadata query (`c.data_length`, `c.char_used`, `c.char_length` are already selected at indices `4`, `9`, and `10`).
     - After resolving `decision` (including spatial SRID refresh if applicable), persist on `OracleColumnMetadata meta`:
       ```cpp
       meta.data_length = data_len;
       meta.char_length = char_len;
       meta.charset_form = decision.charset_form;
       ```
   - In `OracleTableEntry::GetScanFunction(ClientContext &context, unique_ptr<FunctionData> &bind_data)`:
     - Remove the call to `OracleBindInternal(...)` completely.
     - Resolve connection string, wallet path, and effective DuckDB/attach settings purely in memory via:
       ```cpp
       auto resolved = ResolveOracleConnection(context, state->connection_string, state.get(), false, "oracle_scan");
       ```
     - Retrieve `const auto version_info = state->GetVersionInfo();` (cached after first attach/detection; no scan connection is held so `oracle_connection_limit = 1` remains deadlock-free).
     - Build `auto oracle_bind = make_uniq<OracleBindData>();` and populate every field:
       - `oracle_bind->connection_string = resolved.connection_string;`
       - `oracle_bind->wallet_path = resolved.wallet_path;`
       - `oracle_bind->settings = resolved.settings;`
       - `oracle_bind->direct_from_sql = StringUtil::Format("%s.%s", quoted_schema.c_str(), quoted_table.c_str());`
       - `oracle_bind->direct_select_list_sql = column_list;`
       - `oracle_bind->base_query = query;`
       - `oracle_bind->query = query;`
       - `oracle_bind->column_names = names;`
       - `oracle_bind->original_names = names;`
       - `oracle_bind->original_types = return_types;`
       - `oracle_bind->converted_select_exprs = std::move(select_exprs);`
       - `oracle_bind->table_entry = *this;`
       - `oracle_bind->estimated_rows = estimated_rows;`
     - Reserve and fill per-column metadata vectors (`oracle_type_names`, `pushdown_eligible`, `oci_sizes`, `charset_forms`) across `i = 0..names.size()`:
       - If `i < column_metadata.size()`:
         - `const auto &meta = column_metadata[i];`
         - `const bool rewrites = meta.RequiresQueryRewrite(version_info);`
         - `oracle_bind->original_types[i] = meta.decision.duckdb_type;`
         - `oracle_bind->oracle_type_names.push_back(meta.decision.normalized_type.empty() ? meta.oracle_data_type : meta.decision.normalized_type);`
         - `oracle_bind->pushdown_eligible.push_back(meta.decision.pushdown_eligible && !rewrites);`
         - `oracle_bind->oci_sizes.push_back(ComputeOracleFetchBufferSize(meta.Category(), rewrites, meta.data_length, meta.char_length));`
         - `oracle_bind->charset_forms.push_back(rewrites ? SQLCS_IMPLICIT : meta.charset_form);`
       - Else (defensive fallback):
         - Push empty `oracle_type_names`, `pushdown_eligible = false`, `oci_sizes = 4000`, `charset_forms = SQLCS_IMPLICIT`.
     - If `OracleDebugEnabled()` or `oracle_bind->settings.debug_show_queries`, optionally log the zero-RTT bind query to `stderr` matching existing `[oracle]` debug style.
     - Assign `bind_data = std::move(oracle_bind);`.
     - Keep all `TableFunction` optimizer callbacks identical (`filter_pushdown = false`, `pushdown_complex_filter = OraclePushdownComplexFilter`, `projection_pushdown = true`, `get_bind_info = OracleGetBindInfo`, `get_table_entry = OracleGetTableEntry`, `cardinality = OracleCardinality`, `to_string = OracleToString`).

## Edge Cases & Error Semantics

- Zero OCI handles are acquired during `OracleTableEntry::GetScanFunction` once `version_info` is cached, eliminating one network round-trip per query against attached tables.
- Attached tables with `JSON` columns on Oracle 21c/23ai rewrite the select expression to `JSON_SERIALIZE("COL" RETURNING CLOB) AS "COL"`, mark `pushdown_eligible = false`, size `oci_sizes[i] = 65535`, and set `charset_forms[i] = SQLCS_IMPLICIT`.
- Attached tables with `NCHAR`, `NVARCHAR2`, or `NCLOB` columns carry `charset_forms[i] = SQLCS_NCHAR` and `oracle_type_names[i]` (`"NCHAR"`/`"NVARCHAR2"`/`"NCLOB"`) straight into `OracleInitGlobal` and `OraclePushdownComplexFilter`.
- Attached tables queried with `oracle_connection_limit = 1` never nest connections because `GetVersionInfo()` finishes before `OracleInitGlobal` acquires a pooled scan connection.
- `oracle_bind->oci_types` may remain empty because `oracle_bind->oracle_type_names` is populated for every column (`OracleInitGlobal` only checks `oci_types` as a fallback when `oracle_type_names` is shorter).

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean compile, `clang-format` and `clang-tidy` exit `0` |
| Offline attach & scan unit surface | `./build/release/test/unittest "test/unit_tests/test_attach_and_scan.test"` and `make test-unit` | All 17 unit `.test` files pass without Instant Client installed |
| Attached table scan parity | Attached tables with `NUMBER`, `VARCHAR2(N CHAR)`, `NVARCHAR2`, `NCLOB`, `BLOB`, `JSON`, `VECTOR`, `SDO_GEOMETRY` | Identical column types, pushdown eligibility, `SQLCS_NCHAR` defines, and compact buffer sizes with zero `OCI_DESCRIBE_ONLY` round-trip (verified live in Chapter 3) |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/storage/oracle_table_entry.cpp && make lint`
- Build and offline unit checks: `make release && ./build/release/test/unittest "test/unit_tests/test_attach_and_scan.test" && make test-unit`

## Acceptance Criteria

- [x] Maps to R6 and R7: `LoadColumns` persists `data_length`, `char_length`, and `charset_form` on `OracleColumnMetadata`.
- [x] `OracleTableEntry::GetScanFunction` constructs `OracleBindData` directly using `ResolveOracleConnection` and `ComputeOracleFetchBufferSize` with zero calls to `OracleBindInternal`.
- [x] All `OracleBindData` fields (`connection_string`, `wallet_path`, `settings`, `direct_from_sql`, `direct_select_list_sql`, `base_query`, `query`, `column_names`, `original_names`, `original_types`, `converted_select_exprs`, `oracle_type_names`, `pushdown_eligible`, `oci_sizes`, `charset_forms`, `table_entry`, `estimated_rows`) are populated accurately.
- [x] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Persisted `meta.data_length`, `meta.char_length`, and `meta.charset_form` in `LoadColumns`, moved file-private helpers into an anonymous `namespace`, aligned `OracleTableEntry` method definitions with `src/include/oracle_table_entry.hpp` declaration order, and replaced `OracleBindInternal(...)` in `OracleTableEntry::GetScanFunction` with direct zero-RTT `OracleBindData` construction via `ResolveOracleConnection` and `ComputeOracleFetchBufferSize`.
- Verification notes:
  - `CCACHE_DISABLE=1 make release` succeeded cleanly (exit 0; `CCACHE_DISABLE=1` required in sandbox due to read-only `~/.cache/ccache`).
  - `./build/release/test/unittest "test/unit_tests/test_attach_and_scan.test"` and `make test-unit` passed all 17 offline unit tests (0 skipped).
  - `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && CCACHE_DISABLE=1 make tidy-check` exited 0 across all 16 files (`make lint`'s `format-check` subtarget requires PyPI network access for `black==24.*` and cannot run offline inside the sandbox).
  - Live Oracle 23ai attached-table scan parity (including `NUMBER`, `VARCHAR2(N CHAR)`, `NVARCHAR2`, `NCLOB`, `BLOB`, `JSON`, `VECTOR`, `SDO_GEOMETRY`, and zero `OCI_DESCRIBE_ONLY` round-trips) remains to be verified in Chapter 3 integration tests.
