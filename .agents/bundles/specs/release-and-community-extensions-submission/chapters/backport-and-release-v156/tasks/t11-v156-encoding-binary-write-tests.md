---
type: Task
id: "backport-and-release-v156:t11"
chapter_id: backport-and-release-v156
title: "Backport UTF-8, NCHAR, and trailing-0x00 binary read/write integration tests to v1.5.6"
description: "Add Polish diacritics, 4-byte emoji, VARCHAR2(N CHAR) boundary, NCHAR/NVARCHAR2/NCLOB, and trailing-0x00 BLOB/RAW/LONG RAW round-trip integration tests to canonical suites on feat/duckdb-v1.5.6."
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
  - "test/integration_tests/oracle/type_conversion.test:450-536"
  - "test/integration_tests/oracle/write.test:260-349"
  - "test/integration_tests/test_write_lobs.test:1-65"
files: []
tests:
  - test/integration_tests/oracle/type_conversion.test
  - test/integration_tests/oracle/write.test
  - test/integration_tests/test_write_lobs.test
estimated_loc: 165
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
tags: [backport, testing, utf8, nchar, blob]
sources:
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Main branch Issue #50 and trailing-0x00 binary test requirements"
  - id: type-conv-test
    resource: "repo:test/integration_tests/oracle/type_conversion.test"
    title: "Read-path type conversion integration suite"
  - id: write-test
    resource: "repo:test/integration_tests/oracle/write.test"
    title: "Batched INSERT integration suite"
  - id: write-lobs-test
    resource: "repo:test/integration_tests/test_write_lobs.test"
    title: "LOB write and read round-trip integration suite"
---

# Backport UTF-8, NCHAR, and trailing-0x00 binary read/write integration tests to v1.5.6

## Objective & Scope Boundary

Backport the UTF-8, `NCHAR`/`NVARCHAR2`/`NCLOB`, and trailing-`0x00` `BLOB`/`RAW`/`LONG RAW` read and write regression tests into the three canonical `test/integration_tests/` files on `feat/duckdb-v1.5.6`[^encoding-spec][^type-conv-test][^write-test][^write-lobs-test]. Do not create standalone `test_*remediation*.test` files and do not edit C++ sources.

## Bounded Read Manifest

- `test/integration_tests/oracle/type_conversion.test:450-536`
- `test/integration_tests/oracle/write.test:260-349`
- `test/integration_tests/test_write_lobs.test:1-65`

## Contracts & Edge Cases

1. **`test/integration_tests/oracle/type_conversion.test`**:
   - Add `utf8_encoding_test` covering Polish diacritics (`'ąśćżźęółć'`, `'ĄŚĆŻŹĘÓŁĆ'`), 4-byte emoji (`'😀🚀🎉'`), `VARCHAR2(10 CHAR)` (40 UTF-8 bytes) and `VARCHAR2(1000 CHAR)` (4000 exact UTF-8 bytes), plus `NCHAR(10)`, `NVARCHAR2(50)`, `CLOB`, and `NCLOB`, asserting equality, `length()`, and `octet_length()` via both attached table scan and `oracle_query()`.
   - Add trailing-`0x00` `RAW` (`HEXTORAW('010200')`, `HEXTORAW('00')`, `HEXTORAW('DEADBEEF00')`) and `LONG RAW` (`HEXTORAW('CAFE00')`) exact byte-length assertions (`3`, `1`, `5`, `3`).
2. **`test/integration_tests/oracle/write.test`**:
   - Add `write_utf8_types` testing `INSERT INTO` round-trips for Polish diacritics, 4-byte emoji, `VARCHAR2(1000 CHAR)`, `NCHAR`, `NVARCHAR2`, and `NCLOB`, plus negative non-finite `TIMESTAMP` (`'infinity'::TIMESTAMP`) rejection.
3. **`test/integration_tests/test_write_lobs.test`**:
   - Add trailing-`0x00` `BLOB` (`'\x01\x02\x00'::BLOB`, `'\x00'::BLOB`, `'\xDE\xAD\xBE\xEF\x00'::BLOB`) write-and-read round-trip assertions verifying exact byte preservation.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Polish diacritics & emoji read/write | `'ąśćżźęółć'`, `'😀🚀🎉'`, `1000`x `'😀'` | Exact UTF-8 bytes (`18`, `12`, `4000`) via scan, `oracle_query`, and `INSERT INTO` |
| `NCHAR`/`NVARCHAR2`/`NCLOB` round-trip | Polish & emoji values | Preserved via `SQLCS_NCHAR` defines and binds |
| Trailing-`0x00` `BLOB`/`RAW`/`LONG RAW` | `010200`, `00`, `DEADBEEF00`, `CAFE00` | Exact `octet_length` (`3`, `1`, `5`, `3`) and byte equality |

## Verification

```bash
make test-unit
```

Live execution of all three files against Oracle 23ai runs under both `env -u NLS_LANG` and `NLS_LANG=POLISH_POLAND.EE8MSWIN1250` in `t15`.

## Acceptance Criteria

- [ ] `type_conversion.test`, `write.test`, and `test_write_lobs.test` include all UTF-8, `NCHAR`, `VARCHAR2(1000 CHAR)`, non-finite timestamp, and trailing-`0x00` binary regressions using public DuckDB SQL surfaces only.
- [ ] All tables created by the tests are dropped cleanly at test end and `make test-unit` stays green.
