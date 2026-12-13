---
name: build-fix
description: >-
  Incrementally diagnose and fix C11 (-Wall -Wextra -Wpedantic), CMake, POSIX,
  pthread, GTK3, ASan/UBSan, or TSan build and test failures with minimal safe
  changes. Use when `cmake --build` or `ctest` fails.
---

# Skill: C11 / CMake Build & Sanitizer Fix

Incrementally fix compiler, linker, CMake, and sanitizer errors with minimal, safe diffs.

## Step 1: Run Target Build (Linux / WSL)

Choose the failing configuration from `.github/workflows/ci.yml`:

| Target | Command |
| :--- | :--- |
| Standard / Release | `cmake -B build -S . && cmake --build build --parallel` |
| ASan + UBSan | `cmake -B build-asan -S . -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g" && cmake --build build-asan --parallel` |
| TSan | `cmake -B build-tsan -S . -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=thread -fno-omit-frame-pointer -g -O1" && cmake --build build-tsan --parallel` |
| Format check | `find include src tests -type f \( -name "*.h" -o -name "*.c" \) -exec clang-format --dry-run --Werror {} +` |

## Step 2: Parse and Group Errors

1. Capture compiler/linker/sanitizer stderr.
2. Group errors by file path and fix in dependency order:
   - `CMakeLists.txt` / missing source files or link targets (`fsp_common`, `fsp_server_core`, `fsp_client_api`, `fsp_cli_core`, `fsp_client_net`, `fsp_gui_login_logic`, `fsp_gui_main_logic`, `Threads::Threads`)
   - Header declarations (`include/`) and `_POSIX_C_SOURCE=200809L` visibility
   - C11 strict warnings (`-Wall -Wextra -Wpedantic`: signed/unsigned mismatch, unused params, implicit conversions, non-standard extensions)
   - Linker undefined references
   - ASan/UBSan/TSan runtime faults

## Step 3: Minimal Fix Loop (One Root Cause at a Time)

For each error:
1. **Read context** (at least 15 lines around the failing line and its header declaration).
2. **Diagnose root cause** — never silence warnings with unsafe casts or by relaxing `-Wall -Wextra -Wpedantic`.
3. **Apply minimal edit** preserving `FSPProtocol.h` (42B/88B) and `goto cleanup` ownership.
4. **Re-run build & affected `ctest`** to confirm the error is resolved without introducing new errors.

## Step 4: Guardrails

STOP and ask the developer if:
- A fix introduces **more errors than it resolves**.
- The **same error persists after 3 attempts**.
- Fixing the error would require **changing `FSPProtocol.h`** or altering SRS architecture.
- The failure is due to a **missing OS package** (e.g. `libgtk-3-dev`, `cmake`, `clang-format==18.1.3`).

## Step 5: Summary

Report concisely:
- Errors fixed (file path + root cause)
- Build/CTest commands verified
- Any remaining blockers or environment dependencies
