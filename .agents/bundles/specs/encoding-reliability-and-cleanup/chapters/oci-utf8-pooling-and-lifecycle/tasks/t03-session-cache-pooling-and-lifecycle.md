---
type: Task
id: "oci-utf8-pooling-and-lifecycle:t03"
chapter_id: oci-utf8-pooling-and-lifecycle
title: "Enable OCI statement caching, binary NLS collation, atomic pool stale flag, and checkout sync"
description: "Wire OCI_STMT_CACHE, NLS_SORT/NLS_COMP = BINARY, OCI_STRLS_CACHE_DELETE on ALTER SESSION, std::atomic pool stale flag, post-attach zero timeout, 30s idle OCIPing, checkout timeout/cache-size sync, and pool lifecycle integration assertions."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: regression_tdd
depends_on: ["oci-utf8-pooling-and-lifecycle:t02"]
read_set:
  - "src/include/oracle_connection_manager.hpp:1-101"
  - "src/oracle_connection_manager.cpp:1-175"
  - "src/oracle_connection_manager.cpp:190-449"
  - "src/include/oracle_utils.hpp:105-144"
  - "test/integration_tests/test_connection_pool_lifecycle.test:55-105"
files:
  - src/include/oracle_connection_manager.hpp
  - src/oracle_connection_manager.cpp
tests:
  - test/integration_tests/test_connection_pool_lifecycle.test
estimated_loc: 185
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
tags: [oracle, oci, pooling, concurrency, caching, timeout]
sources:
  - id: conn-mgr-hdr
    resource: repo:src/include/oracle_connection_manager.hpp::OracleConnectionPool
    title: "OracleContext, OracleConnectionPool, and OracleConnectionManager definitions"
  - id: conn-mgr
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionManager::Acquire
    title: "Connection pool checkout, return, and CreateConnection session initialization"
  - id: pool-test
    resource: repo:test/integration_tests/test_connection_pool_lifecycle.test
    title: "Live Oracle connection pool lifecycle integration test"
completed_at: 2026-12-11T04:45:08Z
---

# Enable OCI statement caching, binary NLS collation, atomic pool stale flag, and checkout sync

## Objective & Scope Boundary

Complete the connection pool and session lifecycle hardening in `src/include/oracle_connection_manager.hpp` and `src/oracle_connection_manager.cpp`, and add live pool-reuse and session-NLS regression checks to `test/integration_tests/test_connection_pool_lifecycle.test`[^conn-mgr-hdr][^conn-mgr][^pool-test]:
- Convert `OracleConnectionPool::stale` to `std::atomic<bool>` (acquire/release).
- Prime `OracleDebugEnabled()` inside `OracleConnectionManager::OracleConnectionManager()` before any `ScopedTnsAdmin` call can mutate `TNS_ADMIN`.
- Enable `OCI_STMT_CACHE` on `OCISessionBegin`, configure `OCI_ATTR_STMTCACHESIZE` before the first statement, unconditionally apply post-attach `OCI_ATTR_CALL_TIMEOUT` (including `0`) on both `srvhp` and `svchp`, and prepare `ALTER SESSION SET ... NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` via `PrepareOCIStatement(..., OCI_STRLS_CACHE_DELETE)`.
- Track `last_used`, `applied_call_timeout_ms`, and `applied_stmt_cache_size` on `OracleContext`; run zero-RTT `OCI_ATTR_SERVER_STATUS` on every checkout, run `OCIPing` only after 30s idle, and sync updated `call_timeout_ms` / `stmt_cache_size` on checkout.

Out of scope for this task:
- Do not modify `OracleConnectionManager::GetOrCreateEnv()` (already migrated to `OCIEnvNlsCreate` in `t01`).
- Do not migrate scan, metadata, function, or write statement callers (owned by Chapter 2).

## Bounded Read Manifest

