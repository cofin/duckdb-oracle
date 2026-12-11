# Testing Rules — `duckdb-oracle`

SQLLogicTest rules and verification commands for `test/unit_tests/` and `test/integration_tests/`. See [.agents/bundles/knowledge/testing/duckdb-test-harness.md](../.agents/bundles/knowledge/testing/duckdb-test-harness.md) for harness internals.

## Commands

```bash
# Fast offline unit suite (requires zero Oracle SDK or Instant Client)
make test-unit

# Single sqllogictest file during tight TDD loops
./build/release/test/unittest "test/unit_tests/test_public_surface.test"

# Full containerized Oracle 23ai integration suite (Docker or Podman)
make integration
TZ=America/New_York ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart SKIP_BUILD=1 make integration
```

## Rules

- **Canonical File Placement**: Add assertions into existing `test/unit_tests/*.test` or `test/integration_tests/**/*.test` files; never create standalone remediation or audit test files.
- **Offline Unit Portability**: Every file under `test/unit_tests/` must pass via `make test-unit` on hosts with no Oracle Instant Client installed (`LOAD oracle;` and negative connection tests must succeed or match missing-client error patterns).
- **Public-Seam Assertions**: Exercise `ATTACH`, `CREATE SECRET`, `oracle_scan`, `oracle_query`, `oracle_execute`, and `INSERT INTO` directly; assert observable values, types, and errors instead of tautological checks.
- **Parameterized Integration Credentials**: Use `${ORACLE_HOST}`, `${ORACLE_PORT}`, `${ORACLE_SERVICE}`, `${ORACLE_USER}`, `${ORACLE_PASSWORD}`, and `${ORACLE_CONNECTION_STRING}` placeholders in `test/integration_tests/` (substituted by `scripts/test_integration.sh`).
