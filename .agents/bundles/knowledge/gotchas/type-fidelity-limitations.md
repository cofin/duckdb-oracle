---
type: Gotcha
title: Type Fidelity Limitations and Verified Behavior
description: Known precision boundaries, binary SQLT_NUM/SQLT_DAT/OCIDateTime fidelity, UTC TIMESTAMP_TZ pushdown, ICU session-timezone casts, and NVARCHAR2 literal caveats.
x-scope: gotcha
x-domain: oracle
status: stable
tags: [oracle, gotchas, limitations, numeric, timestamps, icu, binary-fetch]
generated:
  by: flow/0.30.1
  at: 2026-11-15T17:29:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T19:45:00Z
    commit: 66879cd
sources:
  - id: num-reg
    resource: repo:src/oracle_type_registry.cpp::NumberLogicalType
    title: Pushdown flag and precision cutoff for NUMBER columns
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveMetadata
    title: Type mapping and pushdown_eligible flags for TIMESTAMP_TZ and TIMESTAMP_LTZ
  - id: write-prepare
    resource: repo:src/storage/oracle_write.cpp::OracleWritePrepareChunk
    title: DOUBLE magnitude overflow, float decimal text formatting, and binary OCIDateTime writes
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::PopulateOracleOutputColumn
    title: Native binary SQLT_NUM, SQLT_DAT, and OCIDateTime decoders with microsecond truncation
  - id: pushdown-const
    resource: repo:src/oracle_pushdown.cpp::ConstantToSQL
    title: UTC TIMESTAMP_TZ pushdown literals and empty-string guard
  - id: pushdown-quote
    resource: repo:src/oracle_pushdown.cpp::TryQuoteOracleStringLiteral
    title: NVARCHAR2 ASCII N'...' and non-ASCII UNISTR('...') literal formatting during filter pushdown
  - id: oci-env-nchar
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv
    title: OCIEnvNlsCreate AL32UTF8 environment initialization without OCI_NCHAR_LITERAL_REPLACE_ON
  - id: parallel-scn
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: Snapshot-consistent AS OF SCN parallel scan planner and ORA-01466 fallback
---

# Type Fidelity Limitations and Verified Behavior

<!-- truth: start -->
- Setting `oracle_number_as = 'VARCHAR'` disables Oracle filter pushdown (`pushdown_eligible = false`) so comparisons follow DuckDB string ordering locally instead of mismatched numeric SQL predicates[^num-reg].
- Fixed-scale `NUMBER` scans decode Oracle's native base-100 `SQLT_NUM` binary format directly into DuckDB `DECIMAL`, rejecting non-finite Oracle sentinels and out-of-precision values. Passing DuckDB `FLOAT` into an Oracle `FLOAT` column widens to `DOUBLE` before `OracleWritePrepareChunk`, and doubles above $10^{126}$ fail with `ORA-01426`[^type-conv][^write-prepare].
- Native binary temporal paths decode `SQLT_DAT` (7-byte Oracle `DATE`) and `OCIDateTime` (`SQLT_TIMESTAMP`, `SQLT_TIMESTAMP_TZ`, `SQLT_TIMESTAMP_LTZ`) directly on read, and bind via `OCIDateTimeConstruct` on write. Fractional seconds past 6 digits (`TIMESTAMP(7..9)`) truncate to DuckDB microseconds[^type-conv][^write-prepare].
- `OracleTypeRegistry` marks `TIMESTAMP WITH TIME ZONE` and `TIMESTAMP WITH LOCAL TIME ZONE` as `pushdown_eligible = true` (`LogicalType::TIMESTAMP`), pushing UTC literals as `TIMESTAMP 'YYYY-MM-DD HH:MM:SS.ffffff +00:00'`[^type-reg][^pushdown-const]. Bare DuckDB `TIMESTAMPTZ` literals trigger ICU's session-timezone `TIMESTAMPTZ -> TIMESTAMP` cast and block pushdown.
- `OCIEnvNlsCreate` omits `OCI_NCHAR_LITERAL_REPLACE_ON` because Instant Client 23.6 rejects supplementary UTF-8 (`> U+FFFF`) with `ORA-30186`. Non-ASCII `NVARCHAR2`/`NCHAR` predicates emit `UNISTR(...)` UTF-16 surrogate pairs instead[^oci-env-nchar][^pushdown-quote].
<!-- truth: end -->

