---
name: context-budget
description: >-
  Audit agent customization context consumption across AGENTS.md, CLAUDE.md,
  .agents/skills/, and MCP configurations. Identifies bloat, overlapping rules,
  or oversized skill descriptions and recommends token-saving cleanups. Use when
  context feels bloated or before adding new rules/skills.
---

# Skill: Context Budget Audit (.agents/ & AGENTS.md)

Analyze token overhead across workspace customizations and keep the agent harness lean.

## Phase 1: Inventory

Scan workspace customization surfaces:
1. **Always-on Rules (`AGENTS.md`, `CLAUDE.md`):**
   - Check byte size (Antigravity per-file cap is 24 KB; keep `AGENTS.md` concise and free of duplicated skill prose).
   - Confirm `CLAUDE.md` stays a thin pointer to `AGENTS.md`.
2. **Skills & Agents (`.agents/skills/*/SKILL.md`, `.agents/agents/*.md`):**
   - Count lines and words per `SKILL.md` and inspect YAML `description` length.
   - Flag: `SKILL.md` > 200 lines (move bulky tables/checklists into `references/`), `description` > 40 words (injected into every turn).
   - Detect overlapping skills, contradictory agent instructions, or leftover deprecated `.agents/workflows/` files.
3. **MCP Servers (if configured):**
   - Flag unused servers or servers wrapping simple CLI tools (`git`, `gh`, `cmake`, `ctest`).

## Phase 2: Classify

| Bucket | Criteria | Action |
| :--- | :--- | :--- |
| **Always needed** | Core project rules in `AGENTS.md` or active C11/FSP skills | Keep concise |
| **On-demand** | Specialized skills (`adversarial-tdd`, `tdd-refactor`, `pr`, `session-checkout`, `architecture-decision-records`) | Keep lazy-loaded in `.agents/skills/` with tight descriptions |
| **Redundant / Irrelevant** | Duplicate prose between `AGENTS.md` and skills, or non-C11/wrong-stack instructions | Prune or merge |

## Phase 3: Report

Output a compact table:
- File path, line count, estimated tokens (`words * 1.3`), and concrete action (`Keep` / `Trim` / `Move to references/` / `Remove`).
- Keep total always-on rule overhead minimal so maximum context remains for `include/`, `src/`, and `tests/`.
