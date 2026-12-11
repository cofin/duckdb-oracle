---
type: Domain
title: Oracle OCI Domain Concepts & Execution Lifecycle
description: Core OCI concepts, statement execution lifecycle, parameter binding, indicator variables, native binary SQLT external data types, and error handling.
x-scope: domain
x-domain: oracle
status: stable
tags: [oracle, oci, sqlt-types, indicators, statement-lifecycle]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T19:45:00Z
    commit: 66879cd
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
    title: Fetch buffer sizing for scalar, UTF-8 text, and large types
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::PopulateOracleOutputColumn
    title: Column-batch binary and text OCI buffer conversion to DuckDB Vectors
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleQueryFunction
    title: Native binary scan defines, execute-and-fetch, and indicator checks
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::FinalizeAndCommit
    title: Final-batch OCI_COMMIT_ON_SUCCESS commit fusion in write finalize
---

# Oracle OCI Domain Concepts & Execution Lifecycle

<!-- truth: start -->
- Every OCI statement follows the cached lifecycle through `PrepareOCIStatement` (`OCIStmtPrepare2` backed by `OCI_STMT_CACHE`) -> `OCIBindByPos` -> `OCIStmtExecute` -> `OCIDefineByPos` + `OCIStmtFetch2` -> `OCIStmtRelease` (via `OCIStmtPtr`)[^oci-api][^oci-prepare].
- Indicator checks run a branchless OR-reduction (`ind_mask |= inds[r]`) before inspecting `OCI_SUCCESS_WITH_INFO`. Values `0` (valid), `-1` (`NULL`), and `-2` / `> 0` (truncated) trigger exact truncation `IOException` errors while ignoring benign `ORA-24347` warnings[^oracle-scan][^type-conv].
- Scans define native binary buffers (`SQLT_INT`, `SQLT_BFLOAT`, `SQLT_BDOUBLE`, `SQLT_DAT`, `SQLT_NUM`, `OCIDateTimeArray`), `SQLT_BIN` for raw/BLOB bytes (preserving trailing `0x00`), and `SQLT_CHR` (`+ SQLCS_NCHAR` before `CHARSET_ID = 873` for national text) for strings, `JSON`, `VECTOR`, `GEOMETRY`, and `oracle_number_as = 'VARCHAR'`[^oracle-scan][^type-conv].
- `OCI_COMMIT_ON_SUCCESS` auto-commits single statements in `oracle_execute` and fuses commit with the final staged batch in `OracleWriteGlobalState::FinalizeAndCommit`[^oracle-write].
- `OracleTypeRegistry` (`src/oracle_type_registry.cpp`) maps Oracle types to DuckDB `LogicalType`, and `CheckOCIError` (`src/include/oracle_utils.hpp`) translates OCI failures via `OCIErrorGet` into `duckdb::IOException`[^type-reg][^oci-utils].
<!-- truth: end -->

The Oracle Call Interface is a procedural C interface for executing SQL, PL/SQL, and object operations against Oracle databases[^oci-api].

## Statement Execution Lifecycle

Statement processing in OCI follows five phases backed by session-level `OCI_STMT_CACHE`[^oci-prepare]:

