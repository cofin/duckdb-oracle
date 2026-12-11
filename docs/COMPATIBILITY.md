# DuckDB Compatibility Matrix

This document tracks the compatibility between the DuckDB Oracle extension and DuckDB versions.

| DuckDB Version | Extension Version | Status | Tested Date | Notes |
|----------------|-------------------|--------|-------------|-------|
| v1.4.1         | v0.1.0            | ✅ Compatible | 2025-11-24 | Initial Release |
| v1.4.3         | v0.1.0 (dev)      | ✅ Compatible | 2025-12-28 | Upgrade to DuckDB 1.4.3 LTS |
| v1.5.1         | v0.2.0            | ✅ Compatible | 2026-04-03 | GEOMETRY with CRS, JSON type mapping, dead code cleanup |
| v1.5.4         | v0.2.1            | ✅ Compatible | 2026-06-23 | DuckDB v1.5.4 upgrade |
| v1.5.5 | v0.2.2 | ✅ Compatible | 2026-07-22 | DuckDB v1.5.5 upgrade |
| v1.5.6 | v0.2.3 | ✅ Compatible | 2026-10-11 | DuckDB v1.5.6 upgrade |
| v1.5.6 | v0.2.4 | ✅ Compatible | 2026-11-15 | Exact DECIMAL/FLOAT write binding, `oracle_number_as`, exact `NUMBER` mappings, UTC session normalization |
| v1.5.6 | v0.2.5 | ✅ Compatible | 2026-12-11 | UTF-8 client character set independent of `NLS_LANG`, `NCHAR`/`NVARCHAR2`/`NCLOB` fidelity |
