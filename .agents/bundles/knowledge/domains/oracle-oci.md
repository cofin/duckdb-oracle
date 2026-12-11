---
type: Domain
title: Oracle OCI Domain Concepts & Execution Lifecycle
description: Core OCI concepts, statement execution lifecycle, parameter binding, indicator variables, SQLT external data types, and error handling.
x-scope: domain
x-domain: oracle
status: stable
tags: [oracle, oci, sqlt-types, indicators, statement-lifecycle]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T05:25:00Z
    commit: 293c117
sources:
  - id: oci-api
    resource: repo:src/include/oracle_oci_api.hpp
    title: In-tree OCI C ABI type, constant, and function declarations
  - id: oci-utils
    resource: repo:src/include/oracle_utils.hpp::CheckOCIError
    title: OCI error diagnostic extraction and IOException translation
  - id: oci-prepare
    resource: repo:src/include/oracle_utils.hpp::PrepareOCIStatement
    title: Cached OCI statement preparation via OCIStmtPrepare2 and OCIStmtRelease
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveMetadata
    title: Oracle SQLT and catalog type mapping to DuckDB LogicalType
  - id: buf-size
    resource: repo:src/oracle_type_registry.cpp::ComputeOracleFetchBufferSize
    title: Bounded OCI fetch buffer sizing for scalar, UTF-8 text, and large types
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::PopulateOracleOutputColumn
    title: Column-batch OCI buffer to DuckDB Vector conversion and truncation checks
---

# Oracle OCI Domain Concepts & Execution Lifecycle

<!-- truth: start -->
- Every OCI statement follows the cached lifecycle through `PrepareOCIStatement` (`OCIStmtPrepare2` backed by `OCI_STMT_CACHE`) -> `OCIBindByPos`/`OCIBindByName` -> `OCIStmtExecute` -> `OCIDefineByPos` + `OCIStmtFetch2` -> `OCIStmtRelease` (via `OCIStmtPtr`)[^oci-api][^oci-prepare].
- Inspect `sb2` indicator arrays (`0` valid, `-1` SQL `NULL`, `-2` or `> 0` truncated) across all fetched rows and columns before checking `status == OCI_SUCCESS_WITH_INFO` so exact truncation diagnostics are raised via `IOException` while benign `ORA-24347` aggregate warnings are ignored[^type-conv].
- Define text and scalar fetches with `SQLT_CHR` using exact `return_lens` byte counts (setting `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = 873` for `NCHAR`/`NVARCHAR2`/`NCLOB`), and define binary fetches with `SQLT_BIN` to preserve exact byte lengths including trailing `0x00` bytes[^oci-api][^type-conv].
- Map Oracle external types (`SQLT_CHR`, `SQLT_INT`, `SQLT_BDOUBLE`, `SQLT_BIN`, `SQLT_ODT`) through `OracleTypeRegistry` (`src/oracle_type_registry.cpp`) and `PopulateOracleOutputColumn` (`src/oracle_type_conversion.cpp`), sizing fetch buffers via `ComputeOracleFetchBufferSize` (`64`B scalars, UTF-8-scaled text, and `65535`B `NumericLimits<ub2>::Maximum()` for large or query-rewritten `CLOB`/`NCLOB`/`BLOB`/`JSON`/`XMLTYPE`/`SDO_GEOMETRY`/`VECTOR` types)[^type-reg][^buf-size][^type-conv].
- Translate all OCI errors via `CheckOCIError` (`src/include/oracle_utils.hpp`) using `OCIErrorGet` into `duckdb::IOException`[^oci-utils].
<!-- truth: end -->

The Oracle Call Interface is a procedural C interface for executing SQL, PL/SQL, and object operations against Oracle databases[^oci-api].

## Statement Execution Lifecycle

Statement processing in OCI follows five distinct phases backed by session-level `OCI_STMT_CACHE`[^oci-prepare]:

```
+-------------------------------------------------------------------------------+
| 1. Cached Preparation: PrepareOCIStatement -> OCIStmtPrepare2(svchp, &stmt,   |
|    errhp, sql, len, nullptr, 0, OCI_NTV_SYNTAX, OCI_DEFAULT)                  |
+-------------------------------------------------------------------------------+
                                    |
                                    v
+-------------------------------------------------------------------------------+
| 2. Parameter Binding (DML/Queries with parameters):                           |
|    OCIBindByPos / OCIBindByName / OCIBindArrayOfStruct                        |
|    (NCHAR binds set OCI_ATTR_CHARSET_FORM=SQLCS_NCHAR before CHARSET_ID=873)  |
+-------------------------------------------------------------------------------+
                                    |
                                    v
+-------------------------------------------------------------------------------+
| 3. Execution & Describe:                                                      |
|    - Queries: OCIStmtExecute(..., iters=0, mode=OCI_DEFAULT)                  |
|    - Schema discovery: iters=0, mode=OCI_DESCRIBE_ONLY                        |
|    - DML batch writes: iters=N, mode=OCI_DEFAULT                              |
+-------------------------------------------------------------------------------+
                                    |
                                    v
+-------------------------------------------------------------------------------+
| 4. Output Defining & Fetching:                                                |
|    - Column define: OCIDefineByPos(stmt, &def, errhp, pos, buf, len,          |
|      SQLT_CHR | SQLT_BIN) + SQLCS_NCHAR/873 for national text                 |
|    - Iterative fetch: OCIStmtFetch2(stmt, errhp, nrows, OCI_FETCH_NEXT, 0)    |
+-------------------------------------------------------------------------------+
                                    |
                                    v
+-------------------------------------------------------------------------------+
| 5. Cached Release: OCIStmtPtr deleter -> OCIStmtRelease(stmt, errhp,          |
|    nullptr, 0, release_mode) returns handle to OCI_STMT_CACHE                 |
+-------------------------------------------------------------------------------+
```

