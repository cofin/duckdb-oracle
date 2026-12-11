---
type: Task
id: "zero-rtt-pool-catalog-and-binary-scans:t03"
chapter_id: zero-rtt-pool-catalog-and-binary-scans
title: "Raise metadata fetch to 256 rows and optimize OracleCatalogState single-connection init, partition reuse, and uppercase/user_* queries"
description: "Increase QueryWithStringBinds array fetch count to 256 rows, add single-connection InitializeMetadata() recording session_user alongside current_schema and version detection, reuse one connection in LoadPartitionMetadata(), and emit exact uppercase predicates plus user_* view fast paths when owner == session_user."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on: []
read_set:
  - "src/oracle_connection.cpp:55-135"
  - "src/include/oracle_catalog_state.hpp:40-98"
  - "src/storage/oracle_catalog.cpp:10-54"
  - "src/storage/oracle_catalog.cpp:113-251"
  - "src/storage/oracle_catalog.cpp:289-515"
files:
  - src/oracle_connection.cpp
  - src/include/oracle_catalog_state.hpp
  - src/storage/oracle_catalog.cpp
tests: []
estimated_loc: 220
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
tags: [oracle, catalog, metadata, performance, dictionary]
sources:
  - id: oracle-conn
    resource: repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds
    title: "Metadata query execution and fetch loop"
  - id: catalog-hdr
    resource: repo:src/include/oracle_catalog_state.hpp::OracleCatalogState
    title: "Attached Oracle catalog state header"
  - id: catalog-state
    resource: repo:src/storage/oracle_catalog.cpp::OracleCatalogState::LoadPartitionMetadata
    title: "Catalog initialization, dictionary queries, and partition metadata loading"
  - id: sibling-spec
    resource: repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md
    title: "Prerequisite specification establishing 64-row metadata fetch, isolated version fallback, and configured_current_schema"
completed_at: 2026-12-11T16:23:23Z
---

# Raise metadata fetch to 256 rows and optimize OracleCatalogState single-connection init, partition reuse, and uppercase/user_* queries

## Objective & Scope Boundary

Accelerate catalog and dictionary operations by raising `OracleConnection::QueryWithStringBinds` array fetches from `64` to `256` rows, adding single-connection `OracleCatalogState::InitializeMetadata()` (recording `session_user` without overwriting `ATTACH`-pinned `configured_current_schema`), reusing one `OracleConnection` across `LoadPartitionMetadata()`, and routing dictionary queries through exact uppercase predicates and `user_*` views whenever `owner == session_user`[^oracle-conn][^catalog-hdr][^catalog-state].

Out of scope:
- Do not duplicate `encoding-reliability-and-cleanup`'s `PrepareOCIStatement`, `SQLT_CHR`/`SQLCS_NCHAR`, isolated `V$INSTANCE` / `PRODUCT_COMPONENT_VERSION` fallback, `configured_current_schema` persistence, or `Registry`/`AliasRegistry` weak-pointer pruning — build cleanly on top of all of them[^sibling-spec].
- Do not modify `src/storage/oracle_schema_entry.cpp` (`OracleCatalog::Initialize` / `Scan`) or `src/storage/oracle_table_entry.cpp` (owned by `t06`).

## Bounded Read Manifest

- `"src/oracle_connection.cpp:55-135"` — `QueryWithStringBinds` array fetch constant (`METADATA_FETCH_ROWS`) and `OCI_ATTR_PREFETCH_ROWS = 256`.
- `"src/include/oracle_catalog_state.hpp:40-98"` — `OracleCatalogState` public API and private state members.
- `"src/storage/oracle_catalog.cpp:10-54"` — anonymous-namespace catalog helpers.
- `"src/storage/oracle_catalog.cpp:113-251"` — `ClearCaches`, `DetectCurrentSchema`, `GetVersionInfo`, `DetectOracleVersionInternal`.
- `"src/storage/oracle_catalog.cpp:289-515"` — `ListObjects`, `LoadPartitionMetadata`, `ResolveSynonym`, `GetObjectName`, `GetRealSchemaName`.

