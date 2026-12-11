---
type: Pattern
title: OCI RAII Handle & Descriptor Management
description: Smart pointer deleters and RAII wrappers for OCI handles and descriptors preventing resource leaks in C++.
x-scope: pattern
x-domain: oracle
status: stable
tags: [oracle, oci, raii, memory-management, smart-pointers]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T05:22:00Z
    commit: 293c117
sources:
  - id: oci-utils
    resource: repo:src/include/oracle_utils.hpp::OCIHandleFreeDeleter
    title: RAII OCI handle, descriptor, and statement release deleters and PrepareOCIStatement helper
  - id: conn-ctx
    resource: repo:src/oracle_connection_manager.cpp::OracleContext::~OracleContext
    title: Ordered OCI handle teardown with co-owned std::shared_ptr<OCIEnv>
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: Statement lifetime across bind, global init, and scan pipeline phases
---

# OCI RAII Handle & Descriptor Management

<!-- truth: start -->
- Prepare all OCI statements via `PrepareOCIStatement` (`src/include/oracle_utils.hpp`), returning `OCIStmtPtr` (`std::unique_ptr<OCIStmt, OCIStmtReleaseDeleter>`) backed by `OCIStmtPrepare2` and `OCIStmtRelease` (never `OCIHandleFree`), and declare `OCIStmtPtr` members after `conn_handle`/`connection` so `OCIStmtRelease` runs while `errhp` and `svchp` are still live[^oci-utils].
- Store `std::shared_ptr<OCIEnv> env_owner` as the first member of `OracleContext` (`src/oracle_connection_manager.cpp`) so child handles (`authp`, `svchp`, `srvhp`, `errhp`) are freed before `OCIEnv` during destruction[^conn-ctx].
- Anti-Pattern: Calling raw `OCIHandleAlloc` / `OCIDescriptorAlloc` / `OCIStmtPrepare2` without wrapping the handle in `OCIHandlePtr` / `OCIDescriptorPtr` / `OCIStmtPtr`, or freeing a cached `OCIStmt` via `OCIHandleFree`.
  - Reason: Any intermediate `CheckOCIError` throwing `duckdb::IOException` leaks the handle and server cursor state, and `OCIHandleFree` instead of `OCIStmtRelease` corrupts `OCI_STMT_CACHE`[^oci-utils].
<!-- truth: end -->

In native C OCI development, every handle allocated via `OCIHandleAlloc`, every descriptor allocated via `OCIDescriptorAlloc`, and every statement prepared via `OCIStmtPrepare2` must be explicitly freed with `OCIHandleFree`, `OCIDescriptorFree`, or `OCIStmtRelease`[^oci-utils]. Manual cleanup in C++ is fragile when exceptions (`duckdb::IOException`, `std::runtime_error`) are thrown.

## RAII Deleters (`src/include/oracle_utils.hpp`)

DuckDB Oracle implements custom deleters paired with `std::unique_ptr`[^oci-utils]:

```cpp
namespace duckdb {

struct OCIHandleFreeDeleter {
    OCIHandleFreeDeleter() : handle_type(0) {}
    explicit OCIHandleFreeDeleter(ub4 handle_type) : handle_type(handle_type) {}

    ub4 handle_type;

    void operator()(void *handle) const {
        if (handle) {
            OCIHandleFree(handle, handle_type);
        }
    }
};

template <class T>
using OCIHandlePtr = std::unique_ptr<T, OCIHandleFreeDeleter>;

struct OCIDescriptorFreeDeleter {
    OCIDescriptorFreeDeleter() : descriptor_type(0) {}
    explicit OCIDescriptorFreeDeleter(ub4 descriptor_type) : descriptor_type(descriptor_type) {}

    ub4 descriptor_type;

    void operator()(void *descriptor) const {
        if (descriptor) {
            OCIDescriptorFree(descriptor, descriptor_type);
        }
    }
};

template <class T>
using OCIDescriptorPtr = std::unique_ptr<T, OCIDescriptorFreeDeleter>;

struct OCIStmtReleaseDeleter {
    OCIError *errhp = nullptr;
    ub4 release_mode = OCI_DEFAULT;

    void operator()(OCIStmt *stmt) const noexcept {
        if (stmt && errhp) {
            (void)OCIStmtRelease(stmt, errhp, nullptr, 0, release_mode);
        }
    }
};

using OCIStmtPtr = std::unique_ptr<OCIStmt, OCIStmtReleaseDeleter>;

} // namespace duckdb
```

