# Fixed Comprehensive Project Standards Framework (FSP C11)

Canonical quality, architecture, security, persistence, and testing baseline for **File Sharing Project (Topic 6 — Group 7)**.
Used as the fixed checklist for `tdd-refactor` (post-GREEN & full-repo audits) and `code-review` (local & PR reviews).
Grounded in `AGENTS.md`, `include/common/FSPProtocol.h`, `docs/pdf-document/SRS.md` v3.1, `docs/pdf-document/SDD.md` v2.1, and `docs/uc-details/NFR-CHECKLIST.md`.

---

## Group A — Domain, Protocol Contract & Business Logic

| ID | Standard | Verification Criteria | Sev |
| :-: | :--- | :--- | :-: |
| **A1** | **Wire Protocol Immutability** | `FSPHeader` = 42B (`magic=0xAA`, `type=1..7`, `payload_len <= 128 KB`, `event[32]` NUL-terminated, CRC32) & `FileChunkHeader` = 88B (`chunk_size <= 64 KB`, big-endian) untouched without full 4-member approval. | CRIT |
| **A2** | **Flat JSON + TSV Payload Contract** | Line 1 is flat JSON (no nested objects/arrays; reject `\u0000`/control chars per `NFR-E4`). Optional `\n` + TSV rows (`DIR_LIST`, `SEARCH_QUERY`, `Manifest`, `PERM_GET share_list`). Always check `fsp_json_fields_t.overflow` before sending. | HIGH |
| **A3** | **Domain State Transitions & Invariants** | **Auth:** first user `id=1` (Admin) + `/home/<user>` (`0755`, `PRIVATE`); 5 failed logins -> 5 min lockout; token TTL 30 min; logout/disconnect immediately invalidates token & aborts `.part`. **Perm (`FR-6`):** `fsp_can_access` follows exact steps 0–7; `PRIVATE` + `0666` denies non-owner (`403`); never confuse `FSP_ACCESS_*` (`R=1,W=2,S=4`) with Linux octal (`r=4,w=2,s=1`). **VFS/Transfer:** upload never overwrites (`409`); delete allows files/empty dirs only; rename stays in same parent; `DIR_LIST` hides `.part`/symlinks; `SEARCH_QUERY` caps `<= 100`. **GUI M4:** Sans-IO state handles success, business error vs `401`, and ignores stale `req_id`/`CLIENT_EV_PROGRESS` for `busy` unlock; 100% EN/VI via `fsp_i18n` (`NFR-F2`, `NFR-F3`). | CRIT |
| **A4** | **SRS MoSCoW Scope Discipline** | Zero scope creep into NFR Tier 3 / out-of-SRS items (TLS, Resume, ThreadPool/epoll, regex search, web client, drag-and-drop) while MUST requirements remain incomplete. | MED |

---

## Group B — Persistence, Storage & Metadata Consistency ("Database" Layer)

*(This project persists state in atomic JSON-lines files `storage/users.json`, `storage/permissions.json`, RAM session table `fsp_session.c`, and POSIX VFS `./storage/server_root`.)*

| ID | Standard | Verification Criteria | Sev |
| :-: | :--- | :--- | :-: |
| **B1** | **Atomic JSON-Lines Persistence (`NFR-A5`)** | `users.json` and `permissions.json` writes go to `<path>.tmp`, verify all `fprintf`/`ferror`/`fflush` errors + `fsync()` before atomic `rename()`, size escape/ACL buffers with full headroom (zero silent truncation), and on error `unlink(.tmp)` + roll back in-memory arrays. | HIGH |
| **B2** | **Atomic File Staging (`.part`, `NFR-A3`)** | Uploads/downloads write only to `<target>.part`. Server commits with `linkat()` (no-clobber) + `unlinkat(.part)`; client commits with `rename()`. Any error, CRC mismatch, logout, or disconnect deletes `.part` (`CHECK_NO_PART_FILES`). | CRIT |
| **B3** | **Disk ↔ Metadata Sync & Rollback** | `mkdir`, `upload`, `register`, `FS_DELETE`, `FS_RENAME` mutate disk and `permissions.json` under `fsp_vfs_lock()`; if step 2 fails, roll back step 1 so no orphan disk entries or phantom permission rows remain. | HIGH |
| **B4** | **Record & Delimiter Integrity** | Reject/escape `\t`, `\n`, control chars in usernames/paths/TSV fields; enforce bounds (`username[64]`, `path[512]`, `FSP_MAX_ACL_ENTRIES=32`); handle empty or malformed DB files cleanly without UB. | HIGH |

