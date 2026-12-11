---
type: Task
id: "scan-write-pushdown-and-catalog:t03"
chapter_id: scan-write-pushdown-and-catalog
title: "Fix catalog version fallback, ATTACH current_schema persistence, registry pruning, and dead attach key"
description: "Isolate V$INSTANCE from PRODUCT_COMPONENT_VERSION in DetectOracleVersionInternal without caching transient errors, preserve ATTACH-pinned configured_current_schema across ClearCaches, prune expired registry weak_ptrs, and remove dead oracle_current_schema insert."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: regression_tdd
depends_on: []
read_set:
  - "src/include/oracle_catalog_state.hpp:40-98"
  - "src/storage/oracle_catalog.cpp:82-159"
  - "src/storage/oracle_catalog.cpp:179-251"
  - "src/oracle_settings.cpp:178-186"
  - "test/integration_tests/oracle/streaming.test:180-200"
files:
  - src/include/oracle_catalog_state.hpp
  - src/storage/oracle_catalog.cpp
  - src/oracle_settings.cpp
tests:
  - test/integration_tests/oracle/streaming.test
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
updated_at: 2026-12-11T01:16:07Z
commit: 015fc9f
sources:
  - id: catalog-hdr
    resource: repo:src/include/oracle_catalog_state.hpp::OracleCatalogState
    title: "Attached catalog state definition"
  - id: catalog-state
    resource: repo:src/storage/oracle_catalog.cpp::OracleCatalogState::DetectOracleVersionInternal
    title: "Catalog version detection, cache clear, and registry implementation"
  - id: oracle-settings
    resource: repo:src/oracle_settings.cpp::ApplyAttachOptions
    title: "Attach option parsing"
  - id: research-audit
    resource: repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md
    title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
tags: [oracle, catalog, version-detection, schema, settings]
completed_at: 2026-12-11T04:51:23Z
---

# Fix catalog version fallback, ATTACH current_schema persistence, registry pruning, and dead attach key

## Objective & Scope Boundary

Fix three catalog state defects in `OracleCatalogState` and remove the matching dead attach-option branch in `ApplyAttachOptions`. Isolate `V$INSTANCE` from `PRODUCT_COMPONENT_VERSION` so non-DBA `ORA-00942` executes the fallback and transient failures do not permanently cache `supports_json_type = false`. Preserve `ATTACH`-pinned `current_schema` across `ClearCaches()`, prune expired `weak_ptr` entries during `Register()`, and remove the dead `"oracle_current_schema"` insert in `src/oracle_settings.cpp`[^catalog-hdr][^catalog-state][^oracle-settings][^research-audit].

Out of scope: adding `OracleSettings::operator==` in `src/include/oracle_settings.hpp` (owned by `t04` alongside `OracleBindData::Equals`) or adding the `> 65535`-byte row `id = 3` boundary assertion in `streaming.test` and `schema_resolution.test` checks (owned by Chapter 3).

## Bounded Read Manifest

- `"src/include/oracle_catalog_state.hpp:40-98"`
- `"src/storage/oracle_catalog.cpp:82-159"`
- `"src/storage/oracle_catalog.cpp:179-251"`
- `"src/oracle_settings.cpp:178-186"`

## Symbol & Signature Contracts

1. In `src/include/oracle_catalog_state.hpp`:
   - Add private data member `string configured_current_schema;` on `OracleCatalogState` adjacent to `string current_schema;`.
2. In `src/storage/oracle_catalog.cpp`:
   - Include `"oracle_type_conversion.hpp"` for locale-independent `TryParseOracleMetadataInt`.
   - In `OracleCatalogState::ApplyOptions`:
     - When `key == "current_schema" || key == "oracle_current_schema"`, assign under `lock_guard<std::mutex> guard(lock)` (or assign both members consistently):
       ```cpp
       configured_current_schema = entry.second.ToString();
       current_schema = configured_current_schema;
       ```
     - Stop forwarding `current_schema` / `oracle_current_schema` into `ci_options`.
   - In `OracleCatalogState::ClearCaches()`:
     - Replace `current_schema.clear();` with `current_schema = configured_current_schema;`, keeping `schema_cache.clear()`, `object_cache.clear()`, and `cache_generation.fetch_add(1, std::memory_order_acq_rel)`.
   - In `OracleCatalogState::Register(const shared_ptr<OracleCatalogState> &state, const string &alias)`:
     - Under `RegistryLock()`:
       - Erase expired entries from `Registry()` using `erase` + `std::remove_if` checking `entry.expired()`, then append `weak_ptr<OracleCatalogState>(state)`.
       - Erase expired entries from `AliasRegistry()` by iterating and removing entries where `it->second.expired()`.
       - Insert `AliasRegistry()[StringUtil::Lower(alias)] = weak_ptr<OracleCatalogState>(state)` when `!alias.empty()`.
   - In `OracleCatalogState::DetectOracleVersionInternal()`:
     - Keep early return `if (version_detected) { return; }`.
     - Track `string version_str;` and `bool any_query_succeeded = false;`.
     - Run `"SELECT VERSION_FULL FROM V$INSTANCE"` inside its own `try/catch (const std::exception &e)`. On return, set `any_query_succeeded = true` and capture `result.rows[0][0]` if non-empty. On catch, log to `stderr` when `settings.debug_show_queries` is true.
     - If `version_str.empty()`, run `"SELECT VERSION FROM PRODUCT_COMPONENT_VERSION WHERE ROWNUM = 1"` inside a second isolated `try/catch (const std::exception &e)`. On return, set `any_query_succeeded = true` and capture `result.rows[0][0]` if non-empty. On catch, log to `stderr` when `settings.debug_show_queries` is true.
     - If `!version_str.empty()`: split on `'.'`, parse `major`, `minor`, `patch` via `TryParseOracleMetadataInt` (default `0` if absent or non-numeric), set `supports_json_type = (version_info.major >= 21)`, `supports_vector = (version_info.major >= 23)`, `supports_vector_serialize = (version_info.major > 23) || (version_info.major == 23 && version_info.minor >= 4)`, log when `settings.debug_show_queries`, and set `version_detected = true`.
     - Else if `any_query_succeeded`: set `version_detected = true` (at least one dictionary view succeeded cleanly without rows).
     - Else: leave `version_detected = false` so transient failures retry on the next `GetVersionInfo()` call.
