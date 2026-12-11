---
type: Task
id: "tests-ci-docs-and-knowledge:t06"
chapter_id: tests-ci-docs-and-knowledge
title: "Integration Harness Cleanup & Dual NLS_LANG Encoding Verification"
description: "Remove LEGACY_INTEGRATION_TEMP_TEST_FILE from scripts/test_integration.sh and add env -u NLS_LANG and NLS_LANG=POLISH_POLAND.EE8MSWIN1250 verification runs for the UTF-8 encoding, pushdown, and write tests."
status: draft
worksheet_format: compact
state: completed
priority: P1
verification_strategy: integration_acceptance
depends_on:
  - "tests-ci-docs-and-knowledge:t01"
  - "tests-ci-docs-and-knowledge:t02"
read_set:
  - "scripts/test_integration.sh:22-37"
  - "scripts/test_integration.sh:138-163"
  - "scripts/test_integration.sh:269-320"
  - ".agents/bundles/knowledge/testing/duckdb-test-harness.md:1-150"
  - "test/AGENTS.md:1-24"
files:
  - scripts/test_integration.sh
  - .agents/bundles/knowledge/testing/duckdb-test-harness.md
tests: []
estimated_loc: 65
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
generated:
  by: "agent:bb-planner"
  at: "2026-12-11T01:16:07Z"
created_at: "2026-12-11T01:16:07Z"
commit: 304f0bd
tags: [oracle, encoding, nls-lang, harness, testing]
sources:
  - id: test-harness
    resource: "repo:scripts/test_integration.sh"
    title: "Containerized Oracle 23ai SQLLogicTest runner"
  - id: research-audit
    resource: "repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md"
    title: "Issue #50 NLS_LANG verification and legacy temp test cleanup audit"
completed_at: 2026-12-11T15:52:58Z
---

# Integration Harness Cleanup & Dual `NLS_LANG` Encoding Verification

## Objective & Scope Boundary

Clean up `LEGACY_INTEGRATION_TEMP_TEST_FILE` in `scripts/test_integration.sh` and extend the integration test runner to verify the UTF-8, `NCHAR`, pushdown, and write regression suites from `t01` and `t02` under both `NLS_LANG` unset and `NLS_LANG=POLISH_POLAND.EE8MSWIN1250`[^test-harness][^research-audit]. Do not modify C++ code or `.test` files in this task.

## Bounded Read Manifest

- `scripts/test_integration.sh:22-37`
- `scripts/test_integration.sh:138-163`
- `scripts/test_integration.sh:269-320`
- `test/AGENTS.md:1-24`

## Contracts & Edge Cases

1. **Remove `LEGACY_INTEGRATION_TEMP_TEST_FILE`**:
   - Delete `readonly LEGACY_INTEGRATION_TEMP_TEST_FILE="test/unit_tests/test_integration_temp.test"` (line 30).
   - Update `cleanup()` (line 141) to remove only `"${INTEGRATION_TEMP_TEST_FILE}"`.
   - Update the fallback smoke test block (lines 301 and 315) to write and execute `"${INTEGRATION_TEMP_TEST_FILE}"` instead of the removed legacy constant.
2. **Factor reusable `run_integration_test_file()` helper**:
   - Define `run_integration_test_file()` accepting `test_file` and optional `nls_lang_mode` (`inherit`, `unset`, or an explicit `NLS_LANG` value such as `POLISH_POLAND.EE8MSWIN1250`).
   - Substitute `${ORACLE_HOST}`, `${ORACLE_PORT}`, `${ORACLE_SERVICE}`, `${ORACLE_USER}`, `${ORACLE_PASSWORD}`, and `${ORACLE_CONNECTION_STRING}` into `${INTEGRATION_TEMP_TEST_FILE}` using the existing inline `python3` renderer.
   - Build the subprocess command array cleanly without exporting `NLS_LANG` into the parent shell:
     - `unset` mode: `env -u NLS_LANG` prefix.
     - explicit locale value: `env "NLS_LANG=${nls_lang_mode}"` prefix.
     - `inherit` mode: no `env` override.
     - Wrap `./build/release/test/unittest "${INTEGRATION_TEMP_TEST_FILE}"` with `timeout "${INTEGRATION_TEST_TIMEOUT}"` when `timeout` is installed.
   - Remove `${INTEGRATION_TEMP_TEST_FILE}` immediately after each run (and `cleanup()` still removes it on exit/failure).
