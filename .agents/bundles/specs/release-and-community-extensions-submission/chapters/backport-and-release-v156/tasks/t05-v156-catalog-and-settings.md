---
type: Task
id: "backport-and-release-v156:t05"
chapter_id: backport-and-release-v156
title: "Backport catalog version fallback, configured_current_schema preservation, and weak_ptr pruning to v1.5.6"
description: "Isolate V$INSTANCE from PRODUCT_COMPONENT_VERSION in DetectOracleVersionInternal, preserve ATTACH-pinned configured_current_schema across ClearCaches, prune expired catalog registry weak pointers, and remove the dead oracle_current_schema key insert on feat/duckdb-v1.5.6."
worksheet_format: full
status: draft
state: pending
priority: P1
verification_strategy: regression_tdd
depends_on:
  - "backport-and-release-v156:t01"
read_set:
  - "src/include/oracle_catalog_state.hpp:1-98"
  - "src/storage/oracle_catalog.cpp:75-260"
  - "src/oracle_settings.cpp:160-210"
files:
  - src/include/oracle_catalog_state.hpp
  - src/storage/oracle_catalog.cpp
  - src/oracle_settings.cpp
tests: []
estimated_loc: 100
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
tags: [backport, cpp11, catalog, metadata, reliability]
sources:
  - id: catalog-hdr
    resource: "repo:src/include/oracle_catalog_state.hpp::OracleCatalogState"
    title: "Attached Oracle catalog state header"
  - id: catalog-state
    resource: "repo:src/storage/oracle_catalog.cpp::OracleCatalogState::DetectOracleVersionInternal"
    title: "Catalog version detection, cache clear, and registry implementation"
  - id: oracle-settings
    resource: "repo:src/oracle_settings.cpp::ApplyAttachOptions"
    title: "Attach option parsing and validation"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Main branch catalog reliability contracts"
---

# Backport catalog version fallback, configured_current_schema preservation, and weak_ptr pruning to v1.5.6

## Objective & Scope Boundary

Fix the three catalog state reliability bugs on `feat/duckdb-v1.5.6`: non-DBA `ORA-00942` skipping `PRODUCT_COMPONENT_VERSION` in `DetectOracleVersionInternal()`, `ClearCaches()` wiping `ATTACH`-pinned `current_schema`, and unpruned expired `weak_ptr` entries in `OracleCatalogState::Register()`, while removing the dead `"oracle_current_schema"` insert in `ApplyAttachOptions`[^catalog-hdr][^catalog-state][^oracle-settings][^encoding-spec].

Out of scope for this task:
- Keep existing v1.5.6 `GetObjectName` overloads intact so the backport diff stays surgical.
- Do not modify `src/include/oracle_settings.hpp` (`t06` adds `OracleSettings::operator==`).

## Bounded Read Manifest

- `src/include/oracle_catalog_state.hpp:1-98`
- `src/storage/oracle_catalog.cpp:75-260`
- `src/oracle_settings.cpp:160-210`

## Symbol & Signature Contracts

1. **`src/include/oracle_catalog_state.hpp`**:
   - Add `string configured_current_schema;` alongside `current_schema` so explicit `ATTACH ... (current_schema '...')` overrides remain immutable across `ClearCaches()`.
2. **`src/storage/oracle_catalog.cpp`**:
   - In `ApplyOptions()`: store non-empty `current_schema` into both `configured_current_schema` and `current_schema`.
   - In `ClearCaches()`: restore `current_schema = configured_current_schema;` instead of unconditionally clearing it.
   - In `Register()`: erase expired `weak_ptr` entries from `Registry()` and `AliasRegistry()` before inserting the new entry (C++11 iterator erase loop).
   - In `DetectOracleVersionInternal()`: run `SELECT VERSION_FULL FROM V$INSTANCE` inside its own `try/catch`, then run `SELECT VERSION FROM PRODUCT_COMPONENT_VERSION` inside its own `try/catch`; set `version_detected = true` only when a version string parses or at least one dictionary query succeeds cleanly (never caching transient network failures as permanent version-detection failure).
3. **`src/oracle_settings.cpp`**:
   - Remove the unused `attach_overridden_keys.insert("oracle_current_schema");` in `ApplyAttachOptions` while preserving `current_schema` parsing.

## Edge Cases & Error Semantics

- **Non-DBA users (including `duckdb_test`)**: `V$INSTANCE` raises `ORA-00942`; isolating its `try/catch` allows `PRODUCT_COMPONENT_VERSION` to populate `major_version >= 21`, enabling `supports_json_type = true` (`JSON_SERIALIZE(... RETURNING CLOB)`).
- **Default `ATTACH` without `current_schema`**: When `configured_current_schema` is empty, `ClearCaches()` resets `current_schema` to empty so the next lookup refreshes `SYS_CONTEXT('USERENV', 'CURRENT_SCHEMA')`.
- **Single-connection pool safety**: Keep `DetectOracleVersionInternal()` using the already-acquired connection without opening nested metadata connections (`oracle_connection_limit = 1` invariant).

## Public-Seam Test Blueprint

- Offline unit verification: `make release && make lint && make test-unit`.
- Live `ATTACH ... (current_schema 'SYS')` + `oracle_clear_cache()` and 64KB `JSON_SERIALIZE` regressions are backported in `t12` and verified in `t15`.

## Verification

```bash
make release
make lint
make test-unit
```

## Acceptance Criteria

- [ ] `DetectOracleVersionInternal()` isolates `V$INSTANCE` from `PRODUCT_COMPONENT_VERSION` and avoids caching transient failures permanently.
- [ ] `ClearCaches()` preserves `ATTACH`-pinned `configured_current_schema`, `Register()` prunes expired `weak_ptr`s, and `ApplyAttachOptions` omits the dead `"oracle_current_schema"` key insert.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0`.

## Notes & Discoveries

- Enabling `supports_json_type = true` for `duckdb_test` fixes `JSON_SERIALIZE(... RETURNING CLOB)` in `test/integration_tests/oracle/streaming.test`, whose assertions are updated accordingly in `t12`.
