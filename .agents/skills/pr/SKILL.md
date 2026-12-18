---
name: pr
description: >-
  Create a GitHub Pull Request from a feature branch (`feat/m1..m4-*`):
  validates branch and commits, summarizes changes and SRS `@covers` coverage,
  pushes, and opens the PR with CI verification status. Use when opening a PR to
  main or develop.
---

# Skill: Create Pull Request (FSP Repo)

## Phase 1 — Validate Preconditions

Run:
```bash
git branch --show-current
git status --short
git log origin/<base>..HEAD --oneline
```
*(Default `<base>` is `main` unless the user specifies `develop` or another branch.)*

Stop and report if:
- Current branch is `main` or `develop` ("Switch to a `feat/m<1-4>-*` or `fix/*` branch first.")
- Working tree has uncommitted changes (ask whether to commit/stash first).
- Zero commits ahead of `origin/<base>`.
- A PR already exists (`gh pr list --head <branch> --json number`).

## Phase 2 — Gather Context

1. Check for PR templates in `.github/PULL_REQUEST_TEMPLATE.md` or `.github/PULL_REQUEST_TEMPLATE/`.
2. Analyze commits and diff:
   ```bash
   git log origin/<base>..HEAD --format="%h %s" --reverse
   git diff origin/<base>..HEAD --stat
   ```
3. Extract module (`M1`–`M4`) and `/* @covers: ... */` tags from touched test files.
4. Check which local verification commands were actually executed (`clang-format`, `Release`, `ASan+UBSan`, `TSan`, `ctest`). **Never check a box that was not actually run and observed.**

## Phase 3 — Draft & Create PR

Use Conventional Commit format for the title (e.g., `feat(m3): implement VFS sandbox and path traversal guard`).

PR body template (if no repo template overrides it):
```markdown
## Summary
- <1-3 concise bullets describing what changed and why>

## Module & SRS Coverage
- **Module:** M1 | M2 | M3 | M4
- **SRS / `@covers`:** `UCxx, FR-x.y, NFR-xx`

## Changes
- `include/...` — <role>
- `src/...` — <role>
- `tests/...` — <role>

## Verification
- [ ] `tdd-refactor` pass & Refactor Report completed (if code changes apply)
- [ ] `clang-format --dry-run --Werror` (v18.1.3)
- [ ] `python3 scripts/check_docs_governance.py` (Living Docs Governance & `@covers` sync)
- [ ] `ctest` Release build
- [ ] `ctest` Debug (`-fsanitize=address,undefined`)
- [ ] `ctest` TSan (`-fsanitize=thread`)
```

Push the branch (`git push -u origin <branch>`) and create the PR with `gh pr create --base <base> --title "..." --body "..."` (add `--draft` if requested). Return the PR URL.