## Symbol & Signature Contracts

1. **`src/oracle_connection.cpp`**:
   - Update the file-private constant `METADATA_FETCH_ROWS` (introduced at `64` by `encoding-reliability-and-cleanup`) to `constexpr ub4 METADATA_FETCH_ROWS = 256;` matching `OCI_ATTR_PREFETCH_ROWS = 256`. Keep `SQLT_CHR`, `SQLCS_NCHAR`, `ComputeMetadataBufferSize`, `PrepareOCIStatement`, and partial-final-batch extraction intact.
2. **`src/include/oracle_catalog_state.hpp`**:
   - Keep `public:` -> `private:` ordering per `cpp-code` (methods before data members inside `private:`).
   - Add public methods on `OracleCatalogState`:
     ```cpp
     void InitializeMetadata();
     string GetSessionUser() const;
     bool IsSessionUserOwner(const string &owner) const;
     ```
   - Add private helper method and member (keeping existing `configured_current_schema`, `current_schema`, `version_info`, `version_detected`, `schema_cache`, `object_cache`, `cache_generation`):
     ```cpp
     void DetectOracleVersionWithConnection(OracleConnection &conn);
     string session_user;
     ```
3. **`src/storage/oracle_catalog.cpp`**:
   - Include `"oracle_catalog_state.hpp"` first and place file-private helpers inside `namespace { ... }`, adding:
     ```cpp
     bool IsUppercaseIdentifier(const string &ident) {
         return !ident.empty() && StringUtil::Upper(ident) == ident;
     }
     ```
   - **`OracleCatalogState::InitializeMetadata()`**:
     - Acquire one `OracleConnection conn; conn.Connect(connection_string, wallet_path, settings);` first so invalid credentials fail immediately identically to `Connect()`.
     - Lock `lock_guard<std::mutex> guard(lock);`:
       - Inside `try/catch (const std::exception &)`, execute `"SELECT SYS_CONTEXT('USERENV', 'CURRENT_SCHEMA'), SYS_CONTEXT('USERENV', 'SESSION_USER') FROM DUAL"` on `conn`.
       - If `current_schema.empty()` and `!row[0].empty()`, set `current_schema = row[0];` (never overwrite `ATTACH`-pinned `configured_current_schema` already stored in `current_schema`).
       - If `row.size() >= 2 && !row[1].empty()`, set `session_user = row[1];`.
       - If `!version_detected`, call `DetectOracleVersionWithConnection(conn);`.
   - **`OracleCatalogState::ClearCaches()`**:
     - Preserve `current_schema = configured_current_schema;` and do **not** clear `session_user` (the authenticated session user does not change on cache clear).
   - **`OracleCatalogState::GetSessionUser()` & `IsSessionUserOwner(const string &owner)`**:
     - Lock `lock_guard<std::mutex> guard(lock);`.
     - `GetSessionUser()` returns `session_user`.
     - `IsSessionUserOwner(owner)` returns `!session_user.empty() && owner == session_user` (exact equality; never compare against `current_schema`).
   - **`OracleCatalogState::DetectOracleVersionInternal()` & `DetectOracleVersionWithConnection(OracleConnection &conn)`**:
     - Factor `DetectOracleVersionInternal()` to open one `OracleConnection conn; conn.Connect(connection_string, wallet_path, settings);` and delegate to `DetectOracleVersionWithConnection(conn)`.
     - Inside `DetectOracleVersionWithConnection(OracleConnection &conn)`, preserve the isolated `try/catch` blocks for `SELECT VERSION_FULL FROM V$INSTANCE` and `SELECT VERSION FROM PRODUCT_COMPONENT_VERSION WHERE ROWNUM = 1`, reusing `conn` for both queries and leaving `version_detected = false` when both fail transiently.
   - **`OracleCatalogState::ListObjects(const string &schema, const string &object_types)`**:
     - Capture `const bool use_user_views = !session_user.empty() && schema == session_user;` (already holding `lock`).
     - When `use_user_views`: query `user_objects o` with `WHERE o.object_type IN (%s)` and synonym subquery against `user_synonyms s` joined to `all_objects target_obj` (`WHERE s.synonym_name = o.object_name AND s.db_link IS NULL AND target_obj.owner = s.table_owner AND target_obj.object_name = s.table_name AND target_obj.object_type IN ('TABLE', 'VIEW', 'MATERIALIZED VIEW')`), binding only `normalized_types` (`:1..:k`).
     - When `!use_user_views`: query `all_objects o`; if `IsUppercaseIdentifier(schema)`, emit `WHERE o.owner = :1 AND o.object_type IN (...)` (single owner bind); else keep `(o.owner = :1 OR o.owner = UPPER(:2))`.
   - **`OracleCatalogState::LoadPartitionMetadata(const string &schema, const string &table)`**:
     - Open ONE `OracleConnection conn; conn.Connect(connection_string, wallet_path, settings);` and execute all queries on `conn` (zero extra pool checkouts).
     - Check `const bool use_user_views = IsSessionUserOwner(schema);` and `const bool table_upper = IsUppercaseIdentifier(table);`.
     - Query 1 (`user_part_tables` when `use_user_views`, else `all_part_tables`):
       - When `use_user_views`: select `table_name, partitioning_type, subpartitioning_type FROM user_part_tables` using exact `WHERE table_name = :1` when `table_upper` (else `(table_name = :1 OR table_name = UPPER(:2)) ORDER BY CASE WHEN table_name = :3 THEN 0 ELSE 1 END`), setting `resolved_owner = GetSessionUser()` and `resolved_table = row[0]`.
       - When `!use_user_views`: select `owner, table_name, partitioning_type, subpartitioning_type FROM all_part_tables`, using exact `owner = :1` when `IsUppercaseIdentifier(schema)` and exact `table_name = :k` when `table_upper` (dropping unnecessary `ORDER BY CASE` terms for already-uppercase keys).
     - Queries 2–5 (`part_key_columns`, `subpart_key_columns`, `tab_partitions`, `tab_subpartitions`):
       - Because `resolved_owner` and `resolved_table` are exact dictionary values returned by Query 1, always use exact equality (`name = :1` / `table_name = :1` on `user_*` views; `owner = :1 AND name = :2` / `table_owner = :1 AND table_name = :2` on `all_*` views) with zero `OR UPPER(...)` clauses.
       - Skip `subpart_key_columns` and `tab_subpartitions` queries completely when `metadata.subpartitioning_type.empty() || StringUtil::CIEquals(metadata.subpartitioning_type, "NONE")`.
   - **`OracleCatalogState::GetObjectName(...)`**:
     - Check `const bool use_user_views = IsSessionUserOwner(schema);`.
     - When `use_user_views`: query `SELECT object_name FROM user_objects` using exact `object_name = :1` when `IsUppercaseIdentifier(object)` (else `OR UPPER` with precedence `ORDER BY`), returning `out_owner = GetSessionUser()` and `out_name = row[0]`.
     - When `!use_user_views`: query `all_objects` emitting exact `owner = :1` when `IsUppercaseIdentifier(schema)` and exact `object_name = :k` when `IsUppercaseIdentifier(object)`.
   - **`OracleCatalogState::GetRealSchemaName(const string &name)`**:
     - Fast path: if `IsSessionUserOwner(name)`, return `name` immediately with zero RTTs.
     - Otherwise query `all_users`, using exact `WHERE username = :1` when `IsUppercaseIdentifier(name)` instead of `(username = :1 OR username = UPPER(:2))`.