### Execution Modes

| Mode Flag | Purpose | Behavior |
| :--- | :--- | :--- |
| `OCI_DEFAULT` | Standard execution | Compiles SQL on the server and prepares cursor for fetching (`iters=0` for `SELECT`, `iters=N` for array DML within an explicit transaction). |
| `OCI_DESCRIBE_ONLY` | Metadata inspection | Compiles query and fetches column metadata without executing the query or allocating server cursor state. |
| `OCI_COMMIT_ON_SUCCESS` | Auto-commit | Automatically commits the active transaction when statement execution succeeds without errors (used by `oracle_execute`). |

## Column Defining & Indicator Variables

When fetching rows from Oracle, `OCIDefineByPos` binds C client buffers to each projected column using `SQLT_CHR` (text and scalars with exact `return_lens` byte counts) or `SQLT_BIN` (raw and LOB binary columns preserving trailing `0x00` bytes). `PopulateOracleOutputColumn` then fills each DuckDB output vector column-by-column[^type-conv].

- **National Character Set Ordering**: For `NCHAR`, `NVARCHAR2`, and `NCLOB` columns (`SQLCS_NCHAR`), OCI requires setting `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` *before* `OCI_ATTR_CHARSET_ID = 873` (`OCI_CHARSET_AL32UTF8`) on the define or bind handle so UTF-8 conversion applies to the national character set rather than the database character set[^oci-api].
- **Bounded Buffer Sizing (`ComputeOracleFetchBufferSize`)**: `src/oracle_type_registry.cpp` allocates `64` bytes for scalar non-strings (`NUMERIC`, `FLOATING`, `TEMPORAL`, `TIMESTAMP_TZ`, `TIMESTAMP_LTZ`, `INTERVAL`), `MaxValue(data_length, 64)` for `RAW`/`ROW_ID`, UTF-8-scaled `MaxValue(char_length * 4, data_length)` (with `64`-byte floor and `4000`-byte fallback) for `STANDARD` text, and `65535` bytes (`NumericLimits<ub2>::Maximum()`) for large or query-rewritten types (`CLOB`, `NCLOB`, `BLOB`, `JSON`, `XMLTYPE`, `SDO_GEOMETRY`, `VECTOR`)[^buf-size].

### Indicator Variables (`sb2`)
Because C types cannot natively represent database `NULL` states, OCI pairs every data buffer with a signed 2-byte indicator variable (`sb2`):

| Indicator Value | Symbol | Meaning | Action in DuckDB |
| :--- | :--- | :--- | :--- |
| `0` | `OCI_IND_NOTNULL` | Valid, non-null value | Value copied into DuckDB vector via `return_lens` byte count; validity bit set to true. |
| `-1` | `OCI_IND_NULL` | Value is SQL `NULL` | Value buffer ignored; DuckDB `FlatVector::SetNull` invoked. |
| `-2` | `OCI_IND_BADALLOC` | Data truncated (length exceeds `sb2`) | Raises `IOException` reporting column truncation before `OCI_SUCCESS_WITH_INFO` checks. |
| `> 0` | N/A | Actual byte length prior to truncation | Raises `IOException` reporting original column length vs buffer cap. |

## External Data Types (`SQLT_*`)

Oracle maps its internal database storage types to client-side external types specified during `OCIDefineByPos` and `OCIBindByPos`[^type-reg][^buf-size]:

