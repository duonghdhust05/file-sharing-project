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
| After `plan-drift` (Contract & Slices approved) -> before RED | **Yes** | Locked Contract/Invariants, vertical slice list, `@covers` targets, Call-Graph callers |
| After Phase 1 RED (`adversarial-tdd`) -> before Minimum GREEN | **Optional** | Slice RED test names, edge cases added, expected status codes, `FSPProtocol.h` constraints |
| After Phase 2 Minimum GREEN -> before `tdd-refactor` | **Recommended** | Baseline GREEN pass count, locked Contract/Schema, fresh Reviewer & Architect mindset |
| Mid-debugging an ASan/TSan or socket bug | **No** | Keep active stack traces, error logs, and hypotheses until fixed |
| After `tdd-refactor` + `preflight-audit` -> before next slice/UC | **Yes** | Deferred `Đề xuất test bổ sung` from Refactor Report (save via `session-checkout` first if wrapping up) |
| Switching between unrelated modules (e.g., M2 auth -> M3 VFS) | **Yes** | Clear previous module's file reads to free context |

## Good Practice

- Before compacting at the end of a milestone, update `.scratch/checkpoints/<branch>.md` (via `session-checkout`) so verified `HEAD`, passing gates, and dead ends are never lost.
- Never compact in the middle of an unverified multi-file edit; finish and run `ctest` first.