```
+-------------------------------------------------------------------------------+
| 1. Cached Preparation: PrepareOCIStatement -> OCIStmtPrepare2(svchp, &stmt,   |
|    errhp, sql, len, nullptr, 0, OCI_NTV_SYNTAX, OCI_DEFAULT)                  |
+-------------------------------------------------------------------------------+
                                    |
                                    v
+-------------------------------------------------------------------------------+
| 2. Parameter Binding (DML/Queries with parameters):                           |
|    OCIBindByPos / OCIBindArrayOfStruct                                        |
|    (NCHAR binds set OCI_ATTR_CHARSET_FORM=SQLCS_NCHAR before CHARSET_ID=873)  |
+-------------------------------------------------------------------------------+
                                    |
                                    v
+-------------------------------------------------------------------------------+
| 3. Output Defining & Execution / Describe:                                    |
|    - Scan define: OCIDefineByPos (SQLT_INT/BFLOAT/BDOUBLE/DAT/NUM,            |
|      OCIDateTimeArray, SQLT_BIN, or SQLT_CHR + SQLCS_NCHAR/873)               |
|    - Scan execute-and-fetch: OCIStmtExecute(..., iters=fetch_size, DEFAULT)   |
|    - Schema discovery: iters=0, mode=OCI_DESCRIBE_ONLY                        |
|    - DML batch writes: iters=N, OCI_DEFAULT (or OCI_COMMIT_ON_SUCCESS final)  |
+-------------------------------------------------------------------------------+
                                    |
                                    v
+-------------------------------------------------------------------------------+
| 4. Iterative Fetching:                                                        |
|    - Subsequent batches: OCIStmtFetch2(stmt, errhp, nrows, OCI_FETCH_NEXT, 0) |
|    - Double-buffered async prefetch activates after full_batches >= 2         |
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
| `OCI_DEFAULT` | Standard execution | Compiles SQL and executes scans (`iters=fetch_size` for fused execute-and-fetch, `iters=0` for metadata queries) or non-final DML array batches (`iters=N`) in an explicit transaction. |
| `OCI_DESCRIBE_ONLY` | Metadata inspection | Compiles query and fetches column metadata without executing the query or allocating server cursor state. |
| `OCI_COMMIT_ON_SUCCESS` | Auto-commit | Automatically commits the active transaction when statement execution succeeds, used by `oracle_execute` and final-batch `OracleWriteFinalize` commit fusion[^oracle-write]. |

## Column Defining & Indicator Variables

During scans, `OCIDefineByPos` defines native binary client buffers for numeric and temporal columns (`SQLT_INT`, `SQLT_BFLOAT`, `SQLT_BDOUBLE`, `SQLT_DAT`, `SQLT_NUM`, and `OCIDateTimeArray`), `SQLT_BIN` for raw/BLOB data (preserving trailing `0x00` bytes), and `SQLT_CHR` for text, `JSON`, `VECTOR`, `GEOMETRY`, and `oracle_number_as = 'VARCHAR'`[^oracle-scan][^type-conv]. `PopulateOracleOutputColumn` fills each DuckDB vector column-by-column[^type-conv].

- **National Character Set Ordering**: For `NCHAR`, `NVARCHAR2`, and `NCLOB` (`SQLCS_NCHAR`), OCI requires setting `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = 873` (`OCI_CHARSET_AL32UTF8`) on define or bind handles[^oci-api].
- **Fallback Buffer Sizing (`ComputeOracleFetchBufferSize`)**: `src/oracle_type_registry.cpp` sizes `SQLT_CHR`/`SQLT_BIN` buffers at 64 bytes for scalar fallbacks, `MaxValue(data_length, 64)` for `RAW`/`ROW_ID`, UTF-8-scaled `MaxValue(char_length * 4, data_length)` (64B floor, 4000B fallback) for `STANDARD` text, and 65535 bytes (`NumericLimits<ub2>::Maximum()`) for `CLOB`, `NCLOB`, `BLOB`, `JSON`, `XMLTYPE`, `SDO_GEOMETRY`, and `VECTOR`[^buf-size].

### Indicator Variables (`sb2`)

Because C types cannot natively represent SQL `NULL` states, OCI pairs every buffer with a signed 2-byte indicator array (`sb2`). Scans evaluate indicators via branchless OR-reduction (`ind_mask |= inds[r]`) to detect all-valid columns before checking for `NULL` or truncation[^oracle-scan]:

| Indicator Value | Symbol | Meaning | Action in DuckDB |
| :--- | :--- | :--- | :--- |
| `0` | `OCI_IND_NOTNULL` | Valid, non-null value | Copied into DuckDB vector (single `std::memcpy` for all-valid binary scalars, or via `return_lens`). |
| `-1` | `OCI_IND_NULL` | Value is SQL `NULL` | Value buffer ignored; DuckDB `FlatVector::SetNull` invoked. |
| `-2` | `OCI_IND_BADALLOC` | Data truncated (length exceeds `sb2`) | Raises `IOException` reporting column truncation before `OCI_SUCCESS_WITH_INFO` checks. |
| `> 0` | N/A | Actual byte length prior to truncation | Raises `IOException` reporting original column length vs buffer cap. |

## External Data Types (`SQLT_*`)

Oracle maps its internal database storage types to client-side external types during `OCIDefineByPos` (fetch) and `OCIBindByPos` (write bind)[^type-reg][^buf-size][^oracle-scan]:

| Oracle Internal Type | External OCI Type (Fetch / Bind) | C Representation (Fetch / Bind) | Target DuckDB `LogicalType` |
| :--- | :--- | :--- | :--- |
| `OCI INTEGER` (`SQLT_INT`, `SQLT_UIN`) | `SQLT_INT` (8B fetch) / `SQLT_INT` (bind) | `int64_t` | `LogicalType::BIGINT` |
| `NUMBER(p, 0)` / `INTEGER` (`p <= 38`) | `SQLT_NUM` (21B fetch) / `SQLT_INT` or `SQLT_CHR` (bind) | 21B base-100 binary / `int64_t` or `char[]` | `LogicalType::DECIMAL(p, 0)` |
| `NUMBER(*, s)` (`0 <= s <= 38`) | `SQLT_NUM` (21B fetch) / `SQLT_CHR` (bind) | 21B base-100 binary / `char[]` | `LogicalType::DECIMAL(38, s)` |
| `NUMBER(p, s)` (`s > 0`, `s <= p`) | `SQLT_NUM` (21B fetch) / `SQLT_CHR` (bind) | 21B base-100 binary / `char[]` | `LogicalType::DECIMAL(p, s)` |
| `NUMBER(p, -s)` (`p + s <= 38`) | `SQLT_NUM` (21B fetch) / `SQLT_CHR` (bind) | 21B base-100 binary / `char[]` | `LogicalType::DECIMAL(p + s, 0)` |
| `NUMBER(p, s > p)` (`s <= 38`) | `SQLT_NUM` (21B fetch) / `SQLT_CHR` (bind) | 21B base-100 binary / `char[]` | `LogicalType::DECIMAL(s, s)` |
| `NUMBER` (unconstrained) | `SQLT_BDOUBLE` (8B), `SQLT_NUM` (21B), or `SQLT_CHR` / `SQLT_CHR` (bind) | `double`, 21B binary, or `char[]` | `settings.number_as` (default `DOUBLE`) |
| `FLOAT` (`SQLT_NUM`, `scale == -127`) | `SQLT_BDOUBLE` (8B fetch) / `SQLT_CHR` (bind) | `double` / decimal `char[]` | `LogicalType::DOUBLE` |
| `BINARY_DOUBLE` | `SQLT_BDOUBLE` (8B fetch) / `SQLT_BDOUBLE` (bind) | `double` | `LogicalType::DOUBLE` |
| `BINARY_FLOAT` | `SQLT_BFLOAT` (4B fetch) / `SQLT_BDOUBLE` (bind) | `float` / `double` | `LogicalType::FLOAT` |
| `VARCHAR2`, `CHAR`, `CLOB` | `SQLT_CHR` (UTF-8-scaled or `65535`B) | Byte buffer + `return_lens` | `LogicalType::VARCHAR` |
| `NCHAR`, `NVARCHAR2`, `NCLOB` | `SQLT_CHR` + `SQLCS_NCHAR` + `CHARSET_ID=873` | UTF-8 byte buffer + `return_lens` | `LogicalType::VARCHAR` |
| `RAW`, `LONG RAW`, `BLOB` | `SQLT_BIN` (exact bytes up to `65535`B) | Raw byte array + `return_lens` (preserves trailing `0x00`) | `LogicalType::BLOB` |
| `DATE` | `SQLT_DAT` (7B fetch) / `SQLT_ODT` (bind) | 7B binary date / `OCIDate` struct | `LogicalType::TIMESTAMP` |
| `TIMESTAMP` | `SQLT_TIMESTAMP` (`OCIDateTimeArray` fetch & bind) | `OCIDateTime *` (`OCI_DTYPE_TIMESTAMP`) | `LogicalType::TIMESTAMP` |
| `TIMESTAMP WITH TIME ZONE` | `SQLT_TIMESTAMP_TZ` (`OCIDateTimeArray` fetch & bind) | `OCIDateTime *` (`OCI_DTYPE_TIMESTAMP_TZ`) | `LogicalType::TIMESTAMP` |
| `TIMESTAMP WITH LOCAL TIME ZONE` | `SQLT_TIMESTAMP_LTZ` (`OCIDateTimeArray` fetch & bind) | `OCIDateTime *` (`OCI_DTYPE_TIMESTAMP_LTZ`) | `LogicalType::TIMESTAMP` |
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
