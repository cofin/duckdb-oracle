---
type: Task
id: "backport-and-release-v156:t12"
chapter_id: backport-and-release-v156
title: "Backport pushdown, streaming JSON, and current_schema cache-clear integration tests to v1.5.6"
description: "Add NVARCHAR2 N'...' and NLS_SORT=BINARY pushdown tests, update streaming.test for working 64KB JSON_SERIALIZE with >65535B overflow check, and add ATTACH current_schema persistence across oracle_clear_cache on feat/duckdb-v1.5.6."
worksheet_format: compact
status: draft
state: pending
priority: P1
verification_strategy: integration_acceptance
depends_on:
  - "backport-and-release-v156:t06"
  - "backport-and-release-v156:t07"
  - "backport-and-release-v156:t08"
read_set:
  - "test/integration_tests/oracle/pushdown.test:330-398"
  - "test/integration_tests/oracle/streaming.test:160-210"
  - "test/integration_tests/oracle/schema_resolution.test:190-254"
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
created_at: 2026-12-11T02:40:00Z
commit: null
tags: [backport, testing, pushdown, streaming, catalog]
sources:
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Main branch pushdown, JSON streaming, and schema cache test requirements"
  - id: pushdown-test
    resource: "repo:test/integration_tests/oracle/pushdown.test"
    title: "Filter and projection pushdown integration suite"
  - id: streaming-test
    resource: "repo:test/integration_tests/oracle/streaming.test"
    title: "Bounded streaming and JSON serialization integration suite"
  - id: schema-test
    resource: "repo:test/integration_tests/oracle/schema_resolution.test"
    title: "Attached schema resolution and cache-clear integration suite"
---

# Backport pushdown, streaming JSON, and current_schema cache-clear integration tests to v1.5.6

## Objective & Scope Boundary

Backport the pushdown (`NVARCHAR2` `N'...'` literals and binary UTF-8 ordering under `NLS_SORT = 'BINARY'`), 64KB `JSON_SERIALIZE` streaming, and `ATTACH ... (current_schema '...')` cache-clear regressions to `feat/duckdb-v1.5.6`[^encoding-spec][^pushdown-test][^streaming-test][^schema-test]. Do not modify C++ files.

## Bounded Read Manifest

- `test/integration_tests/oracle/pushdown.test:330-398`
- `test/integration_tests/oracle/streaming.test:160-210`
- `test/integration_tests/oracle/schema_resolution.test:190-254`

## Contracts & Edge Cases

1. **`test/integration_tests/oracle/pushdown.test`**:
   - Add `NVARCHAR2` equality, range (`<`/`>`/`BETWEEN`), and `LIKE` (`prefix`, `suffix`, `contains`) tests with Polish diacritics (`'ąśćżźęółć'`, `'b'`), verifying `oracle_debug_last_query()` emits `N'...'` literals and `'b' < 'ą'` matches DuckDB binary UTF-8 collation under `NLS_SORT = 'BINARY'`.
2. **`test/integration_tests/oracle/streaming.test`**:
   - Update the 64000-byte JSON test (which previously expected `ORA-40478` because `V$INSTANCE` failure skipped `PRODUCT_COMPONENT_VERSION`) so the 64000-byte JSON payload succeeds via `JSON_SERIALIZE(... RETURNING CLOB)`, and add a `> 65535`-byte JSON row (`68014` bytes via PL/SQL `CLOB`) asserting the bounded fetch buffer error (`FP-OCI-02`).
3. **`test/integration_tests/oracle/schema_resolution.test`**:
   - Add an `ATTACH ... (current_schema 'SYS')` regression confirming the pinned schema survives `SELECT oracle_clear_cache();` rather than reverting to `DUCKDB_TEST`.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| `NVARCHAR2` pushdown & binary collation | `WHERE nvc_col = 'ąśćżźęółć'`, `WHERE nvc_col > 'b'` | Emits `N'...'`; `'ą'` sorts after `'b'` consistently under both unset and Polish `NLS_LANG` |
| 64000B vs 68014B JSON streaming | `SELECT json_col` | 64000B succeeds; 68014B raises bounded fetch buffer error |
| `current_schema` across cache clear | `ATTACH ... (current_schema 'SYS')`, `oracle_clear_cache()` | Pinned schema `SYS` remains active |

## Verification

```bash
make test-unit
```

Live execution of all three files against Oracle 23ai runs under both `env -u NLS_LANG` and `NLS_LANG=POLISH_POLAND.EE8MSWIN1250` in `t15`.

## Acceptance Criteria

- [ ] `pushdown.test`, `streaming.test`, and `schema_resolution.test` include all backported regressions using public DuckDB SQL surfaces only.
- [ ] All temporary Oracle test tables are cleaned up and `make test-unit` exits `0`.