- `src/include/oracle_connection_manager.hpp:1-101` — `OracleContext`, `OracleConnectionPool`, `OraclePoolKey`, `OracleConnectionHandle`, `OracleConnectionManager`.
- `src/oracle_connection_manager.cpp:1-175` — Anonymous namespace helpers (`WalletEnvLock`, `ScopedTnsAdmin`, `IsOracleContextHealthy`), `ParseOracleConnectionString`, `~OracleContext`, `~OracleConnectionHandle`, `OracleConnectionManager` constructor/destructor.
- `src/oracle_connection_manager.cpp:190-449` — `Clear()`, `Acquire()`, `CreateConnection()`.
- `src/include/oracle_utils.hpp:105-144` — `CheckOCIOptionalAttributeORA24315` and statement helper section (where `t02` adds `PrepareOCIStatement` and `OracleDebugEnabled()`).
- `test/integration_tests/test_connection_pool_lifecycle.test:55-105` — Existing `oracle_connection_limit = 1` + `pool_cache_state` GTT session-reuse test block.

## Symbol & Signature Contracts

1. **`src/include/oracle_connection_manager.hpp`**:
   - Add `#include <atomic>` and `#include <chrono>`.
   - Extend `OracleContext` while keeping `std::shared_ptr<OCIEnv> env_owner;` as the **first** member:
     ```cpp
     struct OracleContext {
         std::shared_ptr<OCIEnv> env_owner;
         OCIEnv *envhp = nullptr;
         OCIError *errhp = nullptr;
         OCISvcCtx *svchp = nullptr;
         OCIServer *srvhp = nullptr;
         OCISession *authp = nullptr;
         std::chrono::steady_clock::time_point last_used = std::chrono::steady_clock::now();
         ub4 applied_call_timeout_ms = 0;
         ub4 applied_stmt_cache_size = 0;

         ~OracleContext();
     };
     ```
   - Update `OracleConnectionPool`: replace `bool stale = false;` with `std::atomic<bool> stale {false};`.
   - Keep `OracleConnectionManager` public interface unchanged; order `private:` helper methods (`OracleConnectionManager()`, `~OracleConnectionManager()`, `GetOrCreateEnv()`, `CreateConnection(...)`) above `private:` data members (`manager_mutex`, `env`, `pools`, `generation` — placing `env` before `pools` reinforces RAII destruction order) per `cpp-code`.

2. **Anonymous namespace helpers in `src/oracle_connection_manager.cpp`**:
   - Move `ParseOracleConnectionString(...)` inside `namespace { ... }` (removing redundant `static` on anonymous-namespace helpers per `cpp-code`).
   - Add constants and helpers inside `namespace { ... }`:
     ```cpp
     constexpr auto IDLE_PING_THRESHOLD = std::chrono::seconds(30);
     constexpr ub4 DEFAULT_CONNECT_TIMEOUT_MS = 10000;

     ub4 ToOciUb4(idx_t value) {
         return static_cast<ub4>(MinValue<idx_t>(value, NumericLimits<ub4>::Maximum()));
     }

     void ApplyCallTimeout(OracleContext &ctx, ub4 timeout_ms) {
         CheckOCIOptionalAttributeORA24315(
             OCIAttrSet(ctx.srvhp, OCI_HTYPE_SERVER, &timeout_ms, 0, OCI_ATTR_CALL_TIMEOUT, ctx.errhp), ctx.errhp,
             "Failed to set OCI call timeout on server handle");
         CheckOCIOptionalAttributeORA24315(
             OCIAttrSet(ctx.svchp, OCI_HTYPE_SVCCTX, &timeout_ms, 0, OCI_ATTR_CALL_TIMEOUT, ctx.errhp), ctx.errhp,
             "Failed to set OCI call timeout on service context");
         ctx.applied_call_timeout_ms = timeout_ms;
     }

     void ApplyStmtCacheSize(OracleContext &ctx, ub4 stmt_cache_size) {
         CheckOCIOptionalAttributeORA24315(
             OCIAttrSet(ctx.svchp, OCI_HTYPE_SVCCTX, &stmt_cache_size, 0, OCI_ATTR_STMTCACHESIZE, ctx.errhp),
             ctx.errhp, "Failed to set OCI statement cache size");
         ctx.applied_stmt_cache_size = stmt_cache_size;
     }
     ```

