---
name: architecture-decision-records
description: >-
  Capture significant architectural or protocol trade-off decisions as compact
  ADRs under docs/adrs/. Use when choosing between technical alternatives,
  documenting why a design was picked over another, or answering "why did we
  choose X?". Always keep SRS.md and SDD.md authoritative.
---

# Skill: Architecture Decision Records (ADR)

## When to Activate

- The user explicitly asks to record a decision ("ADR this", "ghi lại quyết định kiến trúc").
- The team chooses between significant alternatives (e.g., lock granularity, manifest format, VFS path strategy, GTK thread dispatch pattern).
- The user asks "why did we choose X?" — check existing ADRs and `docs/pdf-document/SDD.md` first.

Do NOT create an ADR for routine bugfixes or minor refactors.

## Storage Location & Naming

- Directory: `docs/adrs/`
- Filename: `NNNN-short-kebab-title.md` (e.g., `0001-pthread-per-client-lock-order.md`)
- Note: `docs/pdf-document/SRS.md` remains the single source of truth for requirements. An ADR cannot override SRS MUST requirements or `include/common/FSPProtocol.h` without all 4 members' agreement.

## Compact ADR Template

```markdown
# ADR-NNNN: <Decision Title>

- **Date:** YYYY-MM-DD
- **Status:** proposed | accepted | deprecated | superseded by ADR-NNNN
- **Module(s):** M1 | M2 | M3 | M4
- **SRS/SDD Ref:** <e.g., SRS FR-6, SDD §3.1>

## Context
<2-4 sentences describing the technical problem and constraints.>

## Decision
<1-3 sentences stating the chosen design clearly.>

## Alternatives Considered
- **Option A (<name>):** Pros / Cons / Why rejected.
- **Option B (<name>):** Pros / Cons / Why rejected.

## Consequences
- **Positive:** <benefits>
- **Negative / Risks:** <trade-offs and mitigations>
```

## Workflow

1. Check existing files in `docs/adrs/` (if any) to pick the next sequence number.
2. Verify referenced files, structs, and symbols against `HEAD` before writing.
3. Keep the ADR concise (< 60 lines) and factual — no unverified performance claims.