## Numeric Precision & Binary `SQLT_NUM` Caveats

- **Default `oracle_number_as = 'DOUBLE'`**: Unconstrained `NUMBER` defaults to `DOUBLE` (53-bit significand) for backward compatibility. Integers above $2^{53}$ or base-10 fractions needing >15 digits lose precision unless `oracle_number_as` is `'DECIMAL(p,s)'` or `'VARCHAR'`[^num-reg].
- **Native Binary `SQLT_NUM` Decoding**: Fixed-precision `DECIMAL` columns define `SQLT_NUM` (21-byte Oracle base-100 format) and decode directly via `DecodeOracleBinaryNumber` without string formatting[^type-conv]. Non-finite Oracle `NUMBER` sentinels (`0x00`, `0xFF 0x65`) or values exceeding target `DECIMAL(width, scale)` raise conversion errors.
- **`VARCHAR` Pushdown Asymmetry**: Mapping unconstrained `NUMBER` to `'VARCHAR'` sets `pushdown_eligible = false` so DuckDB filters strings locally rather than pushing `'9' < '20'` against numeric Oracle columns[^num-reg].
- **Fixed `ATTACH` Setting Snapshot**: Attached `OracleTableEntry` definitions capture `state->settings.number_as` during `ATTACH`. Changing `oracle_number_as` later with `SET` affects `oracle_query`, `oracle_scan`, and new attachments, not existing catalogs.
- **DuckDB `FLOAT` Binder Widening**: Oracle `FLOAT` columns expose `LogicalType::DOUBLE` in DuckDB, so inserting a DuckDB `FLOAT` widens `FLOAT -> DOUBLE` before `OracleWritePrepareChunk` runs[^write-prepare]. Pass `DOUBLE` or `DECIMAL` literals directly to avoid 32-bit rounding noise.
- **Oracle `NUMBER` Magnitude Upper Bound**: Values like `1e20` and `1e-7` bind via `SQLT_CHR` shortest decimal text in Oracle 23ai. Binary doubles exceeding Oracle `NUMBER`'s exponent limit (~$10^{126}$, such as `1e300`) raise `ORA-01426` during `OCIStmtExecute` and roll back atomically[^write-prepare].

## Temporal Binary Paths, UTC Pushdown & ICU Session-Timezone Behavior

