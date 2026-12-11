# AGENTS.md — `duckdb-oracle`

Native C++17 DuckDB extension (`v0.3.3` on `main` targeting DuckDB `v2.0.1`; `v0.2.4` on `feat/duckdb-v1.5.6` targeting DuckDB `v1.5.6`) providing direct read and write access to Oracle databases via in-tree OCI C ABI declarations and lazy runtime dynamic loading (`dlopen`/`LoadLibraryA`).

## Context Pointers

- **OKF v0.3 Bundle Root**: [.agents/bundles/index.md](.agents/bundles/index.md)
- **Project Workflow & Verification Checks**: [.agents/bundles/knowledge/workflow.md](.agents/bundles/knowledge/workflow.md)
- **Knowledge Base Index**: [.agents/bundles/knowledge/index.md](.agents/bundles/knowledge/index.md)
- **Testing Rules**: [test/AGENTS.md](test/AGENTS.md)
- **Project-Local Skills & Subagents**: [.agents/skills/index.md](.agents/skills/index.md)
  - Oracle OCI (`OCI`): [.agents/skills/oracle-oci/SKILL.md](.agents/skills/oracle-oci/SKILL.md) | [.agents/skills/review-oracle-oci/SKILL.md](.agents/skills/review-oracle-oci/SKILL.md)
  - DuckDB Extension (`DDB`): [.agents/skills/duckdb-extension/SKILL.md](.agents/skills/duckdb-extension/SKILL.md) | [.agents/skills/review-duckdb-extension/SKILL.md](.agents/skills/review-duckdb-extension/SKILL.md)
  - C++17 Code Quality (`CPP`): [.agents/skills/cpp-code/SKILL.md](.agents/skills/cpp-code/SKILL.md) | [.agents/skills/review-cpp-code/SKILL.md](.agents/skills/review-cpp-code/SKILL.md)

## Canonical Developer Commands

```bash
# Install Oracle Instant Client runtime for local integration tests (Linux)
make configure_oci

# Build release or debug extension (requires zero Oracle SDK installed)
make release
make debug

# Run fast offline unit / smoke tests (zero Oracle SDK or container required)
make test-unit

# Run a single sqllogictest file during tight TDD loops
./build/release/test/unittest "test/unit_tests/test_public_surface.test"

# Run clang-format and clang-tidy verification (use direct clang-format + make tidy-check when offline)
make lint
clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && make tidy-check

# Clean stale CMake caches when switching between C++17 (main) and C++11 (feat/duckdb-v1.5.6)
make clean-all && rm -rf build/tidy

# Run full containerized Oracle 23ai integration test suite (set ORACLE_IMAGE / TZ as needed)
make integration
TZ=America/New_York ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart SKIP_BUILD=1 make integration

# Bump extension version in description.yml
make bump-version bump=patch
```

## Non-Negotiable Invariants

- **Zero Compile-Time / Load-Time OCI SDK Dependency**: Declare all OCI symbols in-tree (`src/include/oracle_oci_api.hpp`), link only against `${CMAKE_DL_LIBS}` in `CMakeLists.txt`, and load `libclntsh.so` / `libclntsh.dylib` / `oci.dll` lazily on first connection (`src/oracle_oci_api.cpp`). `make test-unit` and `LOAD oracle;` must succeed without Oracle Instant Client installed.
- **DuckDB 2.0 Vector Cardinality**: Always call `output.SetChildCardinality(count)` (never `SetCardinalityUnsafe(count)`) after mutating flat vectors via `FlatVector::GetDataMutable`, `FlatVector::SetNull`, or `StringVector::AddString`.
- **RAII Handle & Pool Safety**: Keep `std::shared_ptr<OCIEnv> env_owner` as the first member of `OracleContext`, wrap statements in `OCIHandlePtr<OCIStmt>`, roll back uncommitted transactions (`OCITransRollback`) and check `OCIPing` on connection return, and never open nested metadata connections while holding a pooled connection when `oracle_connection_limit = 1`.
- **Numeric & Timezone Fidelity**: Bind `FLOAT`/`DOUBLE` writes as shortest decimal text (`SQLT_CHR` via `duckdb_fmt::format`, rejecting `NaN`/`Infinity`) unless targeting `BINARY_FLOAT`/`BINARY_DOUBLE`; configure session `TIME_ZONE = '+00:00'` with `NLS_TIMESTAMP_TZ_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FFTZH:TZM'` (no space before offset).
- **C++17 Code Organization**: Include each `.cpp`'s own header first; order class declarations `public:` (types/aliases -> constructors/destructor/assignment -> public methods) -> `protected:` -> `private:` (private helper methods before data members, while strictly preserving RAII destruction-order invariants such as `env_owner` first and `conn_handle`/`connection` before `stmt`/`stmthp`); place file-private helpers in an anonymous `namespace { ... }` in `.cpp` (never leaking internal helpers into headers), merge single-class helpers onto their owning class as private methods, define class methods in `.cpp` matching header declaration order, avoid dead code/redundant wrappers, and pass `clang-format` + `clang-tidy`.
- **Git & Release Hygiene**: Use signed Conventional Commits (`<type>(<scope>): <summary>`). Never create or mutate Git tags, never push without explicit user instruction, and never overwrite `variegata:` with `vcpkg_commit`.

<!-- project-customization: start -->
<!-- project-customization: end -->