3. **Dual `NLS_LANG` encoding regression passes**:
   - Run the full sorted `test/integration_tests/**/*.test` suite first via `run_integration_test_file "${test_file}" "inherit"`.
   - Immediately after the main loop succeeds, run the three Issue #50 encoding suites against the same running Oracle 23ai container:
     - `test/integration_tests/oracle/type_conversion.test`
     - `test/integration_tests/oracle/pushdown.test`
     - `test/integration_tests/oracle/write.test`
     once with `nls_lang_mode="unset"` (`env -u NLS_LANG`, proving unset `NLS_LANG` does not degrade to 7-bit `US7ASCII`) and once with `nls_lang_mode="POLISH_POLAND.EE8MSWIN1250"` (proving single-byte Polish `NLS_LANG` neither emits CP1250 bytes nor activates Polish linguistic sort order).
   - Keep `set -euo pipefail`, Google Shell Style comments, `--keep-container`/`--no-cleanup`/`--show-logs`, and `ORACLE_IMAGE` / `SKIP_BUILD` environment overrides intact.
4. **Update `.agents/bundles/knowledge/testing/duckdb-test-harness.md`**:
   - Document the dual `NLS_LANG` pass (`env -u NLS_LANG` and `NLS_LANG=POLISH_POLAND.EE8MSWIN1250`) and removal of `LEGACY_INTEGRATION_TEMP_TEST_FILE`, and refresh `verified[]`.

## Test Matrix

| Case | Input | Expected |
| --- | --- | --- |
| Shell syntax & legacy constant removal | `bash -n scripts/test_integration.sh` and grep for `LEGACY_INTEGRATION_TEMP_TEST_FILE` | Zero syntax errors and zero references to `LEGACY_INTEGRATION_TEMP_TEST_FILE` |
| Unset `NLS_LANG` encoding pass | `env -u NLS_LANG` running `type_conversion.test`, `pushdown.test`, `write.test` | Polish diacritics, 4-byte emoji, `NCHAR`, and `VARCHAR2(1000 CHAR)` pass without ASCII corruption |
| Single-byte Polish `NLS_LANG` pass | `env NLS_LANG=POLISH_POLAND.EE8MSWIN1250` running `type_conversion.test`, `pushdown.test`, `write.test` | UTF-8 strings pass without CP1250 corruption and binary range pushdown matches DuckDB |
| Full offline + containerized chapter verification | `make release && make lint && make test-unit` + `./scripts/test_integration.sh` | All unit, lint, full integration, and dual-`NLS_LANG` checks pass with exit code `0` |

## Verification

- Fast shell check: `bash -n scripts/test_integration.sh && python3 -c 'import pathlib; assert "LEGACY_INTEGRATION_TEMP_TEST_FILE" not in pathlib.Path("scripts/test_integration.sh").read_text()'`
- Offline unit & lint baseline: `make lint && make test-unit`
- Live Oracle full suite + dual `NLS_LANG` check: `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh`

## Acceptance Criteria

- [ ] `LEGACY_INTEGRATION_TEMP_TEST_FILE` is removed from `scripts/test_integration.sh` and the fallback smoke test uses `${INTEGRATION_TEMP_TEST_FILE}`.
- [ ] `scripts/test_integration.sh` runs `type_conversion.test`, `pushdown.test`, and `write.test` under both `env -u NLS_LANG` and `env NLS_LANG=POLISH_POLAND.EE8MSWIN1250` without mutating the parent shell environment, and `.agents/bundles/knowledge/testing/duckdb-test-harness.md` documents the dual pass.
- [ ] `bash -n scripts/test_integration.sh`, `make lint`, `make test-unit`, and `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart ./scripts/test_integration.sh` all exit `0`.