## Statement Preparation Helper

Statement handles are prepared from the session's `OCI_STMT_CACHE` via `PrepareOCIStatement`, which pairs `OCIStmtPrepare2` with `OCIStmtPtr` (`OCIStmtReleaseDeleter`)[^oci-utils]:

```cpp
inline OCIStmtPtr PrepareOCIStatement(OCISvcCtx *svchp, OCIError *errhp, const std::string &sql, const std::string &msg,
                                      ub4 release_mode = OCI_DEFAULT) {
    if (sql.size() > static_cast<size_t>(std::numeric_limits<ub4>::max())) {
        throw IOException("%s: SQL statement exceeds maximum OCI length", msg);
    }
    OCIStmt *stmt = nullptr;
    CheckOCIError(OCIStmtPrepare2(svchp, &stmt, errhp, reinterpret_cast<const OraText *>(sql.c_str()),
                                  static_cast<ub4>(sql.size()), nullptr, 0, OCI_NTV_SYNTAX, OCI_DEFAULT),
                  errhp, msg);
    return OCIStmtPtr(stmt, OCIStmtReleaseDeleter {errhp, release_mode});
}
```

- Pass `OCI_DEFAULT` (the default) for reusable queries so `OCIStmtRelease` returns the prepared statement to the session cache.
- Pass `OCI_STRLS_CACHE_DELETE` (or update `stmt.get_deleter().release_mode`) for one-off `ALTER SESSION` initialization statements and `oracle_execute` DDL so they are evicted on release.
- Declare `OCIStmtPtr` members after `conn_handle` or `connection` on owning structs (such as `OracleScanState`) so C++ reverse-order destruction executes `OCIStmtRelease` while `errhp` and `svchp` remain live.

## Statement & Environment Lifetime Across Pipeline Phases

DuckDB splits table function execution into distinct stages[^oracle-scan]:
1. **Bind Phase**: Attached catalog tables build `OracleBindData` directly in `OracleTableEntry::GetScanFunction` with zero `OCI_DESCRIBE_ONLY` round-trip, while ad-hoc `oracle_scan` and `oracle_query` calls bind via file-local `OracleBindInternal` in `src/oracle_scan.cpp` (preparing via `PrepareOCIStatement` and running `OCIStmtExecute` with `OCI_DESCRIBE_ONLY` to populate output column names and types).
2. **Global Init Phase (`OracleInitGlobal`)**: Reconstructs the final Oracle SQL statement incorporating projected `column_ids` and pushed-down filter predicates (`bind.pushdown_clauses`), prepares the cursor via `PrepareOCIStatement` (`OCIStmtPrepare2`), configures `OCI_ATTR_CALL_TIMEOUT` (`oracle_call_timeout_ms`), `OCI_ATTR_PREFETCH_ROWS`, and `OCI_ATTR_PREFETCH_MEMORY`, and defines output buffers (`OCIDefineByPos`) only for projected columns[^oracle-scan].
3. **Scan Phase (`OracleQueryFunction`)**: Executes and fetches row batches from the prepared cursor in `OracleScanState` and converts OCI buffers into DuckDB vectors.

Every `OracleContext` co-owns a `std::shared_ptr<OCIEnv>`, and `OCIStmtPtr` members declared after `conn_handle` or `connection` release via `OCIStmtRelease` before the connection and environment handles are destroyed[^conn-ctx].
