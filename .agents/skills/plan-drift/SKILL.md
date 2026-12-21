---
name: plan-drift
description: >-
  Pre-implementation recon, SRS-to-HEAD drift check, Contract & Invariant Lock
  (I/O, state transitions, invariants, storage/wire schema), Call-Graph census,
  and vertical-slice Micro-Plan (< 80 lines) for FSP C11 tasks. Skip for trivial
  doc/typo edits.
---

# Skill: Plan, Drift Check & Contract Lock (Phase 0)

## 1. Mechanical Reconnaissance (Mandatory Before Planning)

1. **Verify workspace state:** Run `git status --short && git branch --show-current && git rev-parse --short HEAD`.
2. **SRS, Protocol & Symbol SSOT check:**
   - Verify the target requirement (`UCxx`, `FR-x.y`, `NFR-xx`) and MoSCoW priority in `docs/pdf-document/SRS.md`, `docs/uc-details/UC-CHECKLIST.md`, and `docs/uc-details/NFR-CHECKLIST.md`. If a request exceeds SRS MUST scope while MUST items remain open, ask before proceeding.
   - Verify exact constants/structs in `include/common/FSPProtocol.h` (`FSPHeader` = 42B, `FileChunkHeader` = 88B, `fsp_status_t`, `FSP_EV_*`). Never propose changing the protocol contract without all 4 members' approval.
   - Read exact headers/implementations for every target enum, struct, lock, and return convention (e.g., `send_exact`/`recv_exact` in `fsp_socket.h`, `0` vs `FSP_STATUS_OK = 200` in `fsp_client_api.c`, `fsp_vfs_lock -> g_perm_lock -> g_user_lock`). Never guess symbols from memory.
3. **Call-Graph census:** Run `git grep` across `include/`, `src/`, and `tests/` for every target function, struct, or constant to list 100% of callers. Never guess callers or scan `build*` directories.
4. **Module boundary check:** Confirm which member scope (`M1` network, `M2` auth/perm, `M3` VFS/transfer/search, `M4` CLI/GTK GUI) owns the touched files.

## 2. Contract & Invariant Lock (BEFORE Writing Any RED Test)

Do NOT attempt to cover 100% of the domain in a single upfront test dump. Lock the **behavioral contract** and decompose into **vertical slices** first:

1. **Input / Output Contract:** Exact C signatures, wire JSON/TSV keys, exact `fsp_status_t` / return codes (`200`/`201`/`400`/`401`/`403`/`404`/`409`/`413`/`500` or `0`/`-1`).
2. **State Transitions:** Legal lifecycle transitions AND explicitly forbidden transitions (e.g., `FILE_CHUNK` without active upload, token reuse after logout, GUI `busy` unlocked by mismatched `req_id`).
3. **Domain Invariants:** Properties that MUST NEVER break (e.g., `PRIVATE` + `0666` denies non-owner, `realpath()` stays inside `./storage/server_root`, 0 leftover `.part` files on abort, disk ↔ `permissions.json` sync).
4. **Storage & Wire Schema:** Exact records/fields touched in `storage/users.json`, `storage/permissions.json`, `fsp_session_t`, `./storage/server_root`, or FSP frame/TSV payloads.
5. **Vertical Slice Breakdown:** Split the UC/feature into **2–4 small vertical slices** (e.g., `Slice 1`: core happy path + contract -> `Slice 2`: authz/sandbox/business errors -> `Slice 3`: corrupt/disconnect/concurrency/boundary). Each slice runs its own `RED -> Minimum GREEN -> REFACTOR` loop.

## 3. Output Format: Micro-Plan (<= 80 lines)

Align with `docs/TDD/templates/micro-plan-template.md` and emit ONLY this compact structure:

```markdown
### MICRO-PLAN [M1|M2|M3|M4]: <Feature / UC Title>

- **HEAD Verified:** `<sha>` (`<branch>`) | **Drift Findings:** <None or exact SRS/code mismatch>
- **SRS Coverage (`@covers`):** `<UCxx, FR-x.y, NFR-xx>` (Priority: MUST | SHOULD | COULD)
- **Call-Graph Callers:** <exact file list from git grep>
- **Locked Contract & Invariants:**
  - I/O & Wire/Storage Schema: <exact signatures, JSON/TSV keys, status codes, users/permissions/VFS impact>
  - State Transitions (Valid / Forbidden): <A -> B; reject X -> Y with 4xx>
  - Domain Invariants: <non-negotiable truths; lock order `fsp_vfs_lock -> g_perm_lock -> g_user_lock`>
- **STRICT Boundaries:**
  - Protocol: `FSPHeader` (42B) / `FileChunkHeader` (88B) untouched
  - Sans-IO Seam: <pure logic separated from socket/FS/GTK I/O>
  - Security / Hygiene: <`realpath()` + `O_NOFOLLOW`, `fsp_can_access()`, `goto cleanup`, `.part` cleanup>
- **Vertical Slices (RED -> Min GREEN -> REFACTOR per slice):**
  1. `Slice 1`: <core happy-path flow + contract>
  2. `Slice 2`: <authz / sandbox / business-error paths>
  3. `Slice 3`: <corrupt / disconnect / concurrency / boundary-fuzz edge cases>
- **Impacted Files:** `include/...`, `src/...`, `tests/test_...c`, `CMakeLists.txt`
- **Out of Scope / Open Risks:** <1-2 bullets>
```

## 4. Gate & Refinement Rules

- **STOP** after emitting the Micro-Plan and wait for developer approval before entering `adversarial-tdd` (Phase 1 RED).
- On feedback: apply **differential updates only** (do not rewrite approved sections).
- **Circuit Breaker:** Max 2 plan rounds; if ambiguity remains, ask the developer to clarify against `docs/pdf-document/SRS.md`.
