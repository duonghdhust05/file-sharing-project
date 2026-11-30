---
name: adversarial-tdd
description: >-
  Design and write failing (RED), anti-illusion C11 adversarial tests for FSP
  modules (M1-M4) following the Light Dual-Gate workflow and 6 Probes. Use after
  Micro-Plan approval on networking, auth/permission, VFS/transfer, or client API
  tasks. Do NOT use for pure GTK widget layout code or trivial doc edits.
---

# Skill: Adversarial TDD & Light Dual-Gate (C11 / CTest)

## 1. Load Reference Pack

Read [c11-probes.md](./references/c11-probes.md) for the full 6-Probe matrix, 4-layer C11 test architecture, and `tests/test_util.h` hygiene macros before writing tests.

## 2. Anti-Illusion Rules (Zero Fake Tests)

1. **No Tautologies:** Never write `assert(1)`, stub functions that always return `true`/`0`, or duplicate the production algorithm inside the test to compare against itself.
2. **Real Boundaries Only:** Call real module functions (`fsp_parse_frames`, `fsp_can_access`, `vfs_resolve`, `fsp_server_create(0, ...)`, etc.) on real byte buffers, `socketpair(AF_UNIX, SOCK_STREAM, 0, sv)`, or temp directories (`mkdtemp()`).
3. **Hardcode Independent Expected Values:** Assert exact status codes (`FSP_STATUS_UNAUTHORIZED`, `FSP_STATUS_FORBIDDEN`, `FSP_STATUS_OK`), exact byte counts, exact CRC32 mismatches, and real filesystem state on disk.
4. **Resource Hygiene:** Wrap socket/file tests with `CHECK_NO_FD_LEAK` and `CHECK_NO_PART_FILES` from `tests/test_util.h`.
5. **Traceability (`@covers`):** Annotate every `test_*()` function with:
   ```c
   /* @covers: UCxx, FR-x.y, NFR-xx */
   ```
   matching `docs/uc-details/UC-CHECKLIST.md` and `docs/uc-details/NFR-CHECKLIST.md`.
6. **Test Immutability Lock:** Once RED tests are approved at Gate 1, NEVER weaken assertions, remove cases, or bypass failures during implementation. If a test spec itself is wrong, stop and ask for approval to update it.
7. **GUI State-Machine Completeness (M4):** Every Sans-IO GUI logic test must cover all 3 branches: (a) success + state/cwd update, (b) business errors (`403`/`404`/`409`) distinct from `401` session expiration, and (c) mismatched `req_id` or `CLIENT_EV_PROGRESS` events must not unlock `busy` flags.

## 3. Gate 1 — Spec & RED Execution

1. Edit only the public `.h` interface and add minimal failing stubs in `.c` (returning explicit error codes, e.g., `-1` or `FSP_STATUS_INTERNAL_SERVER_ERROR`).
2. Write `tests/test_<module>.c` following `docs/TDD/templates/c11_test_template.c` and register the target in `CMakeLists.txt`.
3. Build and run CTest on Linux/WSL:
   ```bash
   cmake -B build -S .
   cmake --build build --parallel
   ctest --test-dir build -R <TestName> --output-on-failure
   ```
4. Confirm tests **compile cleanly under `-Wall -Wextra -Wpedantic`** and **FAIL on the expected behavioral assertion** (not syntax or linker errors).
5. Present a compact **`@covers` -> Test -> RED Reason** table and **STOP** for approval before implementing production logic.

## 4. Gate 2 — Minimum Green & Sanitizer Verification

1. Keep test assertions intact; implement clean C11 code in `src/` with `goto cleanup` error paths and fixed 64 KB transfer buffers.
2. Verify 100% PASS across **Debug (ASan + UBSan)** and **TSan** builds (see `preflight-audit` skill).
3. **Sequential File Edits:** Never issue parallel `edit_file` calls targeting the same source file (especially on Windows/WSL2 `/mnt/c`); apply edits to the same file sequentially to prevent duplicate blocks.
