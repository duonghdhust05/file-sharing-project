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

## Review Checklist (Severity-Ordered)

Inspect the diff first; read surrounding functions only where needed for context.

### 1. CRITICAL — Security, Protocol & Fail-Closed Invariants
- **Protocol Contract (`FSPProtocol.h`):** Any unapproved change to `FSPHeader` (42B), `FileChunkHeader` (88B), constants, or `FSP_EV_*` names.
- **Forbidden Libraries:** Any use of high-level networking libraries (Boost.Asio, libcurl, libuv, ZeroMQ, etc.) instead of POSIX `<sys/socket.h>` + `<pthread.h>`.
- **Path Traversal / Sandbox Escape:** Client-supplied paths used without normalization + `realpath()` prefix check against `./storage/server_root`.
- **Auth & Permission Bypass:** Missing session token check (`401`) or missing `fsp_can_access()` check (`403`); `PRIVATE` files leaking even with `0666` bits.
- **Buffer Overflow / Unchecked Lengths:** `payload_len` not bounds-checked before `malloc`/`recv`; unbounded `strcpy`/`sprintf`/`memcpy`.
- **Silent Failure Hunting:**
  - `recv()` / `send()` returning `<= 0` (other than `EINTR` retry) swallowed instead of closing socket, freeing session, and unlinking `.part`.
  - Unchecked `malloc`, `calloc`, `fopen`, `open`, `pthread_mutex_lock`, or `snprintf` truncation.
  - Corrupted CRC32 chunk logged or ignored instead of aborting transfer and removing `.part`.

### 2. HIGH — C11 Memory, Concurrency & Resource Hygiene
- **Leaks on Error Paths:** Early `return` leaking heap allocations, FDs (`close`), `FILE*` (`fclose`), or mutexes (`pthread_mutex_unlock`). Prefer single `goto cleanup` exit.
- **Data Races & Deadlocks:** Shared state (user table, sessions, permissions) accessed without `pthread_mutex_t`/`pthread_rwlock_t`, or inconsistent lock ordering across functions.
- **Large File Streaming:** File upload/download reading whole files into RAM instead of fixed 64 KB chunks (`FSP_DEFAULT_CHUNK_SIZE`).
- **GTK Thread Safety (M4):** Network thread touching GTK widgets directly instead of dispatching via `g_idle_add()`.
- **Anti-Illusion Test Audit (`tests/`):**
  - Any `assert(1)`, always-succeeding mock, or duplicated production logic inside a test.
  - Missing `/* @covers: UCxx, FR-x.y, NFR-xx */` tag on new `test_*()` functions.
  - Missing `CHECK_NO_FD_LEAK` / `CHECK_NO_PART_FILES` on socket/file tests.
  - Missing coverage for relevant Probes (1–6) from `docs/TDD/README.md`.

### 3. MEDIUM — Maintainability & Standards
- **Formatting & Warnings:** Violations of `.clang-format` or code that will trigger `-Wall -Wextra -Wpedantic`.
- **Scope Creep:** Unrequested features beyond SRS MUST requirements (e.g., TLS, thread pool, regex search, resume) while MUST items remain incomplete.
- **Clarity:** Functions overly complex or hard for the owning member (M1–M4) to explain during grading.

## Report Format

Group findings by severity (`CRITICAL`, `HIGH`, `MEDIUM`, `LOW`):
- **Location:** `path/to/file.c:L12-L34`
- **Issue:** Concrete technical explanation of the defect or risk
- **Suggested Fix:** Minimal C11 fix

**Verdict:** Block approval if any `CRITICAL` or `HIGH` issue is present. Never approve code with security, memory-safety, or silent-failure defects.
