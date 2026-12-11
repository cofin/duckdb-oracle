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
    at: 2026-12-11T05:26:00Z
    commit: 293c117
sources:
  - id: oci-hdr
    resource: repo:src/include/oracle_oci_api.hpp
    title: In-tree OCI C ABI types, constants, and 23 function signatures
  - id: oci-src
    resource: repo:src/oracle_oci_api.cpp::EnsureOCILoaded
    title: Thread-safe lazy dlopen/LoadLibraryA OCI symbol loader
  - id: cmake-lists
    resource: repo:CMakeLists.txt
    title: CMake build linking only against CMAKE_DL_LIBS
---

# ADR-001: In-Tree OCI C ABI Declarations & Lazy Runtime Dynamic Loading

<!-- truth: start -->
- Declare all OCI types, constants, and 23 function signatures in-tree in `src/include/oracle_oci_api.hpp` (`#pragma once`, never `#include <oci.h>`)[^oci-hdr].
- Link `oracle_extension` and `oracle_loadable_extension` solely against `${CMAKE_DL_LIBS}` in `CMakeLists.txt` with zero build-time `DT_NEEDED` dependency on `libclntsh`[^cmake-lists].
- Resolve `libclntsh.so` / `libclntsh.dylib` / `oci.dll` lazily in `EnsureOCILoaded()` (`src/oracle_oci_api.cpp`) via atomic double-checked locking (`std::atomic<bool>` + `std::mutex`) on first connection (`OracleConnectionManager::GetOrCreateEnv()`). `INSTALL oracle FROM community; LOAD oracle;` and `make test-unit` succeed without Instant Client installed[^oci-src].
<!-- truth: end -->

## Context

Official DuckDB community extensions (`duckdb/community-extensions`) are compiled, tested, signed, and documented inside clean upstream GitHub Actions runners (`ubuntu-latest`, `macos-latest`, `windows-latest`) that do not have Oracle Instant Client SDK headers (`<oci.h>`) or shared libraries (`libclntsh.so`, `libclntsh.dylib`, `oci.dll`) installed. Furthermore, the upstream documentation generator (`generate_docs.yml` / `scripts/generate_md.sh`) executes `FORCE INSTALL oracle; LOAD oracle;` on an unmodified runner to introspect extension functions and settings.

Any build-time requirement on `<oci.h>` or load-time dynamic linker dependency (`DT_NEEDED` on `libclntsh`) causes community CI builds and `LOAD oracle;` introspection to fail immediately.

## Decision

1. **In-Tree OCI C ABI Declarations (`src/include/oracle_oci_api.hpp`)**: Maintain minimal C ABI type aliases (`OCIEnv`, `OCIError`, `OCISvcCtx`, `OCIServer`, `OCISession`, `OCIStmt`, `OCIBind`, `OCIDefine`, `OCIDate`, `sword`, `ub4`, `ub2`, `sb4`, `sb2`), status/attribute constants, and declarations for all 23 OCI entrypoints directly in-tree[^oci-hdr].
2. **Thread-Safe Lazy Runtime Symbol Resolution (`src/oracle_oci_api.cpp`)**: Link only against `${CMAKE_DL_LIBS}` in `CMakeLists.txt`[^cmake-lists]. On first call to `EnsureOCILoaded()` (invoked by `OracleConnectionManager::GetOrCreateEnv()` and OCI wrappers such as `OCIEnvNlsCreate`), acquire `g_oci_load_mutex` under atomic double-checked locking. Search `OCI_LIB_DIR`, `ORACLE_HOME/lib`, `ORACLE_HOME`, and system loader paths via `dlopen`/`dlsym` or `LoadLibraryA`/`GetProcAddress`, resolving all 23 function pointers or throwing `duckdb::IOException`[^oci-src].

## Rejected Alternatives

| Alternative | Reason Rejected |
| :--- | :--- |
| Compile-time `<oci.h>` + `DT_NEEDED` linkage against `libclntsh` | Fails `duckdb/community-extensions` clean-runner compilation and crashes `LOAD oracle;` during `generate_docs.yml` when Instant Client is not installed on the host. |
| Bundling Oracle Instant Client inside the extension binary | Oracle Instant Client is proprietary (~80–240 MB per platform) and cannot be statically linked or redistributed inside an MIT-licensed community extension binary. |
| DPI-C (`odpi-c`) wrapper layer | Adds an extra abstraction layer over the 23 OCI functions already encapsulated by `OracleContext`, `OracleConnectionManager`, and `oracle_utils.hpp` without removing the runtime Instant Client requirement. |

## Consequences

- `make release`, `make debug`, `make lint`, `make test-unit`, and `INSTALL oracle FROM community; LOAD oracle;` execute with zero external Oracle SDK or runtime libraries installed.
- Both DuckDB `2.0.1` (`main`, `v0.3.3`) and DuckDB `1.5.6` (`feat/duckdb-v1.5.6`) build in `duckdb/community-extensions`.
- Adding a new OCI entrypoint requires declaring its C signature in `src/include/oracle_oci_api.hpp` and resolving its symbol in `src/oracle_oci_api.cpp::EnsureOCILoaded`.
