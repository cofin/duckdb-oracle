# Planner Notes — `encoding-reliability-and-cleanup`

## Revision Round 1 Rationale (2026-12-11)

This revision resolves both independent spec review findings (`R-01` Critical and `R-02` Important) and eliminates downstream OKF URI drift caused by retiring `SetOracleOutputValue`.

### R-01: Intermediate `SQLT_STR` Trailing-NUL Safety Between Step 1 (`t02`) and Step 2 (`t04` / `t05`)

- **Root cause**: `scan-write-pushdown-and-catalog:t02` previously removed trailing-`'\0'` stripping from `RawSlice()` while `src/oracle_scan.cpp:639` (`OracleInitGlobal`) and `src/oracle_connection.cpp:102` (`QueryWithStringBinds`) still defined non-BLOB columns using `SQLT_STR`. Because OCI `SQLT_STR` includes the trailing NUL byte in `return_lens` (`rlenp`), every non-BLOB column (`VARCHAR`, `BIGINT`, `FLOAT`, `DOUBLE`, `DECIMAL`, `TIMESTAMP`) and metadata integer fetch between `t02` and `t04`/`t05` would carry a trailing `'\0'`.
- **Resolution**:
  - `scan-write-pushdown-and-catalog:t02` now uses exact `(data, length)` slicing (`RawSlice`, `TrimmedSlice`, `ReadOracleString`) throughout `PopulateOracleOutputColumn` and inside `SetOracleOutputValue`'s `LogicalTypeId::BLOB` branch so `SQLT_BIN` preserves trailing `0x00` bytes immediately.
  - Temporary file-private `LegacyStrSlice`, `LegacyTrimmedSlice`, and `LegacyReadOracleString` helpers inside `src/oracle_type_conversion.cpp`'s anonymous namespace retain trailing-`'\0'` stripping exclusively for legacy non-BLOB `SQLT_STR` branches in `SetOracleOutputValue` and for `TryParseOracleMetadataInt` / `TryParseOracleMetadataIndex`.
  - Unused `SetStringLikeValue`, `ParseDecimal`, and `TrimmedText` are removed immediately in `t02`.
  - `scan-write-pushdown-and-catalog:t04` switches `src/oracle_scan.cpp` atomically from `SQLT_STR` + `SetOracleOutputValue` to `SQLT_CHR` + `PopulateOracleOutputColumn`, and `t05` switches `src/oracle_connection.cpp` from `SQLT_STR` to `SQLT_CHR`.

### R-02: Dead-Code Retirement & Cross-TU Linkage Hygiene (`CPP-02`, `CPP-05`)

- **Root cause**: After `t04` migrates the sole `SetOracleOutputValue` caller (`src/oracle_scan.cpp:750`) and `t07` removes the sole external `OracleBindInternal` caller (`src/storage/oracle_table_entry.cpp:284`), no task retired `SetOracleOutputValue` / header-public `OracleConversionContext` (~75 dead lines) or moved `OracleBindInternal` out of `src/include/oracle_table_function.hpp` and dropped its dead `bind_data_ptr`, `state`, and `reject_bare_identifier` parameters and dead `if (state)` branch.
- **Task split rationale**: Expanding `scan-write-pushdown-and-catalog:t08` to cover all three retirement surfaces would bundle 7 files across 3 unrelated subsystems. That would exceed the 3-file per-task limit and needlessly block OCI statement retirement behind `t07`. Instead, Chapter 2 splits the retirement cleanly across separate, focused tasks (`<= 3` files each):
  - `scan-write-pushdown-and-catalog:t08` (Step 3, 3 files, depends on `t04`, `t05`, `t06`): retires `AllocateOCIStatement`, `AllocateSharedOCIStatement`, and `OCIStmtPrepare`.
  - `scan-write-pushdown-and-catalog:t09` (Step 3, 2 files, depends on `t04`, `t05`, runs in parallel with `t07` and `t08`): retires `SetOracleOutputValue` and the temporary `Legacy*` `SQLT_STR` shims, moves `struct OracleConversionContext` into `src/oracle_type_conversion.cpp`'s anonymous namespace, and switches `TryParseOracleMetadataInt` / `TryParseOracleMetadataIndex` to `TrimmedSlice`.
  - `scan-write-pushdown-and-catalog:t10` (Step 4, 2 files, depends on `t07`): removes `OracleBindInternal` and unused `class OracleCatalogState;` from `src/include/oracle_table_function.hpp`, moves `OracleBindInternal` into `namespace { ... }` in `src/oracle_scan.cpp`, drops dead `bind_data_ptr`, `state`, and `reject_bare_identifier` parameters plus the dead `if (state)` branch, and updates the two call sites in `OracleScanBind` and `OracleQueryBind`.

### Downstream OKF Knowledge & YAML Hygiene Alignment

- Because `t09` retires `SetOracleOutputValue` and `t04`/`t05`/`t08` retire `SQLT_STR` and `OCIStmtPrepare`, two additional knowledge chapters (`.agents/bundles/knowledge/domains/oracle-oci.md` and `.agents/bundles/knowledge/patterns/oci-batch-operations.md`) had `repo:src/oracle_type_conversion.cpp::SetOracleOutputValue` source URIs and stale `SQLT_STR`/`OCIStmtPrepare` documentation. Added `tests-ci-docs-and-knowledge:t07` (Step 1, 2 files, separate from `t01`..`t05`) to keep the full OKF v0.3 bundle clean under `bb validate --okf --strict` after Chapter 2 completes, and updated `tests-ci-docs-and-knowledge:t05` to refresh `patterns/oci-raii-handles.md`'s Bind Phase description for zero-RTT `OracleTableEntry::GetScanFunction`.
- Quoted colon-containing `current_task` values across root and chapter `spec.md` frontmatter per the plan schema card.
