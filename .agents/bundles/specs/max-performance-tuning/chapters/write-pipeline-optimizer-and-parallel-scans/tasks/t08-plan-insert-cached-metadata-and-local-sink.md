---
type: Task
id: "write-pipeline-optimizer-and-parallel-scans:t08"
chapter_id: write-pipeline-optimizer-and-parallel-scans
title: "Wire cached PlanInsert column metadata and OracleInsertLocalState off-lock chunk formatting"
description: "Pass OracleTableEntry::GetColumnMetadata() from OracleCatalog::PlanInsert into PhysicalOracleInsert and OracleWriteBindData, and store OracleWriteLocalState inside OracleInsertLocalState so PhysicalOracleInsert::Sink formats chunks outside sink_lock."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on:
  - "write-pipeline-optimizer-and-parallel-scans:t05"
read_set:
  - "src/include/oracle_insert.hpp:1-46"
  - "src/storage/oracle_insert.cpp:1-94"
  - "src/storage/oracle_schema_entry.cpp:451-481"
  - "src/include/oracle_table_entry.hpp:19-41"
  - "src/include/oracle_write.hpp:13-90"
  - "src/storage/oracle_write.cpp:440-465"
files:
  - src/include/oracle_insert.hpp
  - src/storage/oracle_insert.cpp
  - src/storage/oracle_schema_entry.cpp
  - src/include/oracle_write.hpp
  - src/storage/oracle_write.cpp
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
created_at: 2026-12-11T01:56:26Z
updated_at: 2026-12-11T01:56:26Z
commit: d90772d
sources:
  - id: oracle-insert-hdr
    resource: repo:src/include/oracle_insert.hpp::PhysicalOracleInsert
    title: "PhysicalOracleInsert operator header"
  - id: oracle-insert
    resource: repo:src/storage/oracle_insert.cpp::PhysicalOracleInsert::Sink
    title: "PhysicalOracleInsert sink lifecycle and local state"
  - id: schema-entry
    resource: repo:src/storage/oracle_schema_entry.cpp::OracleCatalog::PlanInsert
    title: "Attached catalog PlanInsert lowering seam"
  - id: oracle-write-hdr
    resource: repo:src/include/oracle_write.hpp::OracleWriteBindData
    title: "Write bind data and local formatting state"
tags: [oracle, insert, write, metadata, performance]
completed_at: 2026-12-11T17:17:39Z
---

# Wire cached PlanInsert column metadata and OracleInsertLocalState off-lock chunk formatting

## Objective & Scope Boundary

Connect `OracleCatalog::PlanInsert` and `PhysicalOracleInsert` directly to `t03`/`t05`'s cached write metadata and off-lock formatting APIs. Pass a copy of `OracleTableEntry::GetColumnMetadata()` into `PhysicalOracleInsert` so attached `INSERT INTO` eliminates the per-`INSERT` `all_tab_columns` / `all_vec_columns` RTT, and hold `OracleWriteLocalState` inside `OracleInsertLocalState` so `PhysicalOracleInsert::Sink` runs `OracleWritePrepareChunk` outside `sink_lock` before calling `OracleWriteSinkFormatted`[^oracle-insert-hdr][^oracle-insert][^schema-entry][^oracle-write-hdr].

Out of scope: modifying `OracleSchemaEntry::Scan` or `OracleCatalog::Initialize` in `src/storage/oracle_schema_entry.cpp` (completed in Chapter 1), or changing write batching/async execute logic in `src/storage/oracle_write.cpp` (completed in `t05`; only retire dead `OracleWriteSink(...)` once `PhysicalOracleInsert::Sink` no longer calls it).

## Bounded Read Manifest

- `"src/include/oracle_insert.hpp:1-46"`
- `"src/storage/oracle_insert.cpp:1-94"`
- `"src/storage/oracle_schema_entry.cpp:451-481"`
- `"src/include/oracle_table_entry.hpp:19-41"`
- `"src/include/oracle_write.hpp:13-90"`

## Symbol & Signature Contracts

1. In `src/include/oracle_insert.hpp`:
   - Update `PhysicalOracleInsert` constructor to accept defaulted cached metadata:
     ```cpp
     PhysicalOracleInsert(PhysicalPlan &physical_plan, vector<LogicalType> types, string schema_name, string table_name,
                          string connection_string, string wallet_path, OracleSettings settings,
                          vector<string> column_names, vector<LogicalType> column_types, idx_t estimated_cardinality,
                          vector<OracleColumnMetadata> cached_column_metadata = {});
     ```
   - Add private data member `vector<OracleColumnMetadata> cached_column_metadata;` preserving `public:` -> `private:` ordering per `cpp-code`.
