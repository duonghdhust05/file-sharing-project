---
name: preflight-audit
description: >-
  Run deterministic C11 mechanical pre-flight checks (clang-format 18.1.3, CMake
  Release, ASan+UBSan, TSan, CTest) and audit git diff against FSP standards
  before committing or opening a PR. Use after `tdd-refactor` finishes and tests
  are GREEN.
---

# Skill: Mechanical Pre-Flight & Diff Audit (C11 / FSP)

## 1. Run Deterministic Checks First (Linux / WSL)

Never report PASS without observed command output. Run the exact CI matrix from `.github/workflows/ci.yml`:

```bash
# 1. Code formatting (pinned clang-format 18.1.3 in CI)
find include src tests -type f \( -name "*.h" -o -name "*.c" \) -exec clang-format --dry-run --Werror {} +

# 2. Release build + CTest
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# 3. Debug build with ASan + UBSan (NFR-G1)
cmake -B build-asan -S . -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g"
cmake --build build-asan --parallel
ctest --test-dir build-asan --output-on-failure

# 4. ThreadSanitizer build (NFR-C3)
cmake -B build-tsan -S . -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_FLAGS="-fsanitize=thread -fno-omit-frame-pointer -g -O1"
cmake --build build-tsan --parallel
ctest --test-dir build-tsan --output-on-failure

# 5. Living Docs Governance (canonical roles, links, @covers traceability, NFR-G3)
python3 scripts/check_docs_governance.py
```

*(If running on Windows without WSL available in the current shell, note clearly which checks could not be executed locally and must be verified on Linux/WSL or CI.)*

## 2. Scoped Diff Inspection (FSP Standards A–F & 4-Trap Audit)

Cross-check `git diff --stat` and `git diff HEAD` against `tdd-refactor/references/fsp-standards-framework.md`:

1. **Protocol Contract Integrity (A1–A2):** Verify `include/common/FSPProtocol.h` (`FSPHeader` = 42B, `FileChunkHeader` = 88B, constants, event names) was NOT altered without full-team agreement.
2. **Scope, Refactor Gate & Module Boundary (A4):** Confirm modified files match the approved Micro-Plan and member scope (M1–M4), and confirm a `tdd-refactor` pass was completed after GREEN. Revert unapproved edits.
3. **4 C11 Traps & Persistence Audit (B1–B3, C1–C3, D1–D2, E1–E4):**
   - **Memory / FD Leaks:** Any early `return` bypassing `free()`, `close()`, `fclose()`, or `pthread_mutex_unlock()`? Prefer `goto cleanup`.
   - **Buffer Bounds:** Is `payload_len` validated (`<= 128 KB`) before allocation/read? Are `snprintf`/`memcpy` bounded? Are file transfers using fixed 64 KB buffers (never loading whole files into RAM)?
   - **Fail-Closed I/O & Atomicity:** Does `send_exact()`/`recv_exact()` error (`<= 0` excluding `EINTR`) close the socket, release session/resources, and `unlink()` any `.part` file? Do `users.json`/`permissions.json` write via `.tmp` + `rename()`?
   - **Sandbox, Lock Order & Authz:** Are all client paths normalized + verified with `realpath()` + `O_NOFOLLOW` under `./storage/server_root`? Is lock order `fsp_vfs_lock -> g_perm_lock -> g_user_lock` preserved with zero lock held across socket I/O? Are `401`/`403` enforced with zero bypasses?
4. **Test Quality & Immutability (F1–F5):** Confirm zero fake tests (`assert(1)`, always-true stubs), `@covers` tags present, `CHECK_NO_FD_LEAK` / `CHECK_NO_PART_FILES` used, and no locked RED assertions weakened.
5. **Living Docs Governance (`.agents/skills/living-docs-governance/SKILL.md`):** Confirm `scripts/check_docs_governance.py` passes (no duplicate canonical docs, no dead links, all checked `[x]` items backed by `@covers`), verify behavior/limit changes in `include/` or `src/` are synced to canonical docs (`UC-CHECKLIST.md`, `NFR-CHECKLIST.md`, `UCxx`, or `docs/adrs/`), and reject unmeasured claims.

## 3. Handoff Summary

Present concisely:
- **Checks Table:** `clang-format`, `Living Docs Governance`, `Release`, `ASan+UBSan`, `TSan` (PASS / FAIL / NOT RUN + test counts).
- **Diff Summary:** `git diff --stat`, doc sync status (`SYNCED` or remaining drift items), and any deviations from Micro-Plan.
- **Blocking Findings:** Any CRITICAL/HIGH issue found (must fix before PR/merge).