| Oracle Internal Type | External OCI Type (Fetch / Bind) | C Representation | Target DuckDB `LogicalType` |
| :--- | :--- | :--- | :--- |
| `NUMBER(p, 0)` / `INTEGER` (`p <= 38`) | `SQLT_CHR` (`64`B fetch) / `SQLT_CHR` (bind) | `char[]` + `return_lens` | `LogicalType::DECIMAL(p, 0)` |
| `NUMBER(*, s)` (`0 <= s <= 38`) | `SQLT_CHR` (`64`B fetch) / `SQLT_CHR` (bind) | `char[]` + `return_lens` | `LogicalType::DECIMAL(38, s)` |
| `NUMBER(p, s)` (`s > 0`, `s <= p`) | `SQLT_CHR` (`64`B fetch) / `SQLT_CHR` (bind) | `char[]` + `return_lens` | `LogicalType::DECIMAL(p, s)` |
| `NUMBER(p, -s)` (`p + s <= 38`) | `SQLT_CHR` (`64`B fetch) / `SQLT_CHR` (bind) | `char[]` + `return_lens` | `LogicalType::DECIMAL(p + s, 0)` |
| `NUMBER(p, s > p)` (`s <= 38`) | `SQLT_CHR` (`64`B fetch) / `SQLT_CHR` (bind) | `char[]` + `return_lens` | `LogicalType::DECIMAL(s, s)` |
| `NUMBER` (unconstrained) | `SQLT_CHR` (`64`B fetch) / `SQLT_CHR` (bind) | `char[]` + `return_lens` | `settings.number_as` (default `DOUBLE`) |
| `FLOAT` (`SQLT_NUM`, `scale == -127`) | `SQLT_CHR` (`64`B fetch) / `SQLT_CHR` (bind) | `char[]` + `return_lens` | `LogicalType::DOUBLE` |
| `BINARY_DOUBLE` | `SQLT_CHR` (`64`B fetch) / `SQLT_BDOUBLE` (bind) | `char[]` + `return_lens` / `double` | `LogicalType::DOUBLE` |
| `BINARY_FLOAT` | `SQLT_CHR` (`64`B fetch) / `SQLT_BDOUBLE` (bind) | `char[]` + `return_lens` / `double` | `LogicalType::FLOAT` |
| `VARCHAR2`, `CHAR`, `CLOB` | `SQLT_CHR` (UTF-8-scaled or `65535`B) | Byte buffer + `return_lens` | `LogicalType::VARCHAR` |
| `NCHAR`, `NVARCHAR2`, `NCLOB` | `SQLT_CHR` + `SQLCS_NCHAR` + `CHARSET_ID=873` | UTF-8 byte buffer + `return_lens` | `LogicalType::VARCHAR` |
| `RAW`, `LONG RAW`, `BLOB` | `SQLT_BIN` (exact bytes up to `65535`B) | Raw byte array + `return_lens` (preserves trailing `0x00`) | `LogicalType::BLOB` |
| `DATE` | `SQLT_CHR` (`64`B fetch) / `SQLT_ODT` (bind) | Formatted text + `return_lens` / `OCIDate` struct | `LogicalType::TIMESTAMP` |
| `TIMESTAMP` | `SQLT_CHR` (`64`B fetch) | Formatted text (`NLS_TIMESTAMP_FORMAT`) + `return_lens` | `LogicalType::TIMESTAMP` |
| `TIMESTAMP WITH [LOCAL] TIME ZONE` | `SQLT_CHR` (`64`B fetch) | Formatted text (`NLS_TIMESTAMP_TZ_FORMAT`) + `return_lens` | `LogicalType::TIMESTAMP` |
| `SDO_GEOMETRY` | `SQLT_CHR` (`65535`B) | WKT via `SDO_UTIL.TO_WKTGEOMETRY` (`CLOB`) | `LogicalType::GEOMETRY` (or `VARCHAR`) |
| `VECTOR` (Oracle 23ai) | `SQLT_CHR` (`65535`B) | `VECTOR_SERIALIZE(... RETURNING CLOB)` | `LogicalType::ARRAY` / `LogicalType::LIST` |

## Error Diagnostics (`OCIErrorGet`)

Every OCI API returns a signed word (`sword`)[^oci-utils]:
- `OCI_SUCCESS` (`0`): Operation succeeded.
- `OCI_SUCCESS_WITH_INFO` (`1`): Succeeded with warning (e.g., `ORA-24347` NULL warning in aggregate or `ORA-01406` truncation).
- `OCI_NO_DATA` (`100`): End of cursor reached during fetch.
- `OCI_ERROR` (`-1`): Operation failed; error text and code available in `OCIError`.
- `OCI_INVALID_HANDLE` (`-2`): Handle pointer is null or corrupted.

Diagnostic retrieval pattern implemented in `CheckOCIError` (`src/include/oracle_utils.hpp`)[^oci-utils]:
```cpp
inline void CheckOCIError(sword status, OCIError *errhp, const std::string &msg) {
    if (status == OCI_SUCCESS || status == OCI_SUCCESS_WITH_INFO) {
        return;
    }
    if (status == OCI_INVALID_HANDLE || !errhp) {
        throw IOException("%s: Invalid OCI handle (status %d)", msg, static_cast<int>(status));
    }
    text errbuf[512] = {0};
    sb4 errcode = 0;
    sword get_rc = OCIErrorGet(reinterpret_cast<dvoid *>(errhp), 1, nullptr, &errcode,
                               errbuf, sizeof(errbuf), OCI_HTYPE_ERROR);
    if (get_rc != OCI_SUCCESS) {
        throw IOException("%s: OCI failure (status %d, OCIErrorGet returned %d)", msg,
                          static_cast<int>(status), static_cast<int>(get_rc));
    }
    throw IOException("%s: %s (Error code: %d)", msg, std::string(reinterpret_cast<char *>(errbuf)), errcode);
}
```
