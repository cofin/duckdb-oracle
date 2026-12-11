---
name: "review-cpp-code"
description: >-
  Use when reviewing pull requests or diffs touching C++17 source, header, or
  test files (src/**, test/**) for code organization, RAII/concurrency safety,
  hot-path allocations, dead code, clang-format/clang-tidy compliance, and test
  strength (CPP-01..CPP-06). Don't use for routine edits (use cpp-code).
paths:
  - "src/**"
  - "test/**"
---

# Review: C++17 Code Organization & Quality (`review-cpp-code`)

<!-- truth: start -->
- Applies to changes matching `src/**` and `test/**`.
- Read `references/checklist.md` (`CPP-01`..`CPP-06`) and `references/false-positive-suppressions.md` (`FP-CPP-01`..`FP-CPP-03`) before reporting findings.
- Verify every candidate against surrounding callers and live symbols; drop any pattern covered by `FP-CPP-NN` and cite its ID under `suppressed`.
- Keep findings calm, factual, and free of exclamation marks or severity badges on peer PR threads.
<!-- truth: end -->

## Stack Overrides

- Target standard is C++17 on `main` (DuckDB `v2.0.1`), formatted and checked via the repo's `.clang-format` and `.clang-tidy` symlinks into `duckdb/`.
- Never recommend moving private data members if doing so breaks C++ reverse-declaration RAII teardown order (`env_owner` first in `OracleContext`; `conn_handle`/`connection` before `stmt`/`stmthp`).

## Review Workflow

1. Inspect the diff (`git diff`) and surrounding declarations in both `.hpp` and `.cpp` files for every modified symbol.
2. Audit against [`references/checklist.md`](references/checklist.md) (`CPP-01`..`CPP-06`): header/class ordering, TU linkage hygiene, concurrency/env thread safety, buffer/allocation efficiency, dead code/static analysis, and strong-vs-weak test assertions.
3. Filter candidates against [`references/false-positive-suppressions.md`](references/false-positive-suppressions.md) (`FP-CPP-01`..`FP-CPP-03`).
4. Bind every remaining finding to exact `path:line` or `path::Symbol` evidence and a minimal remediation.

## References

- [C++17 Code Review Checklist](references/checklist.md)
- [C++17 False-Positive Suppressions (`FP-CPP-NN`)](references/false-positive-suppressions.md)
