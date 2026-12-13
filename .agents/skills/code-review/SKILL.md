---
name: code-review
description: >-
  Comprehensive C11/POSIX/FSP code review for local uncommitted changes or a
  GitHub PR (pass PR number/URL for PR mode). Integrates silent-failure hunting
  and anti-illusion test quality checks. Use before committing, opening a PR,
  or reviewing a teammate's branch.
---

# Skill: C11 / FSP Code Review (Local & PR Mode)

## Mode Selection

- If the user provides a PR number, PR URL, or `--pr`: use **PR Review Mode** (`gh pr diff <pr>` + `gh pr view <pr>`).
- Otherwise: use **Local Review Mode** (`git diff --name-only HEAD` and `git diff HEAD`).

If no changed files exist, stop and report "Nothing to review."

## Review Checklist (Severity-Ordered, Aligned with Fixed Standards A–F)

Inspect the diff first; read surrounding functions only where needed for context. Use `tdd-refactor/references/fsp-standards-framework.md` as the canonical project baseline.

### 1. CRITICAL — Security, Protocol & Fail-Closed Invariants (A1, A3, B2, C2–C3, D2, D5, E1–E4)
- **Protocol Contract (`FSPProtocol.h`):** Any unapproved change to `FSPHeader` (42B), `FileChunkHeader` (88B), constants, or `FSP_EV_*` names.
- **Forbidden Libraries:** Any use of high-level networking libraries (Boost.Asio, libcurl, libuv, ZeroMQ, etc.) instead of POSIX `<sys/socket.h>` + `<pthread.h>`.
- **Path Traversal / Symlink TOCTOU:** Client-supplied paths used without normalization + `realpath()` prefix check against `./storage/server_root`, or mutations missing `O_NOFOLLOW` + `*at()` under `fsp_vfs_lock()`.
- **Auth & Permission Bypass:** Missing session token check (`401`) or missing `fsp_can_access()` check (`403`); `PRIVATE` files leaking even with `0666` bits; unauthorized files leaked in `DIR_LIST`/`SEARCH_QUERY`/`FOLDER_DOWNLOAD_REQ`.
- **Buffer Overflow / Unchecked Lengths:** `payload_len > FSP_BUFFER_SIZE` (128 KB) not rejected before `malloc`/`recv_exact`; unbounded `strcpy`/`sprintf`/`memcpy`; unchecked `snprintf` truncation or integer wraparound.
- **Silent Failure Hunting:**
  - `send_exact()` / `recv_exact()` (`<= 0` other than `EINTR` retry) swallowed instead of closing socket, freeing session, and unlinking `.part`.
  - Unchecked `malloc`, `calloc`, `fopen`, `open`, `pthread_mutex_lock`, or `fsp_json_fields_t.overflow`.
  - Corrupted CRC32 chunk logged or ignored instead of aborting transfer and removing `.part`.

### 2. HIGH — Persistence, Memory, Concurrency & Test Hygiene (A2, B1, B3–B4, C1, C3–C4, D1, D3, F1–F5)
- **Persistence & Disk↔Metadata Atomicity:** `users.json`/`permissions.json` not written via `.tmp` + `rename()`; missing rollback when disk mutation succeeds but metadata update fails (or vice versa); upload overwriting existing target instead of `409` (`linkat`).
- **Leaks on Error Paths:** Early `return` leaking heap allocations, FDs (`close`), `FILE*` (`fclose`), `DIR*`, or mutexes (`pthread_mutex_unlock`). Prefer single `goto cleanup` exit.
- **Data Races & Deadlocks:** Shared state accessed without `pthread_mutex_t`, violation of global lock order (`fsp_vfs_lock -> g_perm_lock -> g_user_lock`), or holding `fsp_vfs_lock` during socket I/O.
- **Large File Streaming:** File upload/download reading whole files into RAM instead of fixed 64 KB chunks (`FSP_DEFAULT_CHUNK_SIZE`).
- **GTK Thread Safety (M4):** Network thread touching GTK widgets directly instead of dispatching via `g_idle_add()`.
- **Anti-Illusion Test Audit (`tests/`):**
  - Any `assert(1)`, always-succeeding mock, weakened assertion, or duplicated production logic inside a test.
  - Missing `/* @covers: UCxx, FR-x.y, NFR-xx */` tag or missing `CHECK_NO_FD_LEAK` / `CHECK_NO_PART_FILES`.
  - Missing coverage for relevant Probes (1–6), deterministic stress races (F3), or boundary/malformed-input vectors (F4).

### 3. MEDIUM — Maintainability, Refactoring & Scope (A4, D4, D5)
- **Unrefactored GREEN Shortcuts / Over-Engineering:** Speculative abstractions, premature optimizations lacking measurement, or duplicated fragile code left unrefactored after GREEN.
- **Formatting & Warnings:** Violations of `.clang-format` (18.1.3) or code that triggers `-Wall -Wextra -Wpedantic`.
- **Scope Creep:** Unrequested features beyond SRS MUST requirements (TLS, thread pool, regex search, resume) while MUST items remain incomplete.
- **Clarity:** Functions overly complex or hard for the owning member (M1–M4) to explain during grading.

## Report Format

Group findings by severity (`CRITICAL`, `HIGH`, `MEDIUM`, `LOW`):
- **Location:** `path/to/file.c:L12-L34`
- **Issue:** Concrete technical explanation of the defect or risk
- **Suggested Fix:** Minimal C11 fix

**Verdict:** Block approval if any `CRITICAL` or `HIGH` issue is present. Never approve code with security, memory-safety, or silent-failure defects.
