---
type: Guide
title: Product Guidelines
description: Architectural, compatibility, performance, and security invariants for the DuckDB Oracle extension.
status: stable
tags: [duckdb, oracle, oci, guidelines, architecture]
generated:
  by: agent:bb-learn
  at: 2026-12-11T00:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T00:36:00Z
    commit: 91fca40
sources:
  - id: oci-utils
    resource: repo:src/include/oracle_utils.hpp::OCIHandleFreeDeleter
    title: RAII handle deleters and OCI error conversion helpers
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleQueryFunction
    title: Vectorized scan and TableFunction optimizer callbacks
  - id: oracle-secret
    resource: repo:src/oracle_secret.cpp::RegisterOracleSecret
    title: DuckDB SecretManager registration for Oracle credentials
---

# Product Guidelines

<!-- truth: start -->
- Architecture: Manage all OCI handles (`OCIEnv`, `OCISvcCtx`, `OCIError`, `OCIStmt`, `OCIBind`) via RAII patterns and smart pointers (`std::shared_ptr<OCIEnv>`); convert OCI errors to DuckDB `IOException`[^oci-utils].
- Compatibility: Lockstep pin to target DuckDB release (`v2.0.1` on `main`, extension `v0.3.3`; `v1.5.6` on `feat/duckdb-v1.5.6`, extension `v0.2.4`) across submodules, `extension-ci-tools` (`v2.0-cyanoptera`), and `description.yml`.
- Performance: Maximize throughput using OCI Array Fetch and `UnifiedVectorFormat` Array Bind batching, DuckDB 2.0 `TableFunction` optimizer callbacks (`get_bind_info`, `get_table_entry`, `cardinality`, `to_string`, `pushdown_complex_filter`), zero-copy `OracleSlice` numeric parsing, configurable prefetch rows/memory (`oracle_prefetch_rows = 1024`, `oracle_array_size = 256`), statement caching (`oracle_stmt_cache_size`), and connection caching[^oracle-scan].
- Security: Prefer DuckDB SecretManager (`TYPE oracle`) and SEPS wallet authentication (`/@alias`) for credentials; treat raw SQL executed in `oracle_query`/`oracle_execute` as trusted input[^oracle-secret].
- Platforms: Linux (`x86_64`, `aarch64`), macOS (`arm64`), and Windows (`x86_64`) with zero build-time or `LOAD`-time Oracle SDK dependency and lazy runtime `dlopen`/`LoadLibraryA` resolution of Oracle Instant Client (19c, 21c, 23ai) on first connection; WASM excluded.
<!-- truth: end -->

## Guiding Principles
- **Handle Lifecycle Safety**: Never leak OCI handles; free child statement, session, service context, server, and error handles before releasing `std::shared_ptr<OCIEnv>`[^oci-utils].
- **DuckDB 2.0 Extension Standards**: Follow DuckDB `2.0.x` extension contracts, including `DUCKDB_CPP_EXTENSION_ENTRY(oracle, loader)`, `DataChunk::SetChildCardinality` vector size synchronization, `UnifiedVectorFormat` in physical sinks, and direct `Catalog` / `SchemaCatalogEntry` inheritance[^oracle-scan].
- **No Silent Truncation**: Inspect indicator arrays (`ind == -2 || ind > 0`) before `OCI_SUCCESS_WITH_INFO` checks and throw descriptive `IOException` errors when conversions or buffer bounds fail[^oracle-scan].
- **C++17 Code Organization**: Order class declarations `public:` -> `protected:` -> `private:` (types/aliases, constructors/destructor, public methods, then private methods before data members while preserving RAII member destruction order); include each `.cpp`'s own header first; confine file-private helpers to an anonymous `namespace { ... }` in `.cpp` rather than headers; keep class method definitions in `.cpp` in header declaration order; merge single-class helpers onto their owning class as private methods; and keep `clang-format` and `clang-tidy` clean.
- **Direct Documentation & Plain Prose**: Write direct, present-tense technical documentation and commit/PR descriptions (`<type>(<scope>): <summary>`) without chronological sediment or internal workflow ceremony.
