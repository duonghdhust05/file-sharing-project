---
name: adversarial-tdd
description: >-
  Contract-first vertical-slice TDD for FSP C11 modules (M1-M4): Phase 1 RED per
  slice with AI edge-case harvest and anti-illusion checks, Phase 2 Minimum GREEN
  without over-engineering, then handoff to tdd-refactor. Skip for pure GTK
  widget layouts.
---

# Skill: Contract-First Vertical-Slice TDD (C11 / CTest)

> Replaces the legacy 2-gate workflow with a strict **3-phase iterative loop per vertical slice**:
> **`Phase 0 (plan-drift: Contract & Slices)` -> `Phase 1 (Slice RED + Edge-Case Harvest)` -> `Phase 2 (Minimum GREEN)` -> `Phase 3 (tdd-refactor: Reviewer & Architect)` -> Loop next slice / newly surfaced edge cases.**

## 1. Load Reference Pack

Read [c11-probes.md](./references/c11-probes.md) for the 6 Mandatory Probes, 4-Layer C11 Test Architecture, `tests/test_util.h` hygiene macros, and the Stress / Boundary-Fuzz vector matrix before writing tests.

## 2. Anti-Illusion Rules (Zero Fake Tests)

1. **No Tautologies:** Never write `assert(1)`, always-succeeding stubs, or duplicate production logic inside a test to compare against itself.
2. **Real Boundaries Only:** Call real module functions (`fsp_parse_frames`, `fsp_can_access`, `vfs_resolve`, `fsp_server_create(0, ...)`, etc.) on real byte buffers, `socketpair(AF_UNIX, SOCK_STREAM, 0, sv)`, or temp directories (`mkdtemp()`).
3. **Hardcode Independent Expected Values:** Assert exact `fsp_status_t` codes (`400`/`401`/`403`/`404`/`409`/`413`/`500`), exact byte counts, exact CRC32 mismatches, and real disk/JSON-lines state.
4. **Resource Hygiene:** Wrap socket/file tests with `CHECK_NO_FD_LEAK` and `CHECK_NO_PART_FILES` from `tests/test_util.h`.
5. **Traceability (`@covers`):** Annotate every `test_*()` function with `/* @covers: UCxx, FR-x.y, NFR-xx */` matching `docs/uc-details/UC-CHECKLIST.md` and `docs/uc-details/NFR-CHECKLIST.md`.
6. **Test Immutability Lock:** Once RED tests for a slice are approved, NEVER weaken assertions, delete cases, or bypass failures during GREEN or REFACTOR. If a test spec itself is wrong, stop and ask for developer approval to update it.
7. **GUI State-Machine Completeness (M4):** Every Sans-IO GUI logic test must cover (a) success + state/cwd update, (b) business errors (`403`/`404`/`409`) distinct from `401` session expiration, and (c) mismatched `req_id` or `CLIENT_EV_PROGRESS` must not unlock `busy` flags.

## 3. Phase 1 — Vertical-Slice RED & Edge-Case Harvest (Gate 1)

Never try to design 100% of domain tests in one monolithic upfront pass. Execute per **vertical slice** from the approved `plan-drift` Micro-Plan (or from deferred `Đề xuất test bổ sung` produced by `tdd-refactor`):

1. **Contract & Minimal Failing Stubs:** Confirm the slice's locked Contract (I/O, state transitions, invariants, storage/wire schema). Edit ONLY the public `.h` interface and minimal failing stubs in `.c` (returning explicit error codes like `-1` or `FSP_STATUS_INTERNAL_SERVER_ERROR`).
2. **Write Core Slice RED Tests:** Add focused tests in `tests/test_<module>.c` following `docs/TDD/templates/c11_test_template.c` (register in `CMakeLists.txt` if new) covering the slice's happy flow, state transitions, and core invariants.
3. **Mandatory AI Edge-Case & Business-Error Harvest (Before Locking RED):**
   Interrogate the slice's **Contract + State Transitions + Invariants + Storage/Wire Schema** against `references/c11-probes.md` (6 Probes + Boundary/Fuzz + Concurrency matrix) to identify missing edge cases, invalid state transitions, malformed inputs, partial I/O, or disk/metadata desync errors.
   - Fold clear MUST-contract edge cases directly into the slice's RED test set.
   - Flag any ambiguous/SRS-borderline edge cases to the developer for confirmation before locking.
4. **Verify True RED (Linux / WSL):**
   ```bash
   cmake -B build -S .
   cmake --build build --parallel
   ctest --test-dir build -R <TestName> --output-on-failure
   ```
   Confirm tests **compile cleanly under `-Wall -Wextra -Wpedantic`** and **FAIL on the expected behavioral assertion** (never syntax or linker errors).
5. **Present & STOP for Approval:** Emit a compact **`Slice` -> `@covers` -> `Edge Cases Added` -> `RED Reason`** table and wait for developer approval before entering Phase 2.

## 4. Phase 2 — Minimum GREEN (Gate 2 — Anti-Over-Engineering)

The sole job of GREEN is to prove the **locked contract and test design work** with **minimal complexity** — NOT to optimize or architect the entire system prematurely.

1. **Keep RED Assertions Locked:** Never relax a single assertion.
2. **Minimal, Direct C11 Implementation:** Write the simplest straightforward C11 code in `src/` that genuinely satisfies the slice's contract and turns all tests GREEN.
   - **Honor hard non-negotiables:** Do not break `FSPProtocol.h` (42B/88B), `realpath()` sandbox, `fsp_can_access()`, fixed 64 KB buffers, or produce fake hardcoded test-passing shortcuts ("plausible but subtly wrong").
   - **Defer to Phase 3 (`tdd-refactor`):** Do NOT prematurely optimize throughput/indexing, invent speculative abstractions/helpers, or add untested behavior beyond the current slice's contract.
3. **Sequential File Edits:** Never issue parallel `edit_file` calls targeting the same source file (especially on Windows/WSL2 `/mnt/c`); edit the same file sequentially to prevent duplicate blocks.
4. **Confirm Baseline GREEN:** Run `ctest --test-dir build --output-on-failure` (slice test + full suite). Once 100% GREEN, **STOP implementing**.

## 5. Mandatory Transition -> Phase 3 (`tdd-refactor`)

- **Do NOT jump straight from GREEN to `preflight-audit` or commit.**
- Immediately hand off to the **`tdd-refactor`** skill to switch into the **Reviewer & Architect** role, audit the GREEN diff against the Fixed Standards Checklist (`A–F`), refactor safely in small steps, and output the **Refactor Report**.
- Any missing edge-case tests surfaced in the Refactor Report's **Đề xuất test bổ sung** become inputs for the **next Phase 1 (RED) slice**!
