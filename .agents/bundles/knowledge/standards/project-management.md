---
type: Standard
title: Project Management & OKF v0.3 Lifecycle
description: Spec-first chaptered planning, OKF v0.3 bundle architecture, authoritative task worksheets, and direct Markdown + Git continuity.
x-scope: standard
x-domain: workflow
status: stable
tags: [okf, project-management, spec-first, chaptered-planning, continuity]
generated:
  by: agent:bb-learn
  at: 2026-12-11T00:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T00:36:00Z
    commit: 91fca40
sources:
  - id: setup-state
    resource: repo:.agents/setup-state.json
    title: Active bundle root, OKF v0.3 version, slow_check_targets, and shared Git tracking policy
  - id: bundle-index
    resource: /index.md
    title: Root OKF v0.3 bundle manifest
---

# Project Management & OKF v0.3 Lifecycle

<!-- truth: start -->
- `.agents/bundles/` is the OKF `v0.3` bundle root (`okf_version: "0.3"` in `.agents/bundles/index.md`), tracked in Git under `shared` policy (`setup-state.json`)[^setup-state][^bundle-index].
- Feature specifications use chaptered decomposition (`specs/<flow_id>/spec.md`, frontmatter-free `chapters/index.md`, and `chapters/ch01-<slug>/..chNN-<slug>/{spec.md,tasks/*.md}`) sized around real deliverables with tasks small enough for one worker to finish in one run (`<= 300` LOC, explicit `files:` and `tests:`).
- Task worksheets (`tasks/<id>-<slug>.md`), chapter specs (`chapters/<ch_id>/spec.md`), and root `spec.md` checklists (`[ ]`, `[~]`, `[x] [<sha>]`, `[!]`, `[-]`) plus Git commits are the sole state authority—no external databases or transaction journals.
- Code citations use `repo:` URIs (`repo:src/path.cpp::Symbol`), inline `[^id]` references cite `sources[].id` without trailing `[^id]:` body definitions, `verified[].at >= generated.at` uses UTC timestamps with `<scheme>:<id>` actors, and `log.md` uses newest-first `## YYYY-MM-DD` headings.
<!-- truth: end -->

Project documentation and specifications use **Open Knowledge Format (OKF v0.3)** bundles stored under `.agents/bundles/`[^setup-state][^bundle-index].

## 1. Repository `.agents/` & OKF v0.3 Bundle Layout

```text
.agents/
├── setup-state.json                              # Active bundle root, okf_version "0.3", slow_check_targets, ignore_policy
├── scratch/                                      # Untracked throwaway prototypes & spikes
├── skills/                                       # Project-local domain & review skills
│   ├── index.md
│   ├── <domain>/{SKILL.md,references/*.md}
│   └── review-<domain>/{SKILL.md,references/{checklist,false-positive-suppressions}.md}
├── agents/                                       # Paired project-local subagents (preloadSkills + tools)
│   ├── <domain>-reviewer.md
│   └── <domain>-specialist.md
└── bundles/                                      # Version-controlled OKF v0.3 knowledge tree
    ├── index.md                                  # Root manifest (okf_version: "0.3", title, description)
    ├── log.md                                    # Frontmatter-free changelog with ## YYYY-MM-DD headings
    ├── product/                                  # Core product context chapters (<= 40-line truth blocks)
    │   ├── index.md
    │   ├── product.md
    │   ├── product-guidelines.md
    │   └── tech-stack.md
    ├── knowledge/                                # Verified institutional knowledge (rank 1)
    │   ├── index.md
    │   ├── workflow.md
    │   ├── architecture/
    │   ├── domains/
    │   ├── patterns/
    │   ├── standards/
    │   ├── testing/
    │   ├── gotchas/
    │   └── decisions/
    ├── research/                                 # Point-in-time investigations (rank 2)
    │   └── index.md
    └── specs/                                    # Prospective feature plans (rank 3)
        ├── index.md
        └── <flow_id>/
            ├── spec.md                           # Full-plan roadmap & chapter checklist
            └── chapters/
                ├── index.md                      # Frontmatter-free chapter catalog
                └── ch01-<slug>/
                    ├── spec.md                   # Chapter spec & last_reviewed_commit
                    └── tasks/<id>-<slug>.md      # Self-contained task worksheets
```

## 2. Spec-First Chaptered Planning

1. **Research & Discovery**: Investigate live seams and primary sources before drafting plans; capture point-in-time notes under `research/` and promote verified truths into `knowledge/`.
2. **Chaptered Feature Planning**: Author `specs/<flow_id>/spec.md`, `chapters/index.md`, and `chapters/ch01-<slug>/..chNN-<slug>/{spec.md,tasks/*.md}` with explicit `files:`, `tests:`, and acceptance criteria so each worker job finishes cleanly without guesswork.
3. **Validation & Closeout**: Run `bb validate --okf --strict --workspace . --json` before closeout, promote durable behavior into `knowledge/**`, stamp `last_reviewed_commit`, and archive finished specs with `bb spec archive <flow_id>`.

## 3. Direct Markdown & Git State Contract

- **Task States (`state:` in `tasks/<id>-<slug>.md`)**: `pending`, `in_progress`, `completed`, `blocked`, `deferred`.
- **Spec & Chapter States (`state:` in `spec.md`)**: `draft`, `planned`, `active`, `completed`, `archived`.
- **Document Maturity (`status:` in `knowledge/**` and `product/**`)**: `draft`, `stable`, `deprecated` (with optional `superseded_by:` on `deprecated` docs).
- **Checklists**: Projected directly in chapter and root `spec.md` (`[ ]` pending, `[~]` in_progress, `[x] [<sha>]` completed, `[!]` blocked, `[-]` deferred).
