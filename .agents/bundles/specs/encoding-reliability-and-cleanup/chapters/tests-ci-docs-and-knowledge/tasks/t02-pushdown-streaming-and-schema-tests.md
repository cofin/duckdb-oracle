---
type: Task
id: "tests-ci-docs-and-knowledge:t02"
chapter_id: tests-ci-docs-and-knowledge
title: "Pushdown, Streaming JSON & Attached Schema Persistence Regression Tests"
description: "Add NVARCHAR2 N'...' and binary-collation UTF-8 pushdown regressions, update streaming.test for JSON_SERIALIZE bounds, and add ATTACH current_schema persistence tests across oracle_clear_cache()."
status: draft
worksheet_format: compact
state: pending
priority: P1
verification_strategy: integration_acceptance
depends_on: []
read_set:
  - "test/AGENTS.md:1-24"
  - "test/integration_tests/oracle/pushdown.test:64-96"
  - "test/integration_tests/oracle/pushdown.test:345-398"
  - "test/integration_tests/oracle/partition_pruning.test:115-135"
  - "test/integration_tests/oracle/streaming.test:163-210"
  - "test/integration_tests/oracle/schema_resolution.test:195-254"
  - "src/oracle_scan.cpp:700-722"
  - "src/storage/oracle_schema_entry.cpp:312-358"
files: []
tests:
  - test/integration_tests/oracle/pushdown.test
  - test/integration_tests/oracle/streaming.test
  - test/integration_tests/oracle/schema_resolution.test
estimated_loc: 155
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
generated:
  by: "agent:bb-planner"
  at: "2026-12-11T01:16:07Z"
created_at: "2026-12-11T01:16:07Z"
commit: null
tags: [oracle, pushdown, streaming, catalog, testing]
sources:
  - id: pushdown-test
    resource: "repo:test/integration_tests/oracle/pushdown.test"
    title: "Filter and projection pushdown integration baseline"
  - id: streaming-test
    resource: "repo:test/integration_tests/oracle/streaming.test"
    title: "Bounded streaming and JSON serialization integration baseline"
  - id: schema-test
    resource: "repo:test/integration_tests/oracle/schema_resolution.test"
    title: "Schema resolution and cache clearing integration baseline"
  - id: oracle-scan
    resource: "repo:src/oracle_scan.cpp:700-722"
    title: "Bounded fetch buffer truncation error strings"
---

# Pushdown, Streaming JSON & Attached Schema Persistence Regression Tests

## Objective & Scope Boundary

Add integration regressions for UTF-8 and `NVARCHAR2` `N'...'` predicate pushdown under `NLS_SORT = 'BINARY'`, update `streaming.test` for working `JSON_SERIALIZE(... RETURNING CLOB)` (`<= 65535` bytes succeeds, `> 65535` bytes errors with the bounded-buffer diagnostic), and verify `ATTACH ... (current_schema '...')` persists across `oracle_clear_cache()`[^pushdown-test][^streaming-test][^schema-test]. Do not create new standalone test files or modify C++ source files.

## Bounded Read Manifest

- `test/AGENTS.md:1-24`
- `test/integration_tests/oracle/pushdown.test:64-96`
- `test/integration_tests/oracle/pushdown.test:345-398`
- `test/integration_tests/oracle/partition_pruning.test:115-135`
- `test/integration_tests/oracle/streaming.test:163-210`
- `test/integration_tests/oracle/schema_resolution.test:195-254`
- `src/oracle_scan.cpp:700-722`
- `src/storage/oracle_schema_entry.cpp:312-358`

## Contracts & Edge Cases

1. **`test/integration_tests/oracle/pushdown.test`**:
   - Before `DETACH ora_pushdown_on` / `ora_pushdown_off`, create table `read_pushdown_utf8 (id NUMBER(10), vc_col VARCHAR2(100 CHAR), nvc_col NVARCHAR2(100))` (guarded drop before create, drop before cleanup) with 4 rows:
     - `(1, 'ąśćżźęółć', N'ąśćżźęółć')`
     - `(2, 'b_ascii', N'b_ascii')`
     - `(3, '😀🚀🎉', N'😀🚀🎉')`
     - `(4, 'ĄŚĆŻŹĘÓŁĆ', N'ĄŚĆŻŹĘÓŁĆ')`
   - Run `SELECT oracle_clear_cache();`.
   - Assert exact result parity between `ora_pushdown_on` and `ora_pushdown_off` (calling `oracle_debug_last_query()` immediately after each `ora_pushdown_on` query before running the corresponding `ora_pushdown_off` query so the recorded SQL is not overwritten):
     - `WHERE vc_col = 'ąśćżźęółć'` -> row `1`
     - `WHERE nvc_col = 'ąśćżźęółć'` -> row `1` (immediately assert `SELECT CASE WHEN contains(oracle_debug_last_query(), 'N''ąśćżźęółć''') THEN 1 ELSE 0 END;` returns `1`)
     - `WHERE nvc_col = '😀🚀🎉'` -> row `3`
     - `WHERE nvc_col IN ('ąśćżźęółć', '😀🚀🎉') ORDER BY id` -> rows `1, 3`
     - `WHERE nvc_col LIKE 'ąść%' ORDER BY id` -> row `1` (immediately assert `contains(oracle_debug_last_query(), 'LIKE N''ąść%''')` returns `1`)
     - `WHERE nvc_col LIKE 'ą%ć' ORDER BY id` -> row `1` (exercises the `'~~'` branch of `TryExtractLike`; immediately assert `contains(oracle_debug_last_query(), 'LIKE N''ą%ć''')` returns `1`)
     - `WHERE prefix(nvc_col, 'ąść')` -> row `1` (immediately assert `contains(oracle_debug_last_query(), 'LIKE N''ąść%''')` returns `1`) and `WHERE contains(nvc_col, 'żźę')` -> row `1` (immediately assert `contains(oracle_debug_last_query(), 'LIKE N''%żźę%''')` returns `1`)
     - Binary UTF-8 ordering checks (guarding against linguistic `NLS_SORT = 'POLISH'` where `'ą' < 'b'`):
       - `WHERE vc_col > 'b_ascii' ORDER BY id` -> rows `1, 3, 4` on both `ora_pushdown_on` and `ora_pushdown_off`
       - `WHERE vc_col < 'b_ascii' ORDER BY id` -> `0` rows (`SELECT COUNT(*)`) on both `ora_pushdown_on` and `ora_pushdown_off`
       - `WHERE nvc_col BETWEEN 'ĄŚĆŻŹĘÓŁĆ' AND '😀🚀🎉' ORDER BY id` -> rows `1, 3, 4` on both `ora_pushdown_on` and `ora_pushdown_off`.