2. In `src/storage/oracle_insert.cpp`:
   - Include `"oracle_insert.hpp"` first per `cpp-code`.
   - Extend `OracleInsertLocalState`:
     ```cpp
     struct OracleInsertLocalState : public LocalSinkState {
         OracleWriteLocalState write_local_state;
     };
     ```
   - Update `PhysicalOracleInsert` constructor initializer list to move `cached_column_metadata_p`.
   - In `PhysicalOracleInsert::GetGlobalSinkState`: copy `bind_data->cached_column_metadata = cached_column_metadata;` BEFORE calling `PrepareOracleWriteBindData(*bind_data);`.
   - In `PhysicalOracleInsert::Sink`:
     - Extract `auto &gstate = input.global_state.Cast<OracleInsertGlobalState>();` and `auto &lstate = input.local_state.Cast<OracleInsertLocalState>();`.
     - Guard explicit transactions (`RejectOracleWriteInExplicitTransaction(context.client)` happens inside `OracleWriteSinkFormatted`, and call it before `OracleWritePrepareChunk` so explicit-transaction errors fire immediately even on malformed chunks).
     - Call `OracleWritePrepareChunk(context.client, *gstate.bind_data, lstate.write_local_state, chunk);` OUTSIDE `sink_lock` (wrapping in `try/catch` that calls `gstate.gstate->RollbackUncommitted()` on error so partial earlier batches roll back cleanly if a later chunk has a non-finite timestamp or `NaN` for `NUMBER`).
     - Call `OracleWriteSinkFormatted(context, *gstate.bind_data, *gstate.gstate, lstate.write_local_state);`.
     - Increment `gstate.insert_count.fetch_add(chunk.size(), std::memory_order_relaxed);`.
   - Keep `PhysicalOracleInsert::GetDataInternal` calling `chunk.SetChildCardinality(1);`.
3. In `src/storage/oracle_schema_entry.cpp`:
   - In `OracleCatalog::PlanInsert`: pass `oracle_table.GetColumnMetadata()` as the final argument to `planner.Make<PhysicalOracleInsert>(...)`.
   - Leave all other functions in `src/storage/oracle_schema_entry.cpp` untouched.
4. In `src/include/oracle_write.hpp` and `src/storage/oracle_write.cpp`:
   - Now that `PhysicalOracleInsert::Sink` (its sole caller) invokes `OracleWritePrepareChunk` and `OracleWriteSinkFormatted` directly, remove the dead `OracleWriteSink(...)` compatibility wrapper from both files (`CPP-05`).

## Edge Cases & Error Semantics

- **Formatting failure on chunk 2 after chunk 1 flushed**: if `OracleWritePrepareChunk` throws `InvalidInputException` (e.g., `NaN` into `NUMBER` or non-finite `TIMESTAMP` or `> 65535B` string) on chunk 2, the `catch (...)` block in `PhysicalOracleInsert::Sink` calls `gstate.gstate->RollbackUncommitted()` before rethrowing so the `INSERT` remains statement-atomic.
- **Partial column `INSERT INTO ora.t (a, c)`**: `PlanInsert` runs `planner.ResolveDefaultsProjection(op, *plan)` and passes all physical table columns in `col_names` along with `oracle_table.GetColumnMetadata()`, matching 1:1 with zero `all_tab_columns` RTTs.
- **Explicit DuckDB transaction block (`BEGIN; INSERT INTO ora.t ...`)**: still rejected immediately with `InvalidInputException` before touching Oracle.
- **`oracle_insert.cpp` `insert_count` source return**: preserves `chunk.SetChildCardinality(1)` (`DuckDB 2.0` invariant).

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean compile, `clang-format` and `clang-tidy` exit `0` |
| Offline unit suite | `make test-unit` | All unit tests pass without Instant Client installed |
| Attached `INSERT` metadata elimination | `INSERT INTO ora.tbl VALUES (...)` after `oracle_clear_cache()` + table warm-up | Zero `all_tab_columns` / `all_vec_columns` RTTs during `INSERT` (live in Chapter 3) |
| Statement-atomic formatting error | Multi-chunk `INSERT` with `NaN` on later chunk targeting `NUMBER` | Rolls back earlier batches cleanly and throws `InvalidInputException` (live in Chapter 3) |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_insert.hpp src/storage/oracle_insert.cpp src/storage/oracle_schema_entry.cpp src/include/oracle_write.hpp src/storage/oracle_write.cpp && make lint`
- Build and offline unit checks: `make release && make test-unit`

## Acceptance Criteria

- [ ] `OracleCatalog::PlanInsert` passes `oracle_table.GetColumnMetadata()` into `PhysicalOracleInsert`, which forwards it to `OracleWriteBindData::cached_column_metadata` before `PrepareOracleWriteBindData`.
- [ ] `OracleInsertLocalState` owns `OracleWriteLocalState`, `PhysicalOracleInsert::Sink` runs `OracleWritePrepareChunk` outside `sink_lock` with statement-atomic rollback on exception before invoking `OracleWriteSinkFormatted`, and dead `OracleWriteSink(...)` is deleted from `src/include/oracle_write.hpp` and `src/storage/oracle_write.cpp`.
- [ ] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Verified offline build (`CCACHE_DISABLE=1 make release`), offline unit tests (`make test-unit`: 17 passed, 0 skipped), `clang-format --dry-run --Werror` on all owned and repo sources, and `CCACHE_DISABLE=1 make tidy-check` (16/16 files clean).
- `make lint` invokes DuckDB's `format_venv` pip download (`black==24.*`), which fails in the offline sandbox; used `clang-format --dry-run --Werror ... && CCACHE_DISABLE=1 make tidy-check` per `AGENTS.md`.
- Live Oracle verification for attached `INSERT` metadata elimination and multi-chunk statement-atomic rollback on formatting errors is deferred to Chapter 3 integration tests.