## Edge Cases & Error Semantics

- **`ATTACH ... (current_schema 'OTHER')` safety**: `session_user` stores `SYS_CONTEXT('USERENV', 'SESSION_USER')` while `current_schema` keeps `'OTHER'`. `IsSessionUserOwner("OTHER")` returns `false`, so queries against `OTHER` always target `all_*` views rather than `user_*` views.
- **Mixed-case quoted Oracle identifiers**: Identifiers such as `"MyTable"` fail `IsUppercaseIdentifier` (`StringUtil::Upper("MyTable") != "MyTable"`), so they retain exact `(col = :1 OR col = UPPER(:2))` with exact-match-first `ORDER BY CASE` precedence.
- **Non-subpartitioned partitioned tables**: Oracle reports `subpartitioning_type = 'NONE'` in `all_part_tables` / `user_part_tables`; skipping the two subpartition dictionary queries saves two RTTs while leaving `subpartition_keys` and `subpartition_names` empty identically to before.
- **256-row metadata fetch partial batches**: `QueryWithStringBinds` already extracts all `OCI_ATTR_ROWS_FETCHED` rows before breaking on `OCI_NO_DATA`, so 1-row `DUAL` queries and 20-row table queries return exact row counts without extra fetches.
- **Definition order**: Define new `OracleCatalogState` methods in `src/storage/oracle_catalog.cpp` matching their declaration order in `src/include/oracle_catalog_state.hpp` per `cpp-code`.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean C++17 build, `clang-format` and `clang-tidy` exit `0` |
| Offline schema & attach unit tests | `./build/release/test/unittest "test/unit_tests/oracle/test_schema_resolution.test"` and `make test-unit` | All unit tests pass without Instant Client installed |
| Live partition, synonym & `current_schema` parity | `test/integration_tests/oracle/{partition_pruning,metadata,schema_resolution}.test` (at chapter checkpoint) | Exact partition metadata, synonym resolution, and `ATTACH (current_schema '...')` behavior with reduced RTTs |

