# C11 FSP Adversarial Probes, 4-Layer Architecture & Edge-Case Matrix

Reference aligned with `AGENTS.md` §3, `docs/TDD/README.md`, and `tdd-refactor/references/fsp-standards-framework.md`.

## 1. The 6 Mandatory Probes

| Probe | Focus | Adversarial Scenario | Passing Criteria | Owner |
| :---: | :--- | :--- | :--- | :---: |
| **PROBE-1** | **Sticky / Split Packets** | 2 frames packed in 1 buffer; 1 frame split across partial `recv()` reads | `fsp_parse_frames` / `fsp_recv_frame` reconstructs exact 42B header + payload + CRC32 (`tests/test_packet.c`) | M1 |
| **PROBE-2** | **Session & Token Isolation** | Missing token, forged token, expired/logged-out token | Server rejects fail-closed with `401` (`FSP_STATUS_UNAUTHORIZED`) | M2 |
| **PROBE-3** | **Linux Perm + Sharing Level** | Cover all steps 0–7 of `fsp_can_access`; `PRIVATE` file with mode `0666` accessed by non-owner | `fsp_can_access()` returns `false`; server returns `403` (`FSP_STATUS_FORBIDDEN`) | M2 |
| **PROBE-4** | **Corrupted Chunk & CRC32** | Flip 1 bit in a 64 KB `FILE_CHUNK` during upload | `chunk_crc` mismatch detected, transfer aborted, `.part` file unlinked (`CHECK_NO_PART_FILES`) | M3 |
| **PROBE-5** | **Path Traversal Sandbox** | `../../../../etc/passwd`, `cd ../../..`, symlink escaping `./storage/server_root`, `..` in manifest `rel_path` | `vfs_resolve` (`realpath()`) + `O_NOFOLLOW` blocks at sandbox boundary and returns `403` | M3 |
| **PROBE-6** | **Concurrency & Memory Safety** | >= 5 concurrent `pthread` clients (register/login/perm/VFS/transfer) | 0 leaks/UB under ASan+UBSan (`NFR-G1`), 0 data races under TSan (`NFR-C3`), 0 FD leaks | All |

## 2. 4-Layer C11 Test Architecture

1. **Layer 1 — Pure Unit (Sans-IO):** Binary header pack/unpack, CRC32, flat JSON/TSV parsing, `fsp_can_access()`, path normalization, and GUI state machines on in-memory structs/buffers without sockets or disk I/O.
2. **Layer 2 — Component (`socketpair` + `mkdtemp`):** Simulate TCP fragmentation, sticky frames, malformed payloads, and mid-transfer disconnects using `socketpair(AF_UNIX, SOCK_STREAM, 0, sv)` and isolated `mkdtemp()` roots; assert `CHECK_NO_PART_FILES`.
3. **Layer 3 — In-Process Loopback (`port = 0`):** Spin up `fsp_server_create(0, ...)` on an ephemeral port and drive real TCP requests through `fsp_client_api`, `client_net`, or `pthread` clients.
4. **Layer 4 — Resource & Sanitizer Hygiene:**
   - Wrap tests with `CHECK_NO_FD_LEAK` (`/proc/self/fd`) and `CHECK_NO_PART_FILES` from `tests/test_util.h`.
   - Run full `ctest` under `-fsanitize=address,undefined` and `-fsanitize=thread`.
   - For large file transfers (500 MB, `NFR-B1`), verify constant 64 KB buffer streaming without RSS spikes (`FSP_M3_Transfer_Large`).
   - **Probe 6 Concurrency Determinism:** Pre-register an `admin_seed` user (`id = 1`) before spawning concurrent non-admin test threads (`id >= 2`), synchronize with `pthread_barrier_t` before cross-user `403` assertions, and ignore `SIGPIPE` (`signal(SIGPIPE, SIG_IGN)`) when testing malformed/abruptly closed connections (`NFR-D1`).

## 3. Edge-Case Harvest, Stress & Deterministic Boundary-Fuzz Matrix

Use this checklist during **Phase 1 RED Edge-Case Harvest** (to catch domain gaps before GREEN) and **Phase 3 Refactor Group F** (to propose deferred RED tests):

| Category | Concrete Adversarial Vectors for FSP C11 | Expected Fail-Closed Outcome |
| :--- | :--- | :--- |
| **State Transitions** | `FILE_CHUNK` before `FILE_UPLOAD_REQ`; `FILE_UPLOAD_FINISH` with missing chunks; duplicate `FILE_UPLOAD_REQ` on same connection; commands after `AUTH_LOGOUT` or re-login; GUI response with stale `req_id` | Reject (`400`/`401`/`409`), clean `.part`, keep state consistent, never unlock wrong `busy` flag |
| **Boundary / Malformed Fuzz (F4)** | Truncated `< 42B` header; bad magic (`!= 0xAA`); invalid `type` (`0`, `8`, `0xFF`); `payload_len = FSP_BUFFER_SIZE + 1` or `0xFFFFFFFF`; non-NUL `event[32]`; `\u0000`/control chars in JSON; empty strings; path lengths `511`/`512`/`1024`; `\t`/`\n` in filenames or usernames | Fail-closed (`-1` / `400` / `413`), 0 heap/stack overflow, 0 UB under ASan+UBSan |
| **Persistence & Rollback** | Rename colliding with existing target (`409`); delete non-empty directory (`409`/`400`); duplicate username (`409`); upload target already exists (`409`); metadata write failure mid-op | No partial disk/metadata desync, no orphan `.tmp` or `.part` files |
| **Concurrency & Stress (F3)** | >= 5 threads racing on same username register; concurrent uploads to same destination (`409` reservation); `FS_RENAME`/`FS_DELETE` while upload active (`409` busy); burst of abrupt client disconnects mid-chunk; 500 MB streaming (`--large`) | Exactly 1 winner / clean `409` losers, 0 data races under TSan, 0 FD leaks, flat RSS |
| **Zero-Leak Authz** | `DIR_LIST`, `SEARCH_QUERY`, `FOLDER_DOWNLOAD_REQ` over directory containing mixed `PRIVATE`/`SHARED`/`PUBLIC` files; recursive `PERM_SET` on `/a` must not mutate sibling `/a-b`; `READ` revoked mid-download | Unauthorized files invisible (0 leaked names/bytes); sibling prefixes untouched; download aborts cleanly |
