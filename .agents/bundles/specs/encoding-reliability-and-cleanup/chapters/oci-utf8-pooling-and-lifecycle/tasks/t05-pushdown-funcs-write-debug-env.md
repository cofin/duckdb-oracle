---
type: Task
id: "oci-utf8-pooling-and-lifecycle:t05"
chapter_id: oci-utf8-pooling-and-lifecycle
title: "Migrate remaining ORACLE_DEBUG getenv checks in pushdown, functions, and write paths"
description: "Replace all 13 remaining hot-path getenv(\"ORACLE_DEBUG\") calls across src/oracle_pushdown.cpp, src/oracle_functions.cpp, and src/storage/oracle_write.cpp with OracleDebugEnabled()."
worksheet_format: compact
status: draft
state: completed
priority: P2
verification_strategy: characterization
depends_on: ["oci-utf8-pooling-and-lifecycle:t02"]
read_set:
  - "src/oracle_pushdown.cpp:220-290"
  - "src/oracle_pushdown.cpp:490-540"
  - "src/oracle_functions.cpp:45-125"
  - "src/storage/oracle_write.cpp:433-447"
files:
  - src/oracle_pushdown.cpp
  - src/oracle_functions.cpp
  - src/storage/oracle_write.cpp
tests: []
estimated_loc: 30
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
created_at: 2026-12-11T01:16:07Z
commit: 015fc9f
tags: [oracle, concurrency, cleanup, pushdown, write]
sources:
  - id: pushdown
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: "Pushdown ORACLE_DEBUG call sites"
  - id: oracle-funcs
    resource: repo:src/oracle_functions.cpp::OracleExecuteFunction
    title: "oracle_execute ORACLE_DEBUG call sites"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteInitGlobal
    title: "Write init ORACLE_DEBUG call site"
completed_at: 2026-12-11T04:42:27Z
---

# Migrate remaining ORACLE_DEBUG getenv checks in pushdown, functions, and write paths

## Objective & Scope Boundary

Eliminate the remaining 13 hot-path `getenv("ORACLE_DEBUG")` calls across `src/oracle_pushdown.cpp` (9), `src/oracle_functions.cpp` (3), and `src/storage/oracle_write.cpp` (1) by routing them through `OracleDebugEnabled()`[^pushdown][^oracle-funcs][^oracle-write]. Combined with `t04`, this removes every runtime `getenv("ORACLE_DEBUG")` race against `ScopedTnsAdmin` calling `setenv("TNS_ADMIN")` across `src/`.

Out of scope for this task:
- Do not modify pushdown SQL generation, `CanPushdownLike`, write buffer sizing, `SQLCS_NCHAR` binds, or statement preparation (owned by Chapter 2).
- Do not touch `src/oracle_scan.cpp` (owned by `t04`).

## Bounded Read Manifest

- `src/oracle_pushdown.cpp:220-290` — Five `getenv("ORACLE_DEBUG")` calls inside `TryExtractComparison` (lines 226, 237, 268, 275, 284).
- `src/oracle_pushdown.cpp:490-540` — Four `getenv("ORACLE_DEBUG")` calls inside `OraclePushdownComplexFilter` (lines 496, 502, 524, 530).
- `src/oracle_functions.cpp:45-125` — Three `getenv("ORACLE_DEBUG")` calls inside `OracleExecuteFunction` (lines 51, 102, 117).
- `src/storage/oracle_write.cpp:433-447` — One `getenv("ORACLE_DEBUG")` call inside `OracleWriteInitGlobal` (line 440).

## Contracts & Edge Cases

- Replace every `getenv("ORACLE_DEBUG")` expression with `OracleDebugEnabled()`, preserving existing `bind.settings.debug_show_queries || OracleDebugEnabled()` short-circuit predicates and log messages unchanged:
  - `src/oracle_pushdown.cpp`: 9 replacements (5 in `TryExtractComparison`, 4 in `OraclePushdownComplexFilter`).
  - `src/oracle_functions.cpp`: 3 replacements in `OracleExecuteFunction`.
  - `src/storage/oracle_write.cpp`: 1 replacement in `OracleWriteInitGlobal`.
- All three translation units already `#include "oracle_utils.hpp"`.
- Keep `src/oracle_oci_api.cpp` (`OCI_LIB_DIR`, `ORACLE_HOME` inside `g_oci_load_mutex`) and `src/oracle_connection_manager.cpp` (`TNS_ADMIN` inside `WalletEnvLock()`) untouched.

## Test Matrix

| Check | Expected Result |
| --- | --- |
| `make release && make lint` | Zero compiler or `clang-tidy` warnings across pushdown, functions, and write translation units |
| `make test-unit` | All 17 offline unit test files pass (including `test/unit_tests/test_filter_pushdown.test` and `test/unit_tests/oracle/test_execute.test`) |
| Static grep across the three files | Zero `getenv("ORACLE_DEBUG")` matches remain |

## Verification

```bash
make release
make lint
make test-unit
! grep -n "ORACLE_DEBUG" src/oracle_pushdown.cpp src/oracle_functions.cpp src/storage/oracle_write.cpp
```

## Acceptance Criteria

- [ ] All 9 `getenv("ORACLE_DEBUG")` calls in `src/oracle_pushdown.cpp`, 3 in `src/oracle_functions.cpp`, and 1 in `src/storage/oracle_write.cpp` use `OracleDebugEnabled()`.
- [ ] Zero behavior or log-format changes occur when `ORACLE_DEBUG` is unset or set to a non-empty string.
- [ ] `make release`, `make lint`, and `make test-unit` pass with exit code `0`.