3. In `src/oracle_settings.cpp`:
   - Delete the dead `else if (key == "current_schema" || key == "oracle_current_schema")` branch in `ApplyAttachOptions` (`lines 181-182`).
4. In `test/integration_tests/oracle/streaming.test`:
   - Update lines 190–195 where row `id = 2` (64000-byte JSON) previously asserted `statement error` (`ORA-40478` because `JSON_SERIALIZE(... RETURNING CLOB)` was skipped) to assert `query I` returning `64000`, keeping `make integration` green at the Chapter 2 checkpoint (Chapter 3 `t02` adds the `> 65535`-byte row `id = 3` bounded-buffer check).

## Edge Cases & Error Semantics

- Non-DBA accounts lacking `SELECT` privilege on `V$INSTANCE` throw `ORA-00942` in block 1, fall through to block 2 (`PRODUCT_COMPONENT_VERSION`), detect major version `23`, and set `supports_json_type = true` so `JSON_SERIALIZE(... RETURNING CLOB)` activates.
- Transient OCI connection or timeout errors causing both version queries to throw leave `version_detected = false` instead of permanently disabling 21c/23ai features for the lifetime of the `ATTACH`.
- `ATTACH ... (TYPE ORACLE, current_schema 'CUSTOM_SCHEMA')` retains `CUSTOM_SCHEMA` after `SELECT oracle_clear_cache()`.
- `ATTACH ... (TYPE ORACLE)` without `current_schema` keeps `configured_current_schema` empty so `ClearCaches()` clears dynamically detected `SYS_CONTEXT` schema as before.
- Repeated `ATTACH`/`DETACH` cycles do not accumulate expired `weak_ptr` entries in `Registry()` or `AliasRegistry()`.
- `FP-DDB-03` remains intact: `ClearCaches()` still bumps `cache_generation` so `OracleCatalog` and `OracleSchemaEntry` retire evicted entries rather than invalidating raw pointers in flight.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & lint | `make release && make lint` | Clean compile, `clang-format` and `clang-tidy` exit `0` |
| Offline unit surface | `./build/release/test/unittest "test/unit_tests/oracle/test_schema_resolution.test"` and `make test-unit` | All 17 offline unit tests pass |
| Non-DBA `V$INSTANCE` fallback | `ATTACH` as `duckdb_test` on Oracle 23ai | `PRODUCT_COMPONENT_VERSION` runs and activates `JSON_SERIALIZE`; `streaming.test:190-195` passes returning `64000` |
| `ATTACH current_schema` across cache clear | `ATTACH ... (current_schema '...')` then `oracle_clear_cache()` | Unqualified queries continue resolving against pinned schema (verified live in Chapter 3 `schema_resolution.test`) |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_catalog_state.hpp src/storage/oracle_catalog.cpp src/oracle_settings.cpp && make lint`
- Build and offline unit checks: `make release && ./build/release/test/unittest "test/unit_tests/oracle/test_schema_resolution.test" && make test-unit`

## Acceptance Criteria

- [x] Maps to R11: `V$INSTANCE` and `PRODUCT_COMPONENT_VERSION` run in separate `try/catch` blocks inside `DetectOracleVersionInternal`, and `version_detected` stays `false` when both throw.
- [x] `OracleCatalogState::ClearCaches()` restores `configured_current_schema` instead of clearing `ATTACH`-pinned schema overrides.
- [x] `OracleCatalogState::Register()` prunes expired `weak_ptr` entries from both `Registry()` and `AliasRegistry()`.
- [x] Dead `"oracle_current_schema"` insert is removed from `ApplyAttachOptions` in `src/oracle_settings.cpp`, and `test/integration_tests/oracle/streaming.test:190-195` asserts `query I` (`64000`) for the 64000-byte JSON row.
- [x] `make release && make lint && make test-unit` exits `0` (offline `clang-format --dry-run --Werror` + `make tidy-check` used for lint).

## Notes & Discoveries

- `make lint` calls DuckDB's `format-check` target which tries to install `black==24.*` into a venv via pip (fails offline/sandboxed). Verified formatting directly with `clang-format --dry-run --Werror src/include/oracle_catalog_state.hpp src/storage/oracle_catalog.cpp src/oracle_settings.cpp` and static analysis via `CCACHE_DISABLE=1 make tidy-check` (0 diagnostics across all 16 files).
- Built with `CCACHE_DISABLE=1 make release` (host `~/.cache/ccache` is read-only inside the sandbox).
- Verified `./build/release/test/unittest "test/unit_tests/oracle/test_schema_resolution.test"` (25 assertions passed) and `make test-unit` (17/17 unit tests passed).
- Live Oracle 23ai verification of `test/integration_tests/oracle/streaming.test:190-195` (`64000` JSON payload) and `ATTACH current_schema` persistence across `oracle_clear_cache()` is deferred to the containerized `make integration` run.