2. **`test/integration_tests/oracle/streaming.test`**:
   - Confirm lines 190-195 (updated in Chapter 2 `t03`) assert `query I` returning `64000` for `id = 2` (`64000`-byte JSON payload, total `64014 <= 65535` bytes).
   - Insert row `id = 3` (`68014` bytes `> 65535` bytes) server-side via `oracle_execute` using a PL/SQL `CLOB` loop (`17` iterations appending `TO_CLOB(RPAD('x', 4000, 'x'))` between `TO_CLOB('{"payload":"')` and `TO_CLOB('"}')`, then `INSERT INTO streaming_json_docs (id, payload) VALUES (3, JSON(v_payload));`) so the write does not hit DuckDB's `65535`-byte `INSERT` bind cap.
   - Assert `statement error` on `SELECT LENGTH(payload->>'payload') FROM ora_streaming.duckdb_test.streaming_json_docs WHERE id = 3;` matching `bounded fetch buffer` (covers both `src/oracle_scan.cpp:709` and `src/oracle_scan.cpp:714`)[^oracle-scan].
3. **`test/integration_tests/oracle/schema_resolution.test`**:
   - After Test 18 (before dropping `schema_test_table1` and `schema_test_table2`), add Test 19 verifying `ATTACH ... (current_schema 'SYS')` survives `oracle_clear_cache()`:
     - Set `oracle_use_current_schema = true;` and `oracle_lazy_schema_loading = true;`.
     - `ATTACH '' AS ora_pinned (TYPE oracle, SECRET oracle_schema_test, current_schema 'SYS');`
     - Before cache clear: assert `SELECT schema_name FROM duckdb_schemas() WHERE database_name = 'ora_pinned' ORDER BY schema_name;` returns `SYS` and `main`, and `SELECT COUNT(*) FROM ora_pinned.dual;` returns `1`.
     - Execute `SELECT oracle_clear_cache();`.
     - After cache clear: assert `SELECT schema_name FROM duckdb_schemas() WHERE database_name = 'ora_pinned' ORDER BY schema_name;` still returns `SYS` and `main` (not `DUCKDB_TEST`), `SELECT COUNT(*) FROM ora_pinned.dual;` still returns `1`, and `SELECT COUNT(*) FROM ora_pinned.schema_test_table1;` returns `statement error` (proving `current_schema` stayed pinned to `SYS`).
     - `DETACH ora_pinned;`.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| `NVARCHAR2` `N'...'` pushdown | `WHERE nvc_col = 'ąśćżźęółć'`, `LIKE 'ąść%'`, `LIKE 'ą%ć'`, `IN`, `prefix`, `contains` | Matches `ora_pushdown_off`; `oracle_debug_last_query()` contains `N'ąśćżźęółć'`, `LIKE N'ąść%'`, `LIKE N'ą%ć'`, and `LIKE N'%żźę%'` |
| Binary UTF-8 range pushdown | `vc_col > 'b_ascii'`, `vc_col < 'b_ascii'`, `nvc_col BETWEEN` | Identical row sets on `ora_pushdown_on` and `ora_pushdown_off` (no Polish linguistic inversion) |
| `JSON_SERIALIZE` bounded fetch | Row 2 (`64014` bytes `<= 65535`), Row 3 (`68014` bytes `> 65535`) | Row 2 returns `64000`; Row 3 raises `bounded fetch buffer` error |
| `ATTACH` `current_schema` persistence | `ATTACH ... (current_schema 'SYS')` + `oracle_clear_cache()` | `duckdb_schemas()` keeps `SYS` + `main`, `ora_pinned.dual` returns `1`, `ora_pinned.schema_test_table1` fails |

## Verification

- Fast check: `make test-unit`
- Live Oracle check: `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh`

## Acceptance Criteria

- [ ] `test/integration_tests/oracle/pushdown.test` verifies Polish diacritics, 4-byte emoji, `NVARCHAR2` `N'...'` SQL pushdown via `oracle_debug_last_query()`, and binary UTF-8 range parity between pushdown on and off.
- [ ] `test/integration_tests/oracle/streaming.test` verifies `64000`-byte JSON succeeds via `JSON_SERIALIZE` and `68014`-byte JSON fails with `bounded fetch buffer`.
- [ ] `test/integration_tests/oracle/schema_resolution.test` verifies `ATTACH ... (current_schema 'SYS')` survives `oracle_clear_cache()` using non-tautological assertions against `DUCKDB_TEST`.
- [ ] Both verification commands exit `0`.
