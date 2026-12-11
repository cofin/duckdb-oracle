# C++17 Code False-Positive Suppressions (`FP-CPP-01`..`FP-CPP-03`)

Patterns listed below are verified intentional design choices. **DO NOT FLAG** matching code; cite the rule ID under `suppressed`.

## FP-CPP-01 — RAII Destruction-Order Member Placement

- **DO NOT FLAG** data members whose declaration order in a struct or class is constrained by reverse-order C++ destruction requirements (such as `std::shared_ptr<OCIEnv> env_owner` placed first in `OracleContext`, or `conn_handle`/`connection` declared before `stmt`/`stmthp` in `OracleScanState` and `OracleWriteGlobalState`).
- **Rationale:** Reordering these members causes use-after-free during OCI teardown.

## FP-CPP-02 — Symlinked Upstream DuckDB Style Configs

- **DO NOT FLAG** `.clang-format`, `.clang-tidy`, or `.editorconfig` settings inherited via symlinks into `duckdb/`.
- **Rationale:** Keeping them symlinked preserves upstream DuckDB extension formatting and lint compatibility.

## FP-CPP-03 — Plain Data Structs Using Public Members

- **DO NOT FLAG** pure aggregate / data-carrier `struct` definitions (`OracleBindData`, `OracleSettings`, `OracleColumnMetadata`, `OracleWriteColumnBuffer`) that expose public data fields without boilerplate getters/setters.
- **Rationale:** Matches DuckDB's own `FunctionData` and `GlobalTableFunctionState` conventions.
