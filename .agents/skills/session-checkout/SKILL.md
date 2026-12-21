---
name: session-checkout
description: >-
  Synchronize a branch-scoped session checkpoint (with negative memory / dead
  ends) in .scratch/checkpoints/ and generate a factual Daily Report from git
  history. Invoke explicitly when wrapping up or handing off a session. Do NOT
  auto-trigger mid-task.
---

# Skill: Session Checkout & Anti-Amnesia Ledger

## 1. Gather Ground Truth from Git (Never Guess)

Run:
```bash
git branch --show-current
git rev-parse --short HEAD
git status --short
git log --since="midnight" --oneline
```

## 2. Update Branch-Scoped Checkpoint

Verify `.scratch/` is listed in `.gitignore`, then write or update `.scratch/checkpoints/<branch-slug>.md` (replace `/` and spaces in branch name with `__`):

```markdown
# CHECKPOINT: <branch>

- **Verified HEAD:** `<SHA>` | **Updated:** `<YYYY-MM-DD HH:mm>`
- **Module Scope:** M1 | M2 | M3 | M4
- **Working Tree:** <clean | modified files>
- **Last Verified Gates:** <exact commands actually run + observed pass counts; never fabricate>
- **Completed (with commits):**
  - `<sha>`: <deliverable>
- **Dead Ends / Rejected Approaches (DO NOT RETRY):**
  - <what was tried, why it failed, and constraint discovered>
- **Next Atomic Tasks:**
  1. <sharpest next step — include any deferred `Đề xuất test bổ sung` edge cases from `tdd-refactor` reports for the next RED cycle>
```

## 3. Output Factual Daily Report

Generate strictly from observed git commits and verified `ctest` / sanitizer runs (zero filler):

```markdown
- Ngày report: YYYY/MM/DD
- Đã hoàn thành:
  - [<sha>] <concrete deliverable + observed ctest/sanitizer results>
- Kế hoạch ngày mai:
  - <atomic next task>
- Blocker? Khó khăn gì?:
  - <real blocker or "Không có">
```

## 4. Emit Quick Resume Prompt

```text
RESUME: Run `git rev-parse --short HEAD && git status --short`, reconcile against `.scratch/checkpoints/<branch-slug>.md`, respect Dead Ends, and continue Next Atomic Tasks.
```
