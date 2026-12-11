---
type: Guide
title: Project Workflow
description: Canonical build, lint, test, and OKF v0.3 verification workflow for duckdb-oracle.
status: stable
tags: [okf, workflow, commands, verification, continuity]
generated:
  by: agent:bb-learn
  at: 2026-12-11T00:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T00:36:00Z
    commit: 91fca40
sources:
  - id: makefile
    resource: repo:Makefile
    title: Canonical build, lint, unit test, integration test, and version targets
  - id: test-integration
    resource: repo:scripts/test_integration.sh
    title: Containerized Oracle Free 23ai integration test runner
---

# Project Workflow

<!-- truth: start -->
- Task worksheets (`specs/<flow_id>/tasks/<id>-<slug>.md` or `specs/<flow_id>/chapters/<ch_id>/tasks/<id>-<slug>.md`), chapter specs (`chapters/<ch_id>/spec.md`), and root `spec.md` checklists are the sole authority for task state, `last_reviewed_commit`, and commits.
- Canonical Commands:
  - Setup OCI runtime (integration tests only): `make configure_oci`
  - Focused unit tests (zero OCI SDK required): `make test-unit`
  - Single sqllogictest file: `./build/release/test/unittest "test/unit_tests/test_public_surface.test"`
  - Full integration tests (containerized Oracle, configured in `slow_check_targets`): `make integration`
  - Lint & formatting (`clang-format` + `clang-tidy`): `make lint`
  - Build: `make release` / `make debug`
  - Versioning: `make bump-version bump=patch`
  - Bundle validation: `bb validate --okf --strict --workspace . --json`
- Every task worksheet declares one `verification_strategy` (`behavior_tdd`, `regression_tdd`, `characterization`, `static_validation`, `documentation_validation`, `integration_acceptance`).
- Test through confirmed public seams (`ATTACH`, `oracle_scan`, `oracle_query`, `oracle_execute`, `CREATE SECRET`) in canonical `test/unit_tests/` and `test/integration_tests/` files; never mock the system under test or write tautological assertions.
- Project-local domain and review skills live under `.agents/skills/` and paired subagents under `.agents/agents/`.
- Commits are signed (`commit.gpgsign = true`) using Conventional Commits (`<type>(<scope>): <summary>`), with one atomic functional commit per task. Never create or mutate Git tags, and never push or open PRs without explicit user instruction.
<!-- truth: end -->

## Canonical Commands

Prefer repository-native `Makefile` targets over ad hoc tool invocations[^makefile]:

```bash
# Install Oracle Instant Client runtime for local integration tests (Linux)
make configure_oci

# Build release or debug extension (requires zero Oracle SDK installed)
make release
make debug

# Run fast offline unit / smoke tests (zero Oracle SDK or container required)
make test-unit

# Run a single sqllogictest file during tight TDD loops
./build/release/test/unittest "test/unit_tests/test_public_surface.test"

# Run clang-format and clang-tidy verification (use direct clang-format + make tidy-check when offline)
make lint
clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && make tidy-check

# Run full containerized Oracle 23ai integration test suite (override ORACLE_IMAGE / TZ as needed)
make integration
TZ=America/New_York ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart SKIP_BUILD=1 make integration

# Clean all build directories and tidy cache when switching between main (C++17) and v1.5.6 (C++11)
make clean-all && rm -rf build/tidy

# Bump extension version in description.yml
make bump-version bump=patch
```

## Direct Markdown Continuity & Execution Loop

1. Resolve `.agents/setup-state.json` (default `.agents/bundles/`), read `index.md`, and inspect active `specs/<flow_id>/spec.md`, `chapters/index.md`, `chapters/<ch_id>/spec.md`, and `tasks/<id>-<slug>.md`.
2. Run `bb spec preflight <flow_id>` before claiming ready `pending` jobs.
3. Execute each focused job cleanly, verify exit code `0` on `make test-unit` and `make lint`[^makefile] (plus `make integration` when touching live OCI paths[^test-integration]), stage only task-owned paths, create an atomic signed commit, and sync progress via `bb sync`.
4. After completing a chapter or feature, synchronize living Markdown (`spec.md`, `chapters/index.md`, `knowledge/**`, `docs/**`) in present tense, run independent review against `.agents/skills/review-*` and paired reviewer subagents, record `last_reviewed_commit`, and archive finished specs with `bb spec archive <flow_id>`.

## Verification Strategies

| Strategy | Select for | Required evidence |
| --- | --- | --- |
| `behavior_tdd` | New observable behavior | Focused `.test` assertion fails because behavior is absent; minimal implementation makes it green. |
| `regression_tdd` | Defect correction | Focused reproduction in `test/unit_tests/` or `test/integration_tests/` demonstrates the defect; narrow fix makes it green. |
| `characterization` | Behavior-preserving refactor/deletion | Green `make test-unit` / `make integration` baseline before and unchanged behavior after. |
| `static_validation` | Manifest, config, CMake, CI workflow | `make lint` (`clang-format`, `clang-tidy`) and `make release`; representative violation proves check failure. |
| `documentation_validation` | Links, examples, OKF chapters, docs | Relative link resolution, `description.yml` parity, and `bb validate --okf --strict` pass. |
| `integration_acceptance` | End-to-end Oracle container workflows | Green `make integration` against `gvenzl/oracle-free:23-slim` plus negative error-path assertions[^test-integration]. |
