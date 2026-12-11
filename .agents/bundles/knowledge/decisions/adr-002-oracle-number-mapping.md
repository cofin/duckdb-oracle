---
type: Decision
title: "ADR-002: Configurable Unconstrained NUMBER Mapping and Decimal Text Write Binding"
description: Preserve DOUBLE default for unconstrained NUMBER reads via oracle_number_as, decode DECIMAL reads via native 21-byte SQLT_NUM, and bind FLOAT/DOUBLE writes via shortest round-trip decimal text.
x-scope: decision
x-domain: oracle
status: stable
tags: [adr, oracle, numeric, decimal, sqlt-num, sqlt-chr, write-pipeline]
generated:
  by: flow/0.30.1
  at: 2026-11-15T17:29:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T17:48:00Z
    commit: 4980576
sources:
  - id: num-logical
    resource: repo:src/oracle_type_registry.cpp::NumberLogicalType
    title: Exact NUMBER precision and scale mapping with oracle_number_as fallback
  - id: binary-num
    resource: repo:src/oracle_type_conversion.cpp::PopulateOracleOutputColumn
    title: Native 21-byte SQLT_NUM binary NUMBER decoding for DECIMAL columns
  - id: resolve-write
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveWrite
    title: Write bind type selection (SQLT_CHR vs SQLT_BDOUBLE)
  - id: write-prep
    resource: repo:src/storage/oracle_write.cpp::OracleWritePrepareChunk
    title: Shortest round-trip decimal text formatting via duckdb_fmt::format_to
  - id: num-setting
    resource: repo:src/oracle_settings.cpp::ParseOracleNumberAs
    title: Validation and canonical formatting for oracle_number_as
  - id: attach-order
    resource: repo:src/storage/oracle_storage_extension.cpp::OracleAttach
    title: Session setting resolution before explicit ATTACH option application
---

# ADR-002: Configurable Unconstrained NUMBER Mapping and Decimal Text Write Binding

<!-- truth: start -->
- Unconstrained `NUMBER` and out-of-range `NUMBER` columns default to `LogicalType::DOUBLE` (`oracle_number_as = 'DOUBLE'`). Users can opt into `'VARCHAR'` or `'DECIMAL(p, s)'` (`1 <= p <= 38`, `0 <= s <= p`) via `SET oracle_number_as` or `ATTACH ... (number_as ...)`[^num-logical][^num-setting].
- Fixed-precision `INTEGER`, `NUMBER(*, s)` (`s <= 38`), `NUMBER(p, -s)` (`p + s <= 38` -> `DECIMAL(p + s, 0)`), and `NUMBER(p, s > p)` (`s <= 38`) map to DuckDB `DECIMAL`[^num-logical].
- Scan reads define `DECIMAL` columns as native 21-byte `SQLT_NUM` decoded directly in C++ (base-100 into `int16_t`/`int32_t`/`int64_t`/`hugeint_t`), `DOUBLE` columns as 8-byte `SQLT_BDOUBLE`, and `oracle_number_as = 'VARCHAR'` as `SQLT_CHR`[^binary-num].
- Writing `FLOAT` or `DOUBLE` values to non-binary Oracle targets (`NUMBER`, `FLOAT`) binds via `SQLT_CHR` using `duckdb_fmt::format_to(..., "{}", val)` with `NaN`/`Infinity` rejection. `BINARY_FLOAT` and `BINARY_DOUBLE` retain `SQLT_BDOUBLE`[^resolve-write][^write-prep].
<!-- truth: end -->

## Context

Oracle allows `NUMBER` without declared precision or scale to store integers and base-10 decimals spanning up to 38 significant digits and arbitrary scales. Previously, `INSERT INTO` binds for `FLOAT` and `DOUBLE` inputs used `SQLT_BDOUBLE`, causing OCI's IEEE-754 binary-to-decimal conversion on Oracle `NUMBER` columns to store noise such as `13.8 -> 13.800000000000001`.

Catalog metadata (`ALL_TAB_COLUMNS`) and OCI describe attributes also expose distinct forms for `INTEGER`, `NUMBER(*, s)`, negative-scale `NUMBER(p, -s)`, overscaled `NUMBER(p, s > p)`, Oracle `FLOAT(p)` (`scale == -127`), and computed `NUMBER` expressions (`precision == 0`).