- **Native Binary `SQLT_DAT` & `OCIDateTime` Paths**: Scans define Oracle `DATE` as 7-byte `SQLT_DAT` (`DecodeOracleBinaryDate`) and `TIMESTAMP`/`TZ`/`LTZ` as `OCIDateTime` descriptors (`DecodeOracleDateTime` via `OCIDateTimeGetDate`, `OCIDateTimeGetTime`, and `OCIDateTimeGetTimeZoneOffset`)[^type-conv]. Writes bind `DATE` as `SQLT_ODT` and `TIMESTAMP`/`TZ`/`LTZ` via pre-allocated `OCIDateTimeArray` and `OCIDateTimeConstruct` with `"+00:00"` for zoned types[^write-prepare]. Both directions apply symmetric astronomical/historical BC year conversion (`duck_year = oracle_year < 0 ? oracle_year + 1 : oracle_year`; `oracle_year = duck_year <= 0 ? duck_year - 1 : duck_year`), rejecting write years outside Oracle's `-4712..9999` range (excluding year `0`).
- **`TIMESTAMP(7..9)` Microsecond Truncation**: DuckDB `TIMESTAMP` stores microseconds. Oracle fractional seconds past 6 digits truncate (`fsec / 1000`) on binary read and scale (`micros * 1000`) on binary write[^type-conv][^write-prepare].
- **UTC Session Normalization & Pushdown**: `OracleConnectionManager::CreateConnection` sets session `TIME_ZONE = '+00:00'` and `NLS_TIMESTAMP_TZ_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FFTZH:TZM'` (no space before offset). Both `TIMESTAMP WITH TIME ZONE` and `TIMESTAMP WITH LOCAL TIME ZONE` map to UTC-normalized `LogicalType::TIMESTAMP` with `pushdown_eligible = true`[^type-reg]. `ConstantToSQL` emits `TIMESTAMP 'YYYY-MM-DD HH:MM:SS.ffffff +00:00'` for zoned predicates[^pushdown-const].
- **Session `TIME_ZONE` Effects**: Because session `TIME_ZONE` is pinned to `'+00:00'`, Oracle SQL expressions using `CURRENT_DATE`, `CURRENT_TIMESTAMP`, or `LOCALTIMESTAMP` evaluate in UTC, and source offsets normalize to UTC instants (`SYS_EXTRACT_UTC`).
- **ICU `TIMESTAMPTZ -> TIMESTAMP` Session-Timezone Caveat**: Because Oracle zoned timestamp columns expose DuckDB `LogicalType::TIMESTAMP`, passing a bare DuckDB `TIMESTAMPTZ` literal in a `WHERE` filter or `INSERT` triggers DuckDB's implicit `TIMESTAMPTZ -> TIMESTAMP` cast (`ICUToNaiveTimestamp` when `icu` is loaded). That cast converts the instant into the host/session `TZ` wall-clock time instead of UTC and wraps the column or literal in a `BoundCastExpression` that blocks Oracle filter pushdown[^type-reg][^pushdown-const]. Compare with UTC `TIMESTAMP` literals in predicates, use `timezone('UTC', TIMESTAMPTZ '...')` when inserting zoned literals, and format reads directly with `strftime(...)` rather than casting back to `TIMESTAMPTZ`.

## Character Encoding & `NVARCHAR2` Literal Caveats

- **Supplementary UTF-8 (`> U+FFFF`) in `N'...'` Literals (`ORA-30186` Avoidance)**: Under Oracle Instant Client 23.6 (`libclntsh.so.23.1`), enabling `OCI_NCHAR_LITERAL_REPLACE_ON` makes the client pre-scanner fail with `ORA-30186` on 4-byte UTF-8 characters such as `U+1F600`.
- **`UNISTR(...)` Pushdown Escape Strategy**: `OracleConnectionManager::GetOrCreateEnv` omits `OCI_NCHAR_LITERAL_REPLACE_ON` (`OCI_THREADED | OCI_OBJECT` with `AL32UTF8`/`AL32UTF8`)[^oci-env-nchar]. `TryQuoteOracleStringLiteral` keeps pure ASCII as `N'...'` and encodes non-ASCII `NVARCHAR2`/`NCHAR` pushdown literals with `UNISTR(...)` UTF-16 surrogate pairs (`UNISTR('\D83D\DE00...')`)[^pushdown-quote]. Raw `oracle_execute` or `oracle_query` SQL targeting legacy single-byte databases should use `UNISTR(...)` or attached-table `SQLCS_NCHAR` bind writes.

## Parallel `AS OF SCN` Scan Caveats

- **Post-DDL `ORA-01466` Window Fallback**: Immediately after `CREATE TABLE`, `ALTER TABLE`, `TRUNCATE`, or stats DDL, Oracle rejects `AS OF SCN <current_scn>` with `ORA-01466` until Oracle's SMON SCN-to-time mapping advances (~3–5 seconds). During parallel planning, `OracleInitGlobal` probes `SELECT 1 FROM <schema>.<table> AS OF SCN <scn> WHERE 1 = 0` on the planning connection and falls back silently to single-threaded execution (`MaxThreads() = 1`) whenever `ORA-01466`, `ORA-08180`, `ORA-08181`, or privilege errors occur[^parallel-scn].
