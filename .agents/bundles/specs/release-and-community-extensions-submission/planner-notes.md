# Planner Notes — `release-and-community-extensions-submission`

## Verified Live State at Plan Creation (`db141fb`, 2026-12-11)

- `cofin/duckdb-oracle` `main` is at `91fca40e3f86b78ce9a46c4932bad8a8a622e38c` with `description.yml` at `version: 0.3.3` and tag/GitHub Release `v0.3.3` already published on `2026-11-26T21:45:36Z`. `CHANGELOG.md` stops at `0.3.2` and needs a `[0.3.3]` backfill alongside `[0.3.4]`.
- Open GitHub PR #52 (`ci/release-approval` -> `main`, linked to Issue #51) inserts `approve-release` (`environment: release`, `permissions: {}`) between `build-matrix` and `{deploy-gh-pages, create-release}` in `.github/workflows/release-unsigned.yml`.
- `.github/workflows/auto-tag.yml` triggers on push to `main` (and on `feat/duckdb-v1.5.6`, both `main` and `feat/duckdb-v1.5.6`), creating and pushing `v{EXT_VERSION}` whenever `description.yml` changes to an untagged version. Therefore PR #52 and the `release` GitHub Environment must be active before merging `0.3.4` on `main`.
- `origin/feat/duckdb-v1.5.6` is at `30e2c0e4588f7dbff54804666d773e2012ee2c90` (`tag: v0.2.4`, carrying PRs `#42`, `#46`, `#48`), whereas local branch `feat/duckdb-v1.5.6` lags at `51b09bd`. Backport tasks must branch strictly from `origin/feat/duckdb-v1.5.6` (`30e2c0e`).
- Live `duckdb/community-extensions` `main` targets `DUCKDB_LATEST_STABLE = 'v2.0.1'` (`build.yml`) and active `v1.5.6` (`build_variegata.yml`, `deploy: 'true'`), while `build_andium.yml` (`v1.4.5`) and `build_next.yml` (`ref_next`) have `if: false`. Current upstream `extensions/oracle/description.yml` is at `version: 0.3.2`, `repo.ref: d872f52f0a46c38c5f17b29b6e06f4a01eef0426`, `repo.variegata: 30e2c0e4588f7dbff54804666d773e2012ee2c90`.
- Sibling `duckdb-community-extensions` clone currently sits on `chore/oracle-0.3.2` with an untracked `env.sh` file and a stale `upstream/main` tracking ref; Chapter 3 fetches fresh `upstream/main`, branches cleanly as `chore/oracle-0.3.4`, removes `env.sh`, and modifies only `extensions/oracle/description.yml`.

## Chapter Grouping Rationale

- Three chapters mirror three irreversible release checkpoints and distinct toolchains/repos:
  1. `release-approval-and-main-v034` (`main`, C++17, DuckDB `v2.0.1`) produces immutable `V034_SHA`.
  2. `backport-and-release-v156` (`feat/duckdb-v1.5.6`, C++11, DuckDB `v1.5.6`) produces immutable `V025_SHA`.
  3. `community-extensions-submission` (sibling `duckdb-community-extensions` repo + `duckdb-oracle` OKF knowledge sync) consumes both SHAs in one atomic upstream PR.
- All three chapters are `planning_status: complete` because every contract and API adaptation is known upfront; only the two 40-char commit SHAs are resolved dynamically from the created tags in Chapters 1 and 2.