3. **Constructor, `Clear()`, and `~OracleConnectionHandle()` in `src/oracle_connection_manager.cpp`**:
   - In `OracleConnectionManager::OracleConnectionManager()`: call `(void)OracleDebugEnabled();` so the `ORACLE_DEBUG` flag initializes once before any `ScopedTnsAdmin` can mutate `TNS_ADMIN`.
   - In `Clear()`: use `pool->stale.store(true, std::memory_order_release);`.
   - In `~OracleConnectionHandle()`:
     - Replace both `!pool->stale` and `pool->stale` reads with `pool->stale.load(std::memory_order_acquire)`.
     - Stamp `ctx->last_used = std::chrono::steady_clock::now();` immediately before `pool->idle.push_back(std::move(ctx));`.
     - Keep `ctx_to_close` destruction and `pool->cv.notify_one()` outside `pool->lock`.

4. **`OracleConnectionManager::CreateConnection()` in `src/oracle_connection_manager.cpp`**:
   - Compute `ub4 target_call_timeout_ms = ToOciUb4(OracleEffectiveCallTimeoutMs(settings));` and `ub4 target_stmt_cache_size = ToOciUb4(OracleEffectiveStmtCacheSize(settings));`.
   - Pre-attach on `ctx->srvhp`: set best-effort `OCI_ATTR_CALL_TIMEOUT` to `target_call_timeout_ms > 0 ? target_call_timeout_ms : DEFAULT_CONNECT_TIMEOUT_MS` via `CheckOCIOptionalAttributeORA24315` (and remove the dead `OCI_ATTR_CONN_TIMEOUT` call on `srvhp`, because `OCI_ATTR_CONN_TIMEOUT` belongs to `OCI_HTYPE_CPOOL` rather than `OCI_HTYPE_SERVER` and `177` was misnumbered).
   - Change `OCISessionBegin(ctx->svchp, ctx->errhp, ctx->authp, cred_type, OCI_DEFAULT)` to `OCISessionBegin(ctx->svchp, ctx->errhp, ctx->authp, cred_type, OCI_STMT_CACHE)`.
   - After `OCI_ATTR_SESSION` is set on `ctx->svchp`, apply in this exact order:
     1. `ApplyStmtCacheSize(*ctx, target_stmt_cache_size);` (before preparing the first statement).
     2. `ApplyCallTimeout(*ctx, target_call_timeout_ms);` (unconditionally, including `0` to clear the pre-attach `10000ms` timeout on `srvhp` and disable timeout on `svchp`).
     3. Prepare and execute `ALTER SESSION SET` using `PrepareOCIStatement` with `OCI_STRLS_CACHE_DELETE`:
        ```cpp
        {
            const std::string sql = "ALTER SESSION SET TIME_ZONE = '+00:00' "
                                    "NLS_DATE_FORMAT = 'YYYY-MM-DD HH24:MI:SS' "
                                    "NLS_TIMESTAMP_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FF' "
                                    "NLS_TIMESTAMP_TZ_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FFTZH:TZM' "
                                    "NLS_NUMERIC_CHARACTERS = '.,' "
                                    "NLS_SORT = 'BINARY' "
                                    "NLS_COMP = 'BINARY'";
            auto stmt = PrepareOCIStatement(ctx->svchp, ctx->errhp, sql, "Failed to prepare NLS setup statement",
                                            OCI_STRLS_CACHE_DELETE);
            CheckOCIError(OCIStmtExecute(ctx->svchp, stmt.get(), ctx->errhp, 1, 0, nullptr, nullptr, OCI_DEFAULT),
                          ctx->errhp, "Failed to execute NLS setup statement");
        }
        ```
     4. Stamp `ctx->last_used = std::chrono::steady_clock::now();` and return `ctx`.

