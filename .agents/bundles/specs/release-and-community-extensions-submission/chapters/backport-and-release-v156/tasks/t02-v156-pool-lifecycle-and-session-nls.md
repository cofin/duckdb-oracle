---
type: Task
id: "backport-and-release-v156:t02"
chapter_id: backport-and-release-v156
title: "Backport AL32UTF8 env, OCI_STMT_CACHE, NLS_SORT=BINARY, atomic pool stale, and checkout sync to v1.5.6"
description: "Update OracleConnectionManager and OracleConnectionPool on feat/duckdb-v1.5.6 to use OCIEnvNlsCreate(873, 873, OCI_NCHAR_LITERAL_REPLACE_ON), OCI_STMT_CACHE, binary session collation, atomic stale flag, 30s idle OCIPing, and checkout timeout/cache sync with pool lifecycle tests."
worksheet_format: full
status: draft
state: pending
priority: P1
verification_strategy: regression_tdd
depends_on:
  - "backport-and-release-v156:t01"
read_set:
  - "src/include/oracle_connection_manager.hpp:1-101"
  - "src/oracle_connection_manager.cpp:130-449"
  - "test/integration_tests/test_connection_pool_lifecycle.test:1-150"
files:
  - src/include/oracle_connection_manager.hpp
  - src/oracle_connection_manager.cpp
tests:
  - test/integration_tests/test_connection_pool_lifecycle.test
estimated_loc: 170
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
tags: [backport, cpp11, oci, utf8, pooling, concurrency]
sources:
  - id: conn-mgr-hdr
    resource: "repo:src/include/oracle_connection_manager.hpp::OracleConnectionPool"
    title: "Connection pool state and context declarations"
  - id: conn-mgr
    resource: "repo:src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv"
    title: "OCI environment creation, session NLS setup, and pool checkout"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Main branch UTF-8 env, statement cache, and pooling contracts"
---

# Backport AL32UTF8 env, OCI_STMT_CACHE, NLS_SORT=BINARY, atomic pool stale, and checkout sync to v1.5.6

## Objective & Scope Boundary

Port the UTF-8 OCI environment (`OCIEnvNlsCreate`), session statement caching (`OCI_STMT_CACHE`), binary session collation (`NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'`), thread-safe `std::atomic<bool> stale`, primed `OracleDebugEnabled()`, 30s idle `OCIPing`, post-attach `call_timeout_ms = 0`, checkout timeout/cache synchronization, and pool lifecycle assertions onto `feat/duckdb-v1.5.6`[^conn-mgr-hdr][^conn-mgr][^encoding-spec].

Out of scope for this task:
- Do not modify `oracle_oci_api.*` (`t09` retires `OCIEnvCreate`), `oracle_scan.cpp`, or `oracle_write.cpp`.

## Bounded Read Manifest

- `src/include/oracle_connection_manager.hpp:1-101`
- `src/oracle_connection_manager.cpp:130-449`
- `test/integration_tests/test_connection_pool_lifecycle.test:1-150`

## Symbol & Signature Contracts

1. **`src/include/oracle_connection_manager.hpp` (C++11)**:
   - Keep `std::shared_ptr<OCIEnv> env_owner;` as the first member of `OracleContext`.
   - Append `std::chrono::steady_clock::time_point last_used = std::chrono::steady_clock::now();`, `ub4 applied_call_timeout_ms = 0;`, `ub4 applied_stmt_cache_size = 0;`.
   - Replace `bool stale = false;` on `OracleConnectionPool` with `std::atomic<bool> stale {false};` (C++11 brace init or constructor init).
2. **`src/oracle_connection_manager.cpp` (C++11)**:
   - Prime `(void)OracleDebugEnabled();` in `OracleConnectionManager::OracleConnectionManager()` before any `ScopedTnsAdmin` mutates `TNS_ADMIN`.
   - In `GetOrCreateEnv()`: replace `OCIEnvCreate` with `OCIEnvNlsCreate(&raw_env, OCI_THREADED | OCI_OBJECT | OCI_NCHAR_LITERAL_REPLACE_ON, nullptr, nullptr, nullptr, nullptr, 0, nullptr, OCI_CHARSET_AL32UTF8, OCI_CHARSET_AL32UTF8)`.
   - In `CreateConnection()`:
     - Remove the misnumbered `OCI_ATTR_CONN_TIMEOUT` call; keep bounded `10000ms` pre-attach `OCI_ATTR_CALL_TIMEOUT` on `srvhp` (ORA-24315-tolerant).
     - Pass `OCI_STMT_CACHE` to `OCISessionBegin`, set `OCI_ATTR_STMTCACHESIZE` before preparing the first statement, apply post-attach `OCI_ATTR_CALL_TIMEOUT` (including `0`) to both `srvhp` and `svchp`, and record `applied_call_timeout_ms`, `applied_stmt_cache_size`, and `last_used`.
     - Append `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` to `ALTER SESSION SET` (keeping `TIME_ZONE = '+00:00'` and `NLS_TIMESTAMP_TZ_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FFTZH:TZM'`), prepared via `PrepareOCIStatement(..., OCI_STRLS_CACHE_DELETE)`.
   - In `Clear()`, `~OracleConnectionHandle()`, and `Acquire()`:
     - Use `memory_order_release` / `memory_order_acquire` on `pool->stale`.
     - Stamp `ctx->last_used` on return; on checkout run zero-RTT `OCI_ATTR_SERVER_STATUS == OCI_SERVER_NORMAL`, invoke `OCIPing` only when idle >= 30s, sync changed `OCI_ATTR_CALL_TIMEOUT` / `OCI_ATTR_STMTCACHESIZE` outside `pool->lock`, and discard unhealthy contexts outside `pool->lock`.
3. **`test/integration_tests/test_connection_pool_lifecycle.test`**:
   - Backport the checkout timeout/cache-size update and zero-timeout assertions from `main`.

## Edge Cases & Error Semantics

- **Both charset arguments non-zero**: Always pass `873, 873` to `OCIEnvNlsCreate` to prevent `ORA-24820`.
- **Lock hygiene**: Never hold `pool->lock` while executing `OCIPing`, `OCIAttrSet`, or `ctx.reset()`.
- **`ORA-24315` tolerance**: Route checkout `OCI_ATTR_CALL_TIMEOUT` and `OCI_ATTR_STMTCACHESIZE` updates through `CheckOCIOptionalAttributeORA24315` so healthy Instant Client 23.x sessions are not discarded.

## Public-Seam Test Blueprint

- Offline build, lint, and unit check: `make release && make lint && make test-unit`.
- Live pool lifecycle tests run in `t15` via `make integration`.

## Verification

```bash
make release
make lint
make test-unit
```

## Acceptance Criteria

- [ ] `GetOrCreateEnv()` calls `OCIEnvNlsCreate` with `AL32UTF8` (`873`, `873`) and `OCI_NCHAR_LITERAL_REPLACE_ON`.
- [ ] `CreateConnection()` enables `OCI_STMT_CACHE`, appends `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'`, applies post-attach `call_timeout_ms` including `0`, and prepares `ALTER SESSION` with `OCI_STRLS_CACHE_DELETE`.
- [ ] `OracleConnectionPool::stale` is `std::atomic<bool>`, `OCIPing` runs only after 30s idle, checkout syncs changed settings outside `pool->lock`, and `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- `OracleContext` member order (`env_owner` declared first) must stay untouched so `OCIEnv` outlives `svchp`, `srvhp`, `usrhp`, and `errhp`.
