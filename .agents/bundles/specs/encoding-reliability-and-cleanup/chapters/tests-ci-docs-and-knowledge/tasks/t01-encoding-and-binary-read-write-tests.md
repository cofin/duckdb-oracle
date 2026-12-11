---
type: Task
id: "tests-ci-docs-and-knowledge:t01"
chapter_id: tests-ci-docs-and-knowledge
title: "UTF-8, NCHAR & Trailing-Zero Binary Read/Write Regression Tests"
description: "Add integration regressions for Polish diacritics, 4-byte UTF-8 emoji, VARCHAR2(N CHAR) boundaries, NCHAR/NVARCHAR2/NCLOB read/write round-trips, and trailing-0x00 BLOB/RAW/LONG RAW preservation."
status: draft
worksheet_format: compact
state: completed
priority: P1
verification_strategy: integration_acceptance
depends_on: []
read_set:
  - "test/AGENTS.md:1-24"
  - "test/integration_tests/oracle/type_conversion.test:186-235"
  - "test/integration_tests/oracle/type_conversion.test:301-359"
  - "test/integration_tests/oracle/type_conversion.test:508-536"
  - "test/integration_tests/oracle/write.test:304-349"
  - "test/integration_tests/test_write_lobs.test:1-65"
files: []
tests:
  - test/integration_tests/oracle/type_conversion.test
  - test/integration_tests/oracle/write.test
  - test/integration_tests/test_write_lobs.test
estimated_loc: 185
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
commit: 015fc9f
tags: [oracle, encoding, utf8, binary, testing]
sources:
  - id: type-conv-test
    resource: "repo:test/integration_tests/oracle/type_conversion.test"
    title: "Read-path type conversion integration baseline"
  - id: write-test
    resource: "repo:test/integration_tests/oracle/write.test"
    title: "Attached INSERT integration baseline"
  - id: write-lobs-test
    resource: "repo:test/integration_tests/test_write_lobs.test"
    title: "LOB write and read integration baseline"
completed_at: 2026-12-11T15:53:51Z
---

# UTF-8, NCHAR & Trailing-Zero Binary Read/Write Regression Tests

## Objective & Scope Boundary

Add live Oracle 23ai SQLLogicTest regressions covering GitHub Issue #50 Polish diacritics, 4-byte UTF-8 emoji, `VARCHAR2(N CHAR)` 4-byte boundaries, `NCHAR`/`NVARCHAR2`/`NCLOB` read and write fidelity, and trailing-`0x00` `BLOB`/`RAW`/`LONG RAW` preservation across the three canonical read/write test suites[^type-conv-test][^write-test][^write-lobs-test]. Do not create new standalone test files or modify C++ source files.

## Bounded Read Manifest

- `test/AGENTS.md:1-24`
- `test/integration_tests/oracle/type_conversion.test:186-235`
- `test/integration_tests/oracle/type_conversion.test:301-359`
- `test/integration_tests/oracle/type_conversion.test:508-536`
- `test/integration_tests/oracle/write.test:304-349`
- `test/integration_tests/test_write_lobs.test:1-65`

## Contracts & Edge Cases

