# Change Log

## 2026-12-11

- 2026-12-11 `review`: Completed independent multi-specialist review of `max-performance-tuning` (`d90772d`, `f2d9284`, `66879cd`) across Oracle OCI, DuckDB 2.0 extension, and C++17 quality reviewers, fixed all verified issues, and re-verified `make release`, `clang-format`, `make tidy-check`, `make test-unit`, live Oracle UTC + `TZ=America/New_York` integration suites, and `bb validate --okf --strict`.
- 2026-12-11 `sync`: Closed 0 task(s), recorded 0 commit(s), freed 0 claim(s), updated 1 file(s).
- 2026-12-11 `sync`: Closed 0 task(s), recorded 25 commit(s), freed 0 claim(s), updated 4 file(s).
- 2026-12-11 `sync`: Closed 0 task(s), recorded 0 commit(s), freed 0 claim(s), updated 1 file(s).
- 2026-12-11 `sync`: Closed 0 task(s), recorded 0 commit(s), freed 0 claim(s), updated 1 file(s).
- 2026-12-11 `sync`: Closed 0 task(s), recorded 5 commit(s), freed 0 claim(s), updated 2 file(s).
- 2026-12-11 `sync`: Closed 0 task(s), recorded 18 commit(s), freed 0 claim(s), updated 4 file(s).
- 2026-12-11 `sync`: Closed 0 task(s), recorded 0 commit(s), freed 0 claim(s), updated 4 file(s).
- 2026-12-11 `sync`: Closed 0 task(s), recorded 0 commit(s), freed 0 claim(s), updated 4 file(s).
- 2026-12-11 `sync`: Closed 0 task(s), recorded 0 commit(s), freed 0 claim(s), updated 2 file(s).
- `plan` - Planned `encoding-reliability-and-cleanup` (3 chapters, 23 tasks covering Issue #50 UTF-8/`AL32UTF8`/`SQLCS_NCHAR`, binary integrity, statement caching, pool/catalog reliability, performance, tests, CI/docs/OKF sync) and `release-and-community-extensions-submission` (post-merge PR #52, `v0.3.4`/`v0.2.5`, and `duckdb/community-extensions` PR), and added the `cpp-code` skill and `cpp-code-reviewer` agent alongside updated Oracle OCI and DuckDB extension review checklists.
- `migrate` - Upgraded `.agents/` bundle from OKF `v0.2` to `v0.3` (`okf_version: "0.3"`, `repo:` source URIs, `x-domain`/`x-scope` extension keys, inline `[^id]` citations without body definitions, `slow_check_targets: ["integration"]`), updated `AGENTS.md`, added `test/AGENTS.md`, aligned paired reviewer/specialist subagents (`preloadSkills` + `tools`), removed promoted research note `.agents/bundles/research/number-and-type-fidelity_20261115.md`, and synchronized docs to DuckDB `v2.0.1` (`8d78114e90`) / extension `v0.3.3` (`91fca40`).
- `archive` - Archived `unconstrained-number` (Exact round-trip for Oracle NUMBER and related type fidelity) — 4 task(s) closed; removed from `specs/`.

## 2026-11-15

- `learn` - Synced 4 completed, 0 stale claims, synced 1 spec(s).
- `learn` - Completed `unconstrained-number` (`997a5d3`, `ceeb56a`, `2e98073`, `e4eca72`, `1309446`, `499ea2c`) fixing `FLOAT`/`DOUBLE` `SQLT_CHR` decimal writes, adding `oracle_number_as` and bounded `DECIMAL` rules, normalizing session `TIME_ZONE = '+00:00'` and `NLS_TIMESTAMP_TZ_FORMAT`, adding `ADR-002` and `type-fidelity-limitations.md`, and syncing write-pipeline, OCI batch, harness, and `AGENTS.md` docs on `fix/unconstrained-number`.
- `setup` - Aligned OKF v0.2 bundle (`normalized_setup_state`, `updated_bundle_index`, `updated_gitignore`).

## 2026-11-07

- `setup` - Aligned `.agents/` to OKF `v0.2` (`AGENTS.md`, `.agents/setup-state.json`, `.agents/.gitignore`, `.agents/bundles/**`, `.agents/skills/**`, `.agents/agents/**`) — Removed retired `.agents/skills/flow-memory-keeper/` and `.agents/transactions/`, added frontmatter-free subdirectory `index.md` catalogs (`product/`, `research/`, `specs/`) and root `AGENTS.md`, added `ADR-001` (`decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md`), upgraded all 16 OKF chapters with bounded `<!-- truth: start -->` blocks, `generated`/`verified` metadata (`36539f3`), `sources` + `[^id]` footnotes, and `v0.3.1` / `variegata` parity, and generated stack-specific domain/review skills (`oracle-oci`, `duckdb-extension`, `review-oracle-oci`, `review-duckdb-extension`) and paired subagents (`oracle-oci-{reviewer,specialist}`, `duckdb-extension-{reviewer,specialist}`).

## 2026-10-31

- `learn` - Synthesized OKF v0.2 knowledge chapter on DuckDB Community Extensions registry (`.agents/bundles/knowledge/domains/community-extensions.md`, `knowledge/index.md`) — Documented `duckdb/community-extensions` architecture, descriptor schema (`description.yml`), multi-track version routing (`repo.ref` vs `repo.variegata`), zero-compile-time-dependency invariants (`oracle_oci_api.hpp` C ABI + lazy runtime dynamic loading), upstream documentation compatibility matrix mechanics (`scripts/compatibility_matrix.py`), and version bumping automation rules.

## 2026-10-22

- `learn` - Refined user-facing documentation and synchronized OKF v0.2 bundle (`README.md`, `description.yml`, `CHANGELOG.md`, `CONTRIBUTING.md`, `SECURITY.md`, `docs/*`, `test/README.md`, `scripts/bump_duckdb_version.sh`) — Simplified prose, removed acronym-heavy lists and C++ symbol internals from user guides, added `[0.3.0]` release notes to `CHANGELOG.md`, moved the version table to the end of `docs/COMPATIBILITY.md` for `scripts/bump_duckdb_version.sh`, removed bogus `variegata:` vcpkg commit replacement in `scripts/bump_duckdb_version.sh`, and synced `oracle_prefetch_rows = 1024` / `oracle_array_size = 256` across OKF chapters.

## 2026-10-21

- `learn` - Resynthesized OKF v0.2 knowledge base and product guidelines for DuckDB `v2.0.0` (`8b6ce38`) — Updated `domains/duckdb-extension.md`, `architecture/duckdb-extension-architecture.md`, `patterns/duckdb-pushdown.md`, `patterns/duckdb-write-pipeline.md`, `patterns/oci-batch-operations.md`, `testing/duckdb-test-harness.md`, `gotchas/oracle-oci.md`, and `product/product-guidelines.md` with DuckDB 2.0 `SetChildCardinality`, `UnifiedVectorFormat`, `Identifier`/`Expression` accessors, `TableFunction` optimizer hooks, and lazy runtime `libclntsh` loading contracts.
- `archive` - Archived `duckdb-2-0-community-ext` (`8b6ce38`) — Upgraded `duckdb` submodule to `v2.0.0` (`d54cbbe3df`) and `extension-ci-tools` to `v2.0-cyanoptera` (`78bd1e4abb`) with C++17 baseline, migrated `DUCKDB_CPP_EXTENSION_ENTRY` and DuckDB 2.0 C++ APIs, wired `TableFunction` optimizer callbacks, removed dead code and optimized scan/write hot paths, replaced build-time `libclntsh` linkage with lazy runtime `dlopen`/`LoadLibrary` loading (`src/include/oracle_oci_api.hpp`, `src/oracle_oci_api.cpp`), prepared `description.yml` (`v0.3.0`) for `duckdb/community-extensions`, and verified all 17 unit test files and 22 integration test files against `gvenzl/oracle-free`.

## 2026-10-11

- `archive` - Archived `github-issues-20-21-22` (`18d964b`) — Refactored `OracleCatalog` and `OracleSchemaEntry` to inherit directly from `Catalog` and `SchemaCatalogEntry` with cache-generation synchronization and resilient metadata scanning (#21), improved unsigned extension release packaging and Windows/local installation docs (#20, #22), and verified all 17 unit test files (196 assertions) and 22 integration test files against `gvenzl/oracle-free:23-slim`.
- `archive` - Archived `codebase-remediation-prd` (`efd1b5f`) — Completed DuckDB v1.5.6 (`v0.2.3`) codebase and CI/CD remediation, verified via `cmake`, `clang-tidy` (0 warnings), `format-check`, and `make test-unit` (186 assertions in 17 test cases).
- `archive` - Archived `test-suite-docs-alignment` (`f3d69e7`) — Consolidated duplicate unit/integration `.test` files, enabled `SDO_GEOMETRY` integration test (`test/integration_tests/oracle/spatial.test`), parameterized credentials, and aligned `README.md`, `CHANGELOG.md`, `CONTRIBUTING.md`, `SECURITY.md`, `docs/RELEASE.md`, and OKF chapters.
- `archive` - Archived `ci-build-release-hardening` (`9e8daba`) — Fixed daily PR churn in `duckdb-update-check.yml`, stabilized `release-unsigned.yml` and `integration-tests.yml`, fixed `$GITHUB_ENV` / macOS DMG cleanup in OCI setup scripts, added `TEST_DIR` in `extension_config.cmake`, and aligned `description.yml` license to `MIT`.
- `archive` - Archived `storage-catalog-write-pipeline` (`50c226f`) — Isolated per-`ATTACH` `OracleCatalogState`, released pooled metadata connections immediately after each query, parameterized metadata queries with bind variables, routed cross-schema/synonym inserts via `OracleCatalog::PlanInsert`, and bound Oracle `DATE` writes via `SQLT_ODT` (`OCIDate`).
- `archive` - Archived `scan-pushdown-types` (`9ccccc3`) — Fixed `VECTOR_SERIALIZE(... RETURNING CLOB)`, sized special/rewritten scan buffers to `65535` bytes with indicator truncation detection before `OCI_SUCCESS_WITH_INFO`, implemented SQL projection pushdown in `OracleInitGlobal`, added `as_of_scn` / `as_of_timestamp` flashback scan parameters, and improved `oracle_execute` and scalar functions.
- `archive` - Archived `oci-connection-lifecycle` (`62ebfb9`) — Co-owned `std::shared_ptr<OCIEnv>` in `OracleContext`, improved `ScopedTnsAdmin`, added `OCITransRollback` and `IsOracleContextHealthy` (`OCIPing`) on connection pool release/checkout, added SEPS (`/@alias`) wallet authentication, added `oracle_call_timeout_ms` and `oracle_stmt_cache_size`, and preserved per-`ATTACH` options in `GetOracleSettings`.
- `setup` - Initialized OKF v0.2 knowledge bundle for `duckdb-oracle` and synthesized 12 authoritative OKF knowledge chapters covering Oracle OCI C++ development, DuckDB vectorized engine & extension architecture, pushdown/write pipelines, testing harnesses, and project management standards.