---

## Group C — Performance, Memory, Concurrency & Reliability

| ID | Standard | Verification Criteria | Sev |
| :-: | :--- | :--- | :-: |
| **C1** | **O(1) Streaming Memory (`NFR-B1`)** | File transfers stream in fixed **64 KB** (`FSP_DEFAULT_CHUNK_SIZE`) chunks; never buffer whole files in RAM. 500 MB transfer maintains flat RSS. | HIGH |
| **C2** | **Bounded Buffers & DoS Caps (`NFR-B2`)** | Validate `payload_len <= FSP_BUFFER_SIZE` (128 KB) BEFORE `malloc()` or `recv_exact()`. Enforce hard caps on handlers (32), ACLs (32), search results (100), and manifest sizes. | CRIT |
| **C3** | **Concurrency, Reentrancy & Lock Hierarchy (`NFR-C1..C3`)** | All shared state (including `*_destroy()` APIs) guarded by `pthread_mutex_t`. Strict lock order: **`fsp_vfs_lock` -> `g_perm_lock` -> `g_user_lock`** (leaf locks: `g_session_lock`, dispatcher `g_lock`, `server->lock`, `client_net->mu`). **NEVER** hold `fsp_vfs_lock` or DB locks across blocking socket I/O. Forbid non-reentrant libc calls (`strtok`, `localtime`, `ctime`, `rand`) — use `strtok_r`, `localtime_r`, `/dev/urandom`. Cap active client threads & reap expired sessions. M4 GTK widgets touched ONLY via `g_idle_add()` (`NFR-F1`). | CRIT |
| **C4** | **Network Resilience & Shutdown (`NFR-D1..D3`)** | `SO_REUSEADDR` set; `SIGPIPE` ignored (`SIG_IGN`) / `MSG_NOSIGNAL`; both `SO_RCVTIMEO` and `SO_SNDTIMEO` configured (`FSP_SOCKET_TIMEOUT_S = 30s`) to prevent slow-reader/idle stalls; prefer `CLOCK_MONOTONIC` for TTL/lockout timers; `PING`/`PONG` intact; 1 misbehaving/dropped client never affects others; `fsp_server_destroy()` / `client_net_stop()` joins all active threads cleanly. | HIGH |

---

## Group D — Architecture, Code Clarity & Fail-Closed Error Handling

| ID | Standard | Verification Criteria | Sev |
| :-: | :--- | :--- | :-: |
| **D1** | **Single-Exit `goto cleanup` Hygiene** | Zero leaks of `malloc`/`calloc`, `fd`, `FILE*`, `DIR*`, or `pthread_mutex_t` on any branch; no early `return` holding a lock or open resource (`CHECK_NO_FD_LEAK`). | HIGH |
| **D2** | **Fail-Closed Socket & Framing I/O** | Use `send_exact()` / `recv_exact()` (`src/common/fsp_socket.c`). Retry ONLY on `errno == EINTR`. On `<= 0`, bad frame, or bad CRC32: close socket, run `dispatcher_run_cleanups()`, destroy session, unlink `.part`. Never swallow errors or substitute dummy defaults. | CRIT |
| **D3** | **Exact FSP Status Mapping** | Map internal errors cleanly to `fsp_status_t` (`400`/`401`/`403`/`404`/`409`/`413`/`500`); never leak host paths, errno internals, or pointer details to wire clients. Check `malloc`/`fopen`/`open`/`snprintf` returns everywhere. | HIGH |
| **D4** | **Sans-IO Seam & Explainable C11** | Pure parsing, permission, path, and GUI state-machine logic stay decoupled from socket/FS/GTK I/O for headless testing. Avoid speculative abstractions or clever tricks that owning members (M1–M4) cannot explain at defense. | MED |
| **D5** | **Strict C11 & POSIX Purity (`NFR-G2..G3`)** | Zero warnings under `-std=c11 -Wall -Wextra -Wpedantic`; matches `.clang-format` (v18.1.3); POSIX `<sys/socket.h>` + `<pthread.h>` only (zero forbidden high-level network libs). | CRIT |