## Decision

1. **Preserve `'DOUBLE'` as Default with Explicit `oracle_number_as`**: Register `oracle_number_as` (session/global setting and `ATTACH` `number_as` option) defaulting to `'DOUBLE'`, accepting `'VARCHAR'` or `'DECIMAL(p,s)'`[^num-setting]. Initialize `OracleCatalogState::settings` from `GetOracleSettings(context, nullptr)` before `ApplyOptions(attach_options)` so explicit `ATTACH` options override prior session `SET` statements[^attach-order].
2. **Exact `NUMBER` Variant Mapping**: Track `has_precision` alongside `has_scale`. Map `NUMBER(*, s)` to `DECIMAL(38, s)`, `NUMBER(p, -s)` to `DECIMAL(p + s, 0)` when `p + s <= 38`, `NUMBER(p, s > p)` to `DECIMAL(s, s)` when `s <= 38`, keep `SQLT_NUM`/`SQLT_VNU` with `scale == -127` as `DOUBLE`, and clear `has_scale` when `OCI_ATTR_PRECISION == 0` so computed `NUMBER` expressions respect `oracle_number_as`[^num-logical]. Disable filter pushdown (`pushdown_eligible = false`) when `NUMBER` resolves to `VARCHAR`[^num-logical].
3. **Native Binary Read Defines (`SQLT_NUM` / `SQLT_BDOUBLE`) with `SQLT_CHR` Preservation**: On the read path, `DECIMAL` columns define native 21-byte `SQLT_NUM` decoded directly from Oracle's base-100 internal layout into `int16_t`, `int32_t`, `int64_t`, or `hugeint_t`, eliminating server-side `NUMBER -> VARCHAR` formatting overhead[^binary-num]. Unconstrained `NUMBER` under `'DOUBLE'` defines 8-byte `SQLT_BDOUBLE`, while `oracle_number_as = 'VARCHAR'` retains `SQLT_CHR` to preserve full arbitrary-precision decimal strings[^binary-num].
4. **Decimal Text Binding on Write (`SQLT_CHR`)**: In `OracleTypeRegistry::ResolveWrite`, bind `FLOAT`/`DOUBLE` inputs via `SQLT_CHR` unless `normalized_type` is `BINARY_FLOAT` or `BINARY_DOUBLE`[^resolve-write]. In `OracleWritePrepareChunk` (`FormatFloatDecimalTextColumn`), reject `NaN`/`Infinity` with a column-named `InvalidInputException` and format finite `float`/`double` elements with shortest round-trip decimal text via `duckdb_fmt::format_to(..., "{}", val)`[^write-prep].

## Rejected Alternatives

| Alternative | Reason Rejected |
| :--- | :--- |
| Change default unconstrained `NUMBER` mapping from `DOUBLE` to `VARCHAR` or `DECIMAL(38,10)` | Silently breaks existing schemas expecting numeric arithmetic or losing >10 fractional digits or integers > $10^{28}$ unless opted in. |
| Wrap Oracle SQL selects in `TO_CHAR(...)` by default | Forces server-side string conversion and breaks predicate pushdown on existing workloads. |
| Fixed precision float formatting (`printf("%.15g")` / `std::fixed`) | Truncates significant digits or alters shortest round-trip decimal representation compared to Dragonbox (`duckdb_fmt::format_to`). |

## Consequences

- `DECIMAL` reads decode Oracle's native 21-byte `SQLT_NUM` representation in pure C++ while `oracle_number_as = 'VARCHAR'` continues to fetch exact text via `SQLT_CHR`.
- `INSERT INTO oracle_table` with `FLOAT`/`DOUBLE` literals preserves base-10 decimals (`13.8`, `0.1`, `0.15`, `1e20`, `1e-7`) on Oracle `NUMBER` and `FLOAT` columns without IEEE-754 decimal noise.
- Attached catalogs snapshot `oracle_number_as` into `OracleCatalogState::settings` at `ATTACH` time, matching other catalog options.