## Verification

```bash
clang-format --dry-run --Werror src/oracle_connection.cpp src/include/oracle_catalog_state.hpp src/storage/oracle_catalog.cpp
make release
make lint
./build/release/test/unittest "test/unit_tests/oracle/test_schema_resolution.test"
make test-unit
```

## Acceptance Criteria

- [x] Maps to R4: `METADATA_FETCH_ROWS` in `src/oracle_connection.cpp` is `256` matching `OCI_ATTR_PREFETCH_ROWS = 256`.
- [x] `OracleCatalogState::InitializeMetadata()` connects once, records `session_user` without overwriting `configured_current_schema`, and detects Oracle version on the same connection.
- [x] `OracleCatalogState::LoadPartitionMetadata()` reuses one `OracleConnection` across all queries and skips subpartition queries when `subpartitioning_type` is `"NONE"` or empty.
- [x] `ListObjects`, `LoadPartitionMetadata`, `GetObjectName`, and `GetRealSchemaName` emit exact equality predicates for uppercase identifiers and use `user_*` views strictly when `owner == session_user`.
- [x] `make release`, `make lint` (`clang-format --dry-run --Werror` + `make tidy-check` offline), and `make test-unit` exit `0`.

## Notes & Discoveries

- Oracle `USER_*` dictionary views (`user_objects`, `user_synonyms`, `user_part_tables`, `user_part_key_columns`, `user_subpart_key_columns`, `user_tab_partitions`, `user_tab_subpartitions`) omit the `owner` / `table_owner` column because all rows implicitly belong to `SESSION_USER`.
- In this sandbox environment, `~/.cache/ccache` is read-only (`CCACHE_DISABLE=1` required for builds) and `make lint`'s DuckDB `format_venv` pip install cannot fetch `black==24.*` offline; verified static analysis using the documented offline equivalent `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && CCACHE_DISABLE=1 make tidy-check` (0 warnings across all 16 files). Live Oracle container integration tests (`partition_pruning`, `metadata`, `schema_resolution`) are deferred to the chapter verification checkpoint.