5. **`OracleConnectionManager::Acquire()` in `src/oracle_connection_manager.cpp`**:
   - Compute `auto target_call_timeout_ms = ToOciUb4(OracleEffectiveCallTimeoutMs(settings));` and `auto target_stmt_cache_size = ToOciUb4(OracleEffectiveStmtCacheSize(settings));` before checking out idle contexts.
   - Replace every `pool->stale` check in `Acquire()` with `pool->stale.load(std::memory_order_acquire)`.
   - When popping an idle context from `pool->idle`, release `pool->lock` via `lock.unlock()`, then:
     1. Guard `if (ctx)` before dereferencing `ctx->last_used`, and run the zero-RTT local check `bool healthy = ctx && IsOracleContextHealthy(*ctx, false);` (`OCI_ATTR_SERVER_STATUS == OCI_SERVER_NORMAL`) first.
     2. When `healthy`, compute `bool should_ping = (std::chrono::steady_clock::now() - ctx->last_used) >= IDLE_PING_THRESHOLD;` and inside `try { ... } catch (const IOException &) { healthy = false; }`:
        - First sync local attributes so any subsequent `OCIPing` runs under the caller's requested timeout:
          - If `ctx->applied_call_timeout_ms != target_call_timeout_ms`, call `ApplyCallTimeout(*ctx, target_call_timeout_ms);`.
          - If `ctx->applied_stmt_cache_size != target_stmt_cache_size`, call `ApplyStmtCacheSize(*ctx, target_stmt_cache_size);`.
        - Then, if `should_ping`, run `healthy = IsOracleContextHealthy(*ctx, true);`.
     3. If `!healthy`, call `ctx.reset();` while unlocked, re-lock `pool->lock`, decrement `pool->total`, call `pool->cv.notify_one()`, and loop to inspect the next idle context or open a fresh session.

## Edge Cases & Error Semantics

- **Zero timeout (`oracle_call_timeout_ms = 0`)**: Pre-attach keeps `10000ms` so dead endpoints fail promptly, then post-attach `ApplyCallTimeout(*ctx, 0)` clears the `10000ms` server timeout and disables call timeout on both `srvhp` and `svchp`.
- **Zero statement cache (`oracle_stmt_cache_size = 0`)**: `OCISessionBegin(..., OCI_STMT_CACHE)` with `OCI_ATTR_STMTCACHESIZE = 0` is valid in OCI; `OCIStmtPrepare2` prepares an uncached statement and `OCIStmtRelease` frees it cleanly.
- **SEPS (`/@alias`) authentication**: `OCISessionBegin(ctx->svchp, ctx->errhp, ctx->authp, OCI_CRED_EXT, OCI_STMT_CACHE)` enables statement caching for external password store wallets identically to `OCI_CRED_RDBMS`.
- **`ORA-24315` resilience (`FP-OCI-03`)**: `ApplyCallTimeout` and `ApplyStmtCacheSize` route through `CheckOCIOptionalAttributeORA24315`, so Instant Client 23.x `ORA-24315` never discards a healthy pooled session, while fatal OCI errors (`ORA-03113`, `ORA-03114`, etc.) trigger `catch (const IOException &)` and replace the broken context.
- **LIFO idle vector synergy**: Popping `pool->idle.back()` keeps hot sessions below the 30s idle threshold (zero `OCIPing` RTTs), while long-idle sessions at the bottom of the stack get `OCIPing`-validated when demand rises.
- **No lock held across network I/O**: `OCITransRollback`, `IsOracleContextHealthy`, `OCIPing`, `ApplyCallTimeout`, `ApplyStmtCacheSize`, and `ctx.reset()` all execute outside `pool->lock`.

## Public-Seam Test Blueprint

