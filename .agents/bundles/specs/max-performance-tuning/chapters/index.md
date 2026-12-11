# Chapters

| Chapter | Title | Depends on | Planning | State |
| --- | --- | --- | --- | --- |
| [zero-rtt-pool-catalog-and-binary-scans](zero-rtt-pool-catalog-and-binary-scans/spec.md) | Zero-RTT Pool Release, Atomic Debug Stats, Catalog Batching & Native Binary Async Scans | none | complete | completed |
| [write-pipeline-optimizer-and-parallel-scans](write-pipeline-optimizer-and-parallel-scans/spec.md) | Write Pipeline Commit Fusion, DuckDB 2.0 OptimizerExtension, Expanded/Dynamic Pushdown & Parallel AS OF SCN Scans | `zero-rtt-pool-catalog-and-binary-scans` | complete | completed |
| [perf-benchmarks-fidelity-and-docs](perf-benchmarks-fidelity-and-docs/spec.md) | Fidelity Regression Tests, 6-Workload Benchmark Runner & OKF Knowledge Synchronization | `zero-rtt-pool-catalog-and-binary-scans`, `write-pipeline-optimizer-and-parallel-scans` | complete | completed |
