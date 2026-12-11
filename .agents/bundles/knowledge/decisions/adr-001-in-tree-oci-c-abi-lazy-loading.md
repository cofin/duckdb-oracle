---
type: Decision
title: "ADR-001: In-Tree OCI C ABI Declarations & Lazy Runtime Dynamic Loading"
description: Replace compile-time Oracle SDK headers and DT_NEEDED libclntsh linkage with in-tree C ABI declarations and lazy dlopen/LoadLibraryA symbol resolution on first connection.
x-scope: decision
x-domain: oracle
status: stable
tags: [adr, oracle, oci, dlopen, community-extensions, packaging]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T19:45:00Z
    commit: 66879cd
sources:
  - id: oci-hdr
    resource: repo:src/include/oracle_oci_api.hpp
    title: In-tree OCI C ABI types, constants, and 29 function signatures
  - id: oci-src
    resource: repo:src/oracle_oci_api.cpp::EnsureOCILoaded
    title: Thread-safe lazy dlopen/LoadLibraryA resolver for 29 OCI symbols
  - id: cmake-lists
    resource: repo:CMakeLists.txt
    title: CMake build linking only against CMAKE_DL_LIBS
---

# ADR-001: In-Tree OCI C ABI Declarations & Lazy Runtime Dynamic Loading

<!-- truth: start -->
- Declare all OCI types, constants, and 29 function signatures in-tree in `src/include/oracle_oci_api.hpp` (`#pragma once`, never `#include <oci.h>`)[^oci-hdr].
- Link `oracle_extension` and `oracle_loadable_extension` solely against `${CMAKE_DL_LIBS}` in `CMakeLists.txt` with zero build-time `DT_NEEDED` dependency on `libclntsh`[^cmake-lists].
- Resolve `libclntsh.so`, `libclntsh.dylib`, or `oci.dll` lazily in `EnsureOCILoaded()` (`src/oracle_oci_api.cpp`) via `ResolveOCISymbol` under atomic double-checked locking. `INSTALL oracle FROM community; LOAD oracle;` and `make test-unit` succeed without Instant Client installed[^oci-src].
<!-- truth: end -->

## Context

Official DuckDB community extensions (`duckdb/community-extensions`) are compiled, tested, signed, and documented on clean GitHub Actions runners (`ubuntu-latest`, `macos-latest`, `windows-latest`). Those runners do not include Oracle Instant Client SDK headers (`<oci.h>`) or shared libraries (`libclntsh.so`, `libclntsh.dylib`, `oci.dll`).

The upstream documentation generator (`generate_docs.yml` / `scripts/generate_md.sh`) also runs `FORCE INSTALL oracle; LOAD oracle;` on an unmodified runner to introspect functions and settings. Any build-time `<oci.h>` or load-time `DT_NEEDED` dependency on `libclntsh` breaks community builds and `LOAD oracle;` immediately.

## Decision

1. **In-Tree OCI C ABI Declarations (`src/include/oracle_oci_api.hpp`)**: Maintain minimal C ABI type aliases (`OCIEnv`, `OCIError`, `OCISvcCtx`, `OCIServer`, `OCISession`, `OCIStmt`, `OCIBind`, `OCIDefine`, `OCIParam`, `OCIDateTime`, `OCITime`, `OCIDate`, `sword`, `ub4`, `ub2`, `sb4`, `sb2`), status/attribute constants, and declarations for all 29 OCI entrypoints in-tree[^oci-hdr].
2. **Thread-Safe Lazy Runtime Resolution (`src/oracle_oci_api.cpp`)**: Link only against `${CMAKE_DL_LIBS}` in `CMakeLists.txt`[^cmake-lists]. On first call to `EnsureOCILoaded()`, acquire `g_oci_load_mutex` under atomic double-checked locking. Search `OCI_LIB_DIR`, `ORACLE_HOME/lib` + `ORACLE_HOME`, and system loader paths via `dlopen`/`dlsym` or `LoadLibraryA`/`GetProcAddress`, calling `ResolveOCISymbol` for all 29 function pointers or throwing `duckdb::IOException`[^oci-src].
3. **29-Symbol OCI C ABI Surface**: Alongside core handle, session, bind, define, and transaction calls, the resolved table includes `OCIEnvNlsCreate`, `OCIStmtPrepare2`, `OCIStmtRelease`, and the 6 datetime descriptor functions (`OCIArrayDescriptorAlloc`, `OCIArrayDescriptorFree`, `OCIDateTimeGetDate`, `OCIDateTimeGetTime`, `OCIDateTimeGetTimeZoneOffset`, `OCIDateTimeConstruct`)[^oci-hdr][^oci-src]. Free helpers (`OCIHandleFree`, `OCIDescriptorFree`, `OCIArrayDescriptorFree`) guard against `IsOCILoaded() == false` during teardown[^oci-src].

## Rejected Alternatives

| Alternative | Reason Rejected |
| :--- | :--- |
| Compile-time `<oci.h>` + `DT_NEEDED` linkage against `libclntsh` | Fails `duckdb/community-extensions` clean-runner compilation and crashes `LOAD oracle;` during `generate_docs.yml` when Instant Client is absent. |
| Bundling Oracle Instant Client inside the extension binary | Oracle Instant Client is proprietary (~80–240 MB per platform) and cannot be statically linked or redistributed in an MIT-licensed extension. |
| DPI-C (`odpi-c`) wrapper layer | Adds an extra abstraction over the 29 OCI functions already wrapped by `OracleContext`, `OracleConnectionManager`, and `oracle_utils.hpp` without removing the Instant Client requirement. |

## Consequences

- `make release`, `make debug`, `make lint`, `make test-unit`, and `INSTALL oracle FROM community; LOAD oracle;` execute with zero external Oracle SDK or runtime libraries installed.
- DuckDB `v2.0.1` (`main`, `v0.3.3`) and DuckDB `v1.5.6` (`feat/duckdb-v1.5.6`, `v0.2.4`) both build in `duckdb/community-extensions`.
- Adding a new OCI entrypoint requires declaring its C signature in `src/include/oracle_oci_api.hpp` and resolving it via `ResolveOCISymbol` in `src/oracle_oci_api.cpp::EnsureOCILoaded`.