In `test/integration_tests/test_connection_pool_lifecycle.test` (inside the existing `oracle_connection_limit = 1` + `pool_cache_state` GTT section before `oracle_clear_cache()`):
1. Query `nls_session_parameters` via `oracle_query('ora', 'SELECT parameter, value FROM nls_session_parameters WHERE parameter IN (''NLS_SORT'', ''NLS_COMP'') ORDER BY parameter')` and assert `NLS_COMP = BINARY` and `NLS_SORT = BINARY`.
2. Switch `SET oracle_call_timeout_ms = 0;` and `SET oracle_stmt_cache_size = 0;`, then query `SELECT * FROM oracle_query('ora', 'SELECT COUNT(*) FROM pool_cache_state')` and assert `1` (proves the same pooled session was synced in place without dropping the GTT row and accepts zero timeout/cache settings).
3. Switch `SET oracle_call_timeout_ms = 30000;` and `SET oracle_stmt_cache_size = 20;`, query `SELECT * FROM oracle_query('ora', 'SELECT COUNT(*) FROM pool_cache_state')` twice, and assert `1` both times (proves checkout attribute sync and pooled session reuse across setting updates; cached `OCIStmtPrepare2` scan execution activates in Chapter 2).
4. Verify the fresh-session creation path with zero timeout and zero cache size: run `SET oracle_call_timeout_ms = 0; SET oracle_stmt_cache_size = 0; SELECT oracle_clear_cache(); SELECT * FROM oracle_query('ora', 'SELECT 1 FROM dual');` (assert `1`), then restore `SET oracle_call_timeout_ms = 30000;` and `SET oracle_stmt_cache_size = 20;`.

## Verification

```bash
make release
make lint
make test-unit
# When a container runtime (docker/podman) and Instant Client are available:
SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart make integration
```

## Acceptance Criteria

- [ ] `OracleConnectionPool::stale` is `std::atomic<bool>` with acquire/release loads and stores across `Clear()`, `~OracleConnectionHandle()`, and `Acquire()`.
- [ ] `OracleConnectionManager::OracleConnectionManager()` primes `OracleDebugEnabled()` before any `ScopedTnsAdmin` runs.
- [ ] `CreateConnection()` begins sessions with `OCI_STMT_CACHE`, applies `OCI_ATTR_STMTCACHESIZE` and post-attach `OCI_ATTR_CALL_TIMEOUT` (including `0`) before running `ALTER SESSION SET ... NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` via `PrepareOCIStatement(..., OCI_STRLS_CACHE_DELETE)`.
- [ ] `Acquire()` checks zero-RTT `OCI_ATTR_SERVER_STATUS` on every checkout, invokes `OCIPing` only after 30s idle, and syncs changed `call_timeout_ms` / `stmt_cache_size` in place outside `pool->lock`, discarding contexts on fatal non-`ORA-24315` errors.
- [ ] `test/integration_tests/test_connection_pool_lifecycle.test` asserts binary `NLS_SORT`/`NLS_COMP` and pooled session reuse across `oracle_call_timeout_ms` and `oracle_stmt_cache_size` changes.
- [ ] `make release`, `make lint`, and `make test-unit` pass with exit code `0`.

## Notes & Discoveries

- `OracleContext::~OracleContext()` executes `OCISessionEnd(svchp, errhp, authp, OCI_DEFAULT)` before freeing handles; OCI automatically clears all cached statements owned by the session during `OCISessionEnd`.
- Offline verification passed (`CCACHE_DISABLE=1 make release`, `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && CCACHE_DISABLE=1 make tidy-check`, and `make test-unit` with `17 passed, 0 skipped`). Live containerized `make integration` (`test/integration_tests/test_connection_pool_lifecycle.test`) was not run in this sandboxed executor pass and remains pending end-of-chapter live Oracle verification. `make lint` `format-check` requires pip access to `black==24.*` and was verified via the offline `clang-format` + `make tidy-check` command documented in `workflow.md`.
