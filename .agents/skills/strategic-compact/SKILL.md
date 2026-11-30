---
name: strategic-compact
description: >-
  Suggests manual `/compact` at logical FSP workflow phase boundaries to
  preserve critical context instead of hitting arbitrary auto-compaction.
  Use when a long session approaches context limits or transitions between
  major task phases.
---

# Skill: Strategic Compaction (FSP Workflow)

Use manual `/compact` at clean phase boundaries so plans, protocol invariants, and test results stay intact without carrying noisy exploration history.

## Compaction Decision Guide

| Phase Transition | Run `/compact`? | What to Preserve |
| :--- | :---: | :--- |
| After `plan-drift` reconnaissance -> before coding | **Yes** | Approved Micro-Plan, impacted files, `@covers` targets, Call-Graph callers |
| After Gate 1 RED (`adversarial-tdd`) -> before implementing | **Optional** | Failing test names, expected status codes, `FSPProtocol.h` constraints |
| Mid-debugging an ASan/TSan or socket bug | **No** | Keep active stack traces, error logs, and hypotheses until fixed |
| After `preflight-audit` passes -> before starting next UC/module | **Yes** | Run `session-checkout` first if wrapping up, then `/compact` for a clean slate |
| Switching between unrelated modules (e.g., M2 auth -> M3 VFS) | **Yes** | Clear previous module's file reads to free context |

## Good Practice

- Before compacting at the end of a milestone, update `.scratch/checkpoints/<branch>.md` (via `session-checkout`) so verified `HEAD`, passing gates, and dead ends are never lost.
- Never compact in the middle of an unverified multi-file edit; finish and run `ctest` first.