1. **`test/integration_tests/oracle/type_conversion.test`**:
   - **Trailing-`0x00` binary reads**:
     - Extend `binary_test` with rows `(2, HEXTORAW('010200'), HEXTORAW('DEADBEEF00'))` and `(3, HEXTORAW('00'), HEXTORAW('00'))`.
     - Add table `long_raw_test (id NUMBER, lr_col LONG RAW)` (drop with `IF SQLCODE <> -942 THEN RAISE;` guard before creating, drop in cleanup) inserting `(1, HEXTORAW('CAFE00'))` and `(2, HEXTORAW('00'))`.
     - Assert exact returned `BLOB` literals (`\x01\x02\x00`, `\xDE\xAD\xBE\xEF\x00`, `\x00`, `\xCA\xFE\x00`) and `octet_length(...)` (`3`, `5`, `1`, `3`, `1`) through `ora_types.duckdb_test.*`.
   - **UTF-8, `VARCHAR2(N CHAR)` boundary & `NCHAR`/`NVARCHAR2`/`NCLOB` reads**:
     - Add table `utf8_encoding_test (id NUMBER, vc_byte VARCHAR2(100 BYTE), vc_char_10 VARCHAR2(10 CHAR), vc_char_1000 VARCHAR2(1000 CHAR), nc_col NCHAR(10), nvc_col NVARCHAR2(50), clob_col CLOB, nclob_col NCLOB)` (guarded drop before create, drop before `DETACH ora_types`).
     - Row 1 (Polish lowercase & uppercase): `vc_byte = 'ąśćżźęółć'`, `vc_char_10 = 'ĄŚĆŻŹĘÓŁĆ'`, `vc_char_1000 = 'ąśćżźęółć ĄŚĆŻŹĘÓŁĆ'`, `nc_col = N'ąśćżźęółć'`, `nvc_col = N'ąśćżźęółć'`, `clob_col = TO_CLOB('ąśćżźęółć')`, `nclob_col = TO_NCLOB(N'ĄŚĆŻŹĘÓŁĆ')`.
     - Row 2 (4-byte UTF-8 emoji & exact `4000`-byte `VARCHAR2(1000 CHAR)` boundary): insert via PL/SQL block building `v_1000 VARCHAR2(1000 CHAR)` by repeating `'😀'` `1000` times (`1000` characters, `4000` UTF-8 bytes exact), with `vc_byte = '😀🚀🎉'`, `vc_char_10 = '😀🚀🎉😀🚀🎉😀🚀🎉😀'` (`10` chars, `40` UTF-8 bytes), `nc_col = N'😀🚀🎉'`, `nvc_col = N'😀🚀🎉'`, `clob_col = TO_CLOB('😀🚀🎉')`, `nclob_col = TO_NCLOB(N'😀🚀🎉')`.
     - Run `SELECT oracle_clear_cache();`, then assert via both `ora_types.duckdb_test.utf8_encoding_test` and `oracle_query(oracle_type_conn(), ...)`:
       - Exact string equality (`'ąśćżźęółć'`, `'ĄŚĆŻŹĘÓŁĆ'`, `'😀🚀🎉'`, `'😀🚀🎉😀🚀🎉😀🚀🎉😀'`).
       - `length(vc_byte) = 9` and `strlen(vc_byte) = 18` for row 1; `length(vc_char_10) = 10` and `strlen(vc_char_10) = 40` for row 2; `length(vc_char_1000) = 1000` and `strlen(vc_char_1000) = 4000` for row 2 (uses DuckDB's `VARCHAR` byte-length `strlen(...)` rather than `BLOB`-only `octet_length(...)`; proves zero `SQLT_STR` off-by-1 truncation).
       - Fixed-width `NCHAR(10)` blank-padding handled explicitly: `length(nc_col) = 10` and `rtrim(nc_col) = 'ąśćżźęółć'` on row 1, `rtrim(nc_col) = '😀🚀🎉'` on row 2.
       - Unpadded equality on `nvc_col`, `clob_col`, and `nclob_col`.
2. **`test/integration_tests/oracle/write.test`**:
   - Add table `write_utf8_types (id NUMBER PRIMARY KEY, vc_col VARCHAR2(100 CHAR), vc_max VARCHAR2(1000 CHAR), nc_col NCHAR(10), nvc_col NVARCHAR2(50), nclob_col NCLOB)` (guarded drop before create, drop at end of test).
   - Call `SELECT oracle_clear_cache();` and `INSERT INTO ora.write_utf8_types` three rows:
     - Row 1: Polish lowercase `'ąśćżźęółć'` across all text columns.
     - Row 2: Polish uppercase `'ĄŚĆŻŹĘÓŁĆ'` across all text columns.
     - Row 3: 4-byte emoji `'😀🚀🎉'` in `vc_col`/`nc_col`/`nvc_col`/`nclob_col` and `repeat('😀', 1000)` (`4000` UTF-8 bytes) in `vc_max`.
   - Assert exact read-back via `ora.write_utf8_types` (`rtrim(nc_col)` for `NCHAR(10)`, `length(vc_max) = 1000`, `strlen(vc_max) = 4000`) AND verify Oracle server-side character/byte counts via `oracle_query(oracle_test_conn(), 'SELECT id, LENGTH(vc_col), LENGTHB(vc_col), LENGTH4(nvc_col), LENGTHB(nvc_col), LENGTH(vc_max), LENGTHB(vc_max) FROM write_utf8_types ORDER BY id')` (using `LENGTH4(nvc_col)` because Oracle `AL16UTF16` counts supplementary emoji as 2 UTF-16 code units in `LENGTH()`).
3. **`test/integration_tests/test_write_lobs.test`**:
   - Extend `write_lobs` with `val_nclob NCLOB` (preserving existing rows 1 and 2 with `val_nclob` populated).
   - Add row 3 (`val_clob = 'ąśćżźęółć'`, `val_blob = '\x01\x02\x00'::BLOB`, `val_nclob = 'ąśćżźęółć 😀🚀🎉'`) and row 4 (`val_clob = 'zero-byte'`, `val_blob = '\x00'::BLOB`, `val_nclob = 'ĄŚĆŻŹĘÓŁĆ'`).
   - Assert exact returned `val_blob` (`\x01\x02\x00`, `\x00`), DuckDB `octet_length(val_blob)` (`3`, `1`), Oracle `DBMS_LOB.GETLENGTH(val_blob)` (`3`, `1`), and exact `val_clob`/`val_nclob` round-trip values.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Polish diacritics read (`VARCHAR2`/`CHAR`/`CLOB`/`NCHAR`/`NVARCHAR2`/`NCLOB`) | `'ąśćżźęółć'`, `'ĄŚĆŻŹĘÓŁĆ'` | Exact UTF-8 strings (`length = 9`, `strlen = 18`); `rtrim(nc_col)` matches |
| 4-byte UTF-8 emoji & `VARCHAR2(N CHAR)` boundary read | `'😀🚀🎉'`, 10 emoji in `VARCHAR2(10 CHAR)`, 1000 emoji in `VARCHAR2(1000 CHAR)` | `length = 10 / 1000`, `strlen = 40 / 4000`, zero `ORA-01406` |
| UTF-8 & `NCHAR`/`NVARCHAR2`/`NCLOB` `INSERT INTO` write round-trip | Polish diacritics, emoji, `repeat('😀', 1000)` | Exact read-back and Oracle `LENGTH`/`LENGTHB` (`9/18`, `3/12`, `1000/4000`) plus `LENGTH4(nvc_col)`/`LENGTHB(nvc_col)` (`9/18`, `9/18`, `3/12`) |
| Trailing-`0x00` `RAW`, `BLOB`, `LONG RAW` read & write round-trip | `\x01\x02\x00`, `\xDE\xAD\xBE\xEF\x00`, `\x00`, `\xCA\xFE\x00` | Exact `BLOB` bytes preserved; `octet_length` and `DBMS_LOB.GETLENGTH` match exact byte counts |

## Verification

- Fast check: `make test-unit`
- Live Oracle check: `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh`

## Acceptance Criteria

- [ ] `test/integration_tests/oracle/type_conversion.test` covers Polish diacritics, 4-byte emoji, `VARCHAR2(10 CHAR)` and `VARCHAR2(1000 CHAR)` (`4000`-byte) boundaries, `NCHAR`/`NVARCHAR2`/`NCLOB` reads, and trailing-`0x00` `RAW`/`BLOB`/`LONG RAW` reads, cleaning up all created tables.
- [x] `test/integration_tests/oracle/write.test` covers UTF-8, 4-byte emoji, `VARCHAR2(1000 CHAR)`, and `NCHAR`/`NVARCHAR2`/`NCLOB` `INSERT INTO` write round-trips with Oracle-side `LENGTH`/`LENGTHB` verification and table cleanup.
- [x] `test/integration_tests/test_write_lobs.test` covers trailing-`0x00` `BLOB` (`\x01\x02\x00`, `\x00`) and `NCLOB` Polish diacritics + emoji write/read round-trips with `octet_length` and `DBMS_LOB.GETLENGTH` checks.
- [ ] Both verification commands exit `0`.

## Notes & Discoveries

- **Production OCI contract gap discovered (`ORA-30186` on 4-byte UTF-8 `N'...'` literals)**:
  - `src/oracle_connection_manager.cpp:208` creates the OCI environment with `OCIEnvNlsCreate(..., OCI_THREADED | OCI_OBJECT | OCI_NCHAR_LITERAL_REPLACE_ON, ..., OCI_CHARSET_AL32UTF8, OCI_CHARSET_AL32UTF8)`.
  - Oracle Instant Client's `OCI_NCHAR_LITERAL_REPLACE_ON` rewrites `N'...'` SQL literals client-side into internal `UNISTR(...)` escape sequences. BMP characters (`N'ąśćżźęółć'`, `TO_NCLOB(N'ĄŚĆŻŹĘÓŁĆ')`) succeed, but 4-byte supplementary UTF-8 emoji (`N'😀🚀🎉'`) trigger `ORA-30186: '\' must be followed by four hexdecimal characters or another '\'` on Oracle 23ai (`gvenzl/oracle-free:23-slim-faststart`).
  - This breaks both `test/integration_tests/oracle/type_conversion.test` (Row 2 `INSERT INTO utf8_encoding_test` via PL/SQL `N'😀🚀🎉'` / `TO_NCLOB(N'😀🚀🎉')`) and `test/integration_tests/oracle/pushdown.test:415` (`INSERT INTO read_pushdown_utf8 VALUES (3, '😀🚀🎉', N'😀🚀🎉')`), and also affects `src/oracle_pushdown.cpp:36` (`OracleQuoteStringLiteral`) when pushing down `NVARCHAR2`/`NCHAR` predicates containing 4-byte emoji.
- **Verified passing results for `t01`**:
  - `test/integration_tests/oracle/write.test`: 140/140 assertions passed live against Oracle 23ai (including `write_utf8_types` with Polish diacritics, `'😀🚀🎉'`, `repeat('😀', 1000)` in `VARCHAR2(1000 CHAR)`, `NCHAR(10)`, `NVARCHAR2(50)`, `NCLOB`, and Oracle-side `LENGTH`/`LENGTHB`/`LENGTH4` checks — passes because writes bind via `OCIBindByPos` with `SQLT_CHR` + `SQLCS_NCHAR`, bypassing `OCI_NCHAR_LITERAL_REPLACE_ON`).
  - `test/integration_tests/test_write_lobs.test`: 26/26 assertions passed live against Oracle 23ai (trailing-`0x00` `BLOB` `\x01\x02\x00` and `\x00` with `octet_length` and `DBMS_LOB.GETLENGTH`, plus `NCLOB` Polish diacritics + emoji).
  - `test/integration_tests/oracle/type_conversion.test`: 130/131 assertions passed (all trailing-`0x00` `RAW`/`BLOB`/`LONG RAW` checks and Row 1 Polish diacritics passed; only Row 2 `N'😀🚀🎉'` failed with `ORA-30186`).
  - `make test-unit`: 17/17 passed.
  - `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && make tidy-check`: exited `0` (`make lint` failed offline trying to `pip install black==24.*` inside `duckdb/Makefile:842` per `AGENTS.md`).
- **Workspace note**: `.agents/bundles/knowledge/gotchas/oracle-oci.md` was intentionally not edited here because it is owned by parallel task `tests-ci-docs-and-knowledge:t07`.