---

## Group E — Security & Access Control

| ID | Standard | Verification Criteria | Sev |
| :-: | :--- | :--- | :-: |
| **E1** | **VFS Sandbox & Symlink TOCTOU Defense (`NFR-E1`)** | All client paths normalized + `realpath()` verified inside `./storage/server_root`; mutations walk parent components with `O_NOFOLLOW` + `*at()` (`openat`, `mkdirat`, `unlinkat`, `linkat`) under `fsp_vfs_lock()`. Reject `..` in manifest `rel_path` (`UC10`). | CRIT |
| **E2** | **Fail-Closed Auth & Zero-Leak Authz (`NFR-E2`)** | Every protected handler validates explicit token (`401`) and `fsp_can_access()` (`403`) with zero bypass branches. `DIR_LIST`, `SEARCH_QUERY`, `FOLDER_DOWNLOAD_REQ` never leak existence/names of unauthorized files. Re-check session/READ during multi-chunk downloads. | CRIT |
| **E3** | **Credential & Token Security (`NFR-E3..E4`)** | Salted SHA-256 (16B `/dev/urandom` salt), constant-time comparison for BOTH password hashes AND session tokens, CSPRNG session tokens (`/dev/urandom`), brute-force lockout (5 fails / 5 min) with expired-entry eviction (no table exhaustion), password buffers sized for max length + NUL (`129B` for 128 chars), never store or log plaintext passwords. | CRIT |
| **E4** | **Bounds, Truncation & Integer Safety** | Check `snprintf` return (`< 0 || (size_t)n >= cap`); guard `uint64_t`/`size_t` arithmetic against wraparound; verify `chunk_index < total_chunks`, `chunk_size <= 65536`, and `payload_len == FSP_CHUNK_HEADER_SIZE + chunk_size`. | CRIT |

---

## Group F — Adversarial, Stress & Boundary/Fuzz Testing

*(Calibrated to `NFR-G4`: deterministic in-repo CTest negative/boundary/stress tests — no heavy external fuzzing engines or artificial line-coverage quotas.)*

| ID | Standard | Verification Criteria | Sev |
| :-: | :--- | :--- | :-: |
| **F1** | **6 Mandatory Probes Coverage** | Relevant probes covered for the module: Probe 1 (sticky/split TCP), Probe 2 (token `401`), Probe 3 (`can_access` 0–7 + `PRIVATE` `0666`), Probe 4 (1-bit CRC flip + `.part` delete), Probe 5 (path traversal + symlink), Probe 6 (`>= 5` concurrent clients). | HIGH |
| **F2** | **Anti-Illusion & Traceability** | Zero tautologies (`assert(1)`, always-true mocks, duplicated prod logic); real functions on real buffers/sockets/`mkdtemp`; every `test_*()` carries `/* @covers: UCxx, FR-x.y, NFR-xx */`; `CHECK_NO_FD_LEAK` & `CHECK_NO_PART_FILES` used. | HIGH |
| **F3** | **Deterministic Stress & Concurrency Tests** | `>= 5` `pthread` clients (with `admin_seed` id=1, `pthread_barrier_t`, `SIGPIPE` ignored) contending on auth, duplicate upload target (`409`), rename/delete vs active upload (`409` busy), abrupt disconnect bursts, and 500 MB O(1)-RSS streaming (`--large`). | HIGH |
| **F4** | **Deterministic Boundary & Malformed-Input Fuzzing** | Feed truncated headers, bad magic/type, `payload_len = 0xFFFFFFFF` / `128 KB + 1`, non-NUL `event[32]`, `\u0000`/control chars in JSON, path lengths `511`/`512`/`1024`, empty args, `\t`/`\n`/`..` in names, out-of-order/duplicate/oversized chunks -> fail-closed with 0 crash/UB. | HIGH |
| **F5** | **Sanitizer Cleanliness (`NFR-G1`, `NFR-C3`)** | 100% `ctest` PASS across `Release`, `Debug (-fsanitize=address,undefined -fno-sanitize-recover=all)`, and `TSan (-fsanitize=thread)`. | CRIT |
