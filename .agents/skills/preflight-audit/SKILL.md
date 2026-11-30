---
name: preflight-audit
description: >-
  Run deterministic C11 mechanical pre-flight checks (clang-format 18.1.3, CMake
  Release, ASan+UBSan, TSan, CTest) and audit git diff against FSP invariants
  (42B/88B protocol, fail-closed sockets, path traversal, 4 C11 traps) before
  committing or opening a PR. Use right after tests turn GREEN.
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
```

*(If running on Windows without WSL available in the current shell, note clearly which checks could not be executed locally and must be verified on Linux/WSL or CI.)*

## 2. Scoped Diff Inspection (FSP & 4-Trap C11 Audit)

Inspect `git diff --stat` and `git diff HEAD`:

1. **Protocol Contract Integrity:** Verify `include/common/FSPProtocol.h` (`FSPHeader` = 42B, `FileChunkHeader` = 88B, constants, event names) was NOT altered without full-team agreement.
2. **Scope & Module Boundary:** Confirm modified files match the approved Micro-Plan and member scope (M1–M4). Revert unapproved edits.
3. **4 C11 Traps Audit:**
   - **Memory / FD Leaks:** Any early `return` bypassing `free()`, `close()`, `fclose()`, or `pthread_mutex_unlock()`? Prefer `goto cleanup`.
   - **Buffer Bounds:** Is `payload_len` validated before allocation/read? Are `snprintf`/`memcpy` bounded? Are file transfers using fixed 64 KB buffers (never loading whole files into RAM)?
   - **Fail-Closed I/O:** Does `recv()`/`send() <= 0` (excluding `EINTR` retry) close the socket, release session/resources, and `unlink()` any `.part` file?
   - **Sandbox & Authz:** Are all client paths normalized + verified with `realpath()` under `./storage/server_root`? Are `401`/`403` enforced with zero bypass branches?
4. **Test Quality & Immutability:** Confirm zero fake tests (`assert(1)`, always-true stubs), `@covers` tags present, and `CHECK_NO_FD_LEAK` / `CHECK_NO_PART_FILES` used where applicable.

## 3. Handoff Summary

Present concisely:
- **Checks Table:** `clang-format`, `Release`, `ASan+UBSan`, `TSan` (PASS / FAIL / NOT RUN + test counts).
- **Diff Summary:** `git diff --stat` and any deviations from Micro-Plan.
- **Blocking Findings:** Any CRITICAL/HIGH issue found (must fix before PR/merge).
