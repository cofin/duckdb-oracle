# Research Catalog

Open and un-promoted primary-source research documents reside in this directory as `<topic>_<YYYYMMDD>.md` until promoted into a feature specification under [`../specs/`](../specs/index.md) or synthesized into [`../knowledge/`](../knowledge/index.md).

- [Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit](encoding-and-codebase-audit_20261211.md) — Root-cause analysis of Polish diacritic corruption (`OCIEnvNlsCreate`, `AL32UTF8`, `SQLCS_NCHAR`), trailing-`0x00` `BLOB`/`RAW` truncation, catalog/pool/env bugs, performance and cleanup audit, test-stack verification, and DuckDB `v2.0.1` + `v1.5.6` community extension release strategy.
- [Maximum Non-Breaking Performance Optimization Audit (2x-10x+)](performance-20pct-optimization_20261211.md) — Code-verified network RTT elimination, OCI binary defines, async pipelining, parallel partition/`ROWID` scans, catalog batching, write commit fusion, and DuckDB 2.0 `OptimizerExtension` pushdown levers with zero breaking changes.


