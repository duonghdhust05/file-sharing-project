---
name: plan-drift
description: >-
  Pre-implementation reconnaissance, SRS-to-HEAD drift check, Call-Graph census,
  and concise Micro-Plan (< 80 lines) for FSP C11 features, bugfixes, or refactors.
  Use before implementing M1-M4 modules or multi-file changes. Do NOT use for
  trivial single-file typo or doc edits.
---

# Skill: Plan & Drift Check (Gate 1 Preparation)

## 1. Mechanical Reconnaissance (Mandatory Before Planning)

1. **Verify workspace state:** Run `git status --short && git branch --show-current && git rev-parse --short HEAD`.
2. **SRS & Protocol SSOT check:**
   - Verify the target requirement (`UCxx`, `FR-x.y`, `NFR-xx`) and MoSCoW priority in `docs/pdf-document/SRS.md` and `docs/uc-details/UC-CHECKLIST.md`. If a request exceeds SRS MUST scope while MUST items remain open, ask before proceeding.
   - Verify exact constants/structs in `include/common/FSPProtocol.h` (`FSPHeader` = 42B, `FileChunkHeader` = 88B, `fsp_status_t`, `FSP_EV_*`). Never propose changing the protocol contract without all 4 members' approval.
   - Before writing stubs or tests, read the exact header/implementation for every target enum, struct, and function return convention (e.g., `0` vs `FSP_STATUS_OK = 200` in `fsp_client_api.c`, `FSP_LEVEL_*` in `FSPProtocol.h`, `fsp_server_request_stop` in `fsp_server.h`). Never guess symbol names from memory.
3. **Call-Graph census:** Run `git grep` across `include/`, `src/`, and `tests/` for every target function, struct, or constant to list 100% of callers. Never guess callers or scan `build*` directories.
4. **Module boundary check:** Confirm which member scope (`M1` network, `M2` auth/perm, `M3` VFS/transfer, `M4` CLI/GTK GUI) owns the files being touched.

## 2. Output Format: Micro-Plan (<= 80 lines)

Align with `docs/TDD/templates/micro-plan-template.md` and emit ONLY this compact structure:

```markdown
### MICRO-PLAN [M1|M2|M3|M4]: <Feature / UC Title>

- **HEAD Verified:** `<sha>` (`<branch>`) | **Drift Findings:** <None or exact SRS/code mismatch>
- **SRS Coverage (`@covers`):** `<UCxx, FR-x.y, NFR-xx>` (Priority: MUST | COULD)
- **Call-Graph Callers:** <exact file list from git grep>
- **STRICT Boundaries:**
  - Protocol: `FSPHeader` (42B) / `FileChunkHeader` (88B) untouched
  - Sans-IO Seam: <pure logic separated from socket/FS I/O>
  - Security / Hygiene: <VFS `realpath()`, `fsp_can_access()`, `goto cleanup`, `.part` cleanup, lock order>
- **Impacted Files:**
  - Header: `include/...`
  - Source: `src/...`
  - Tests: `tests/test_...c` + `CMakeLists.txt`
- **Verification Plan (4 Layers / 6 Probes):**
  - Layer 1 (Sans-IO): <assertions>
  - Layer 2 (socketpair/mkdtemp): <assertions + CHECK_NO_PART_FILES>
  - Layer 3-4 (Loopback / Concurrency): <assertions + CHECK_NO_FD_LEAK + ASan/UBSan + TSan>
- **Out of Scope / Open Risks:** <1-2 bullets>
```

## 3. Gate & Refinement Rules

- **STOP** after emitting the Micro-Plan and wait for developer approval (**Gate 1**) before editing production code or writing RED tests.
- On feedback: apply **differential updates only** (do not rewrite approved sections).
- **Circuit Breaker:** Max 2 plan rounds; if ambiguity remains, ask the developer to clarify against `docs/pdf-document/SRS.md`.
