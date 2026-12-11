---
type: Task
id: "release-approval-and-main-v034:t03"
chapter_id: release-approval-and-main-v034
title: "Update CHANGELOG.md and docs/COMPATIBILITY.md for v0.3.3 and v0.3.4"
description: "Backfill the published v0.3.3 DuckDB v2.0.1 entry and add v0.3.4 release notes in CHANGELOG.md, and append the v2.0.1 / v0.3.4 compatibility row in docs/COMPATIBILITY.md."
worksheet_format: compact
status: draft
state: pending
priority: P1
verification_strategy: documentation_validation
depends_on:
  - "release-approval-and-main-v034:t01"
read_set:
  - "CHANGELOG.md:1-40"
  - "docs/COMPATIBILITY.md:1-39"
  - ".agents/bundles/specs/encoding-reliability-and-cleanup/spec.md:90-166"
files:
  - CHANGELOG.md
  - docs/COMPATIBILITY.md
tests: []
estimated_loc: 45
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
created_at: 2026-12-11T02:40:00Z
commit: null
tags: [release, changelog, docs, compatibility]
sources:
  - id: changelog
    resource: "repo:CHANGELOG.md"
    title: "Release changelog on main"
  - id: compat-doc
    resource: "repo:docs/COMPATIBILITY.md"
    title: "DuckDB version compatibility matrix"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Summary of merged v0.3.4 encoding, reliability, performance, and cleanup fixes"
  - id: gh-52
    resource: "https://github.com/cofin/duckdb-oracle/pull/52"
    title: "GitHub PR #52: manual release approval workflow"
---

# Update CHANGELOG.md and docs/COMPATIBILITY.md for v0.3.3 and v0.3.4

## Objective & Scope Boundary

Bring `CHANGELOG.md` and `docs/COMPATIBILITY.md` on `main` into parity with the published `v0.3.3` release and the upcoming `v0.3.4` release[^changelog][^compat-doc][^encoding-spec]. Do not edit `description.yml`, `.bumpversion.toml`, or `test/unit_tests/test_extension_metadata.test` (`t02`), and keep the 3-step `### Library Search Order` in `docs/COMPATIBILITY.md` untouched.

## Bounded Read Manifest

- `CHANGELOG.md:1-40`
- `docs/COMPATIBILITY.md:1-39`
- `.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md:90-166`

## Contracts & Edge Cases

1. **`CHANGELOG.md` additions (newest first, above `## [0.3.2] - 2026-11-15`)**:
   - Add `## [0.3.3] - 2026-11-26` with `### Changed` documenting commit `91fca40` (upgraded DuckDB submodule, CI workflows, and release matrix to DuckDB `v2.0.1`).
   - Add `## [0.3.4] - <YYYY-MM-DD>` (release UTC date) with:
     - `### Fixed`:
       - **UTF-8 & National Character Encoding (Issue #50)**: Switched OCI environment creation to `OCIEnvNlsCreate(..., 873, 873)` (`AL32UTF8`) with `OCI_NCHAR_LITERAL_REPLACE_ON`, propagated `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` across defines/binds, emitted `N'...'` literals for `NVARCHAR2` pushdown, switched text defines to `SQLT_CHR` with `OCI_ATTR_CHAR_USED` UTF-8 sizing, and pinned session `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'`.
       - **Binary `BLOB` / `RAW` / `LONG RAW` Integrity**: Stopped stripping trailing `0x00` bytes on `SQLT_BIN` binary payloads.
       - **Catalog & Connection Pool Reliability**: Isolated `V$INSTANCE` from `PRODUCT_COMPONENT_VERSION` for non-DBA `JSON_SERIALIZE` detection, preserved `ATTACH`-pinned `current_schema` across `oracle_clear_cache()`, made `OracleConnectionPool::stale` atomic, and cached `ORACLE_DEBUG` env lookup. Synced checkout timeouts and cache sizes, honored `oracle_call_timeout_ms = 0`, guarded non-finite `SQLT_ODT` timestamps, and compared all semantic fields in `OracleBindData::Equals`.
     - `### Changed`:
       - **Statement Caching & Scan/Write Performance**: Enabled `OCI_STMT_CACHE` with `OCIStmtPrepare2`/`OCIStmtRelease`, ran `OCIPing` after 30s idle, and removed redundant `OCI_DESCRIBE_ONLY` round-trips on attached tables. Tightened buffer floors, hoisted type dispatch, parsed `DECIMAL` into flat vectors, batched 64 metadata rows, and formatted `VECTOR` writes via `duckdb_fmt::memory_buffer`.
       - **Release Approval & CI Parity**: Required manual approval on the `release` GitHub Environment before publishing releases (PR #52) and aligned distribution workflow `exclude_archs` with `description.yml`[^gh-52].
2. **`docs/COMPATIBILITY.md`**:
   - Append `| v2.0.1 | v0.3.4 | ✅ Compatible | <YYYY-MM-DD> | UTF-8/NCHAR encoding (Issue #50), binary integrity, statement caching, pool and catalog reliability |` below the `v0.3.3` row.
   - Keep all existing rows (`v0.1.0` through `v0.3.3`) and `### Library Search Order` intact.
3. **House prose compliance**:
   - Zero exclamation marks, zero standalone `---` body rules, and clean Markdown table pipes.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Changelog continuity | Inspect headings in `CHANGELOG.md` | Ordered `## [0.3.4]`, `## [0.3.3] - 2026-11-26`, `## [0.3.2] - 2026-11-15` with zero gaps |
| Compatibility matrix row | Inspect tail of `docs/COMPATIBILITY.md` | Contains `v2.0.1` / `v0.3.4` row with matching date and zero broken pipes |
| Prose lint | `bb design check CHANGELOG.md docs/COMPATIBILITY.md --json` | Zero errors or warnings |

## Verification

```bash
python3 -c '
import pathlib
cl = pathlib.Path("CHANGELOG.md").read_text()
assert "## [0.3.4]" in cl and "## [0.3.3] - 2026-11-26" in cl
assert cl.index("## [0.3.4]") < cl.index("## [0.3.3] - 2026-11-26") < cl.index("## [0.3.2]")
cm = pathlib.Path("docs/COMPATIBILITY.md").read_text()
assert "| v2.0.1 | v0.3.4 |" in cm
print("CHANGELOG.md and docs/COMPATIBILITY.md verified")
'
bb design check CHANGELOG.md docs/COMPATIBILITY.md --json
```

## Acceptance Criteria

- [ ] `CHANGELOG.md` contains `## [0.3.3] - 2026-11-26` and `## [0.3.4]` above `## [0.3.2]` summarizing all merged fixes and PR #52 approval.
- [ ] `docs/COMPATIBILITY.md` includes the `v2.0.1` / `v0.3.4` row while preserving prior rows and the 3-step library search order.
- [ ] Verification script and `bb design check` exit `0`.
