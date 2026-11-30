# C11 FSP Adversarial Probes & 4-Layer Test Architecture

Reference aligned with `AGENTS.md` §3 and `docs/TDD/README.md`.

## 1. The 6 Mandatory Probes

| Probe | Focus | Adversarial Scenario | Passing Criteria | Owner |
| :---: | :--- | :--- | :--- | :---: |
| **PROBE-1** | **Sticky / Split Packets** | 2 frames packed in 1 buffer; 1 frame split across partial `recv()` reads | `fsp_parse_frames` / `fsp_recv_frame` reconstructs exact 42B header + payload + CRC32 (`tests/test_packet.c`) | M1 |
| **PROBE-2** | **Session & Token Isolation** | Missing token, forged token, logged-out token | Server rejects fail-closed with `401` (`FSP_STATUS_UNAUTHORIZED`) | M2 |
| **PROBE-3** | **Linux Perm + Sharing Level** | Cover all steps 0–7 of `fsp_can_access`; `PRIVATE` file with mode `0666` accessed by non-owner | `fsp_can_access()` returns `false`; server returns `403` (`FSP_STATUS_FORBIDDEN`) | M2 |
| **PROBE-4** | **Corrupted Chunk & CRC32** | Flip 1 bit in a 64 KB `FILE_CHUNK` during upload | `chunk_crc` mismatch detected, transfer aborted, `.part` file unlinked (`CHECK_NO_PART_FILES`) | M3 |
| **PROBE-5** | **Path Traversal Sandbox** | `../../../../etc/passwd`, `cd ../../..`, symlink escaping `./storage/server_root` | `vfs_resolve` (`realpath()`) blocks at sandbox boundary and returns `403` | M3 |
| **PROBE-6** | **Concurrency & Memory Safety** | >= 5 concurrent `pthread` clients (register/login/perm/transfer) | 0 leaks/UB under ASan+UBSan (`NFR-G1`), 0 data races under TSan (`NFR-C3`), 0 FD leaks | All |

## 2. 4-Layer C11 Test Architecture

1. **Layer 1 — Pure Unit (Sans-IO):** Binary header pack/unpack, CRC32, JSON parsing, `fsp_can_access()`, and path normalization on in-memory structs/buffers without sockets or disk I/O.
2. **Layer 2 — Component (`socketpair` + `mkdtemp`):** Simulate TCP fragmentation, sticky frames, and mid-transfer disconnects using `socketpair(AF_UNIX, SOCK_STREAM, 0, sv)` and isolated `mkdtemp()` roots; assert `CHECK_NO_PART_FILES`.
3. **Layer 3 — In-Process Loopback (`port = 0`):** Spin up `fsp_server_create(0, ...)` on an ephemeral port and drive real TCP requests through `fsp_client_api` or `pthread` clients.
4. **Layer 4 — Resource & Sanitizer Hygiene:**
   - Wrap tests with `CHECK_NO_FD_LEAK` (`/proc/self/fd`) and `CHECK_NO_PART_FILES` from `tests/test_util.h`.
   - Run full `ctest` under `-fsanitize=address,undefined` and `-fsanitize=thread`.
   - For large file transfers (500 MB, `NFR-B1`), verify constant 64 KB buffer streaming without RSS spikes.
   - **Probe 6 M2 Concurrency Determinism:** Pre-register an `admin_seed` user (`id = 1`) before spawning concurrent non-admin test threads (`id >= 2`), synchronize with `pthread_barrier_t` before cross-user `403` assertions, and ignore `SIGPIPE` (`signal(SIGPIPE, SIG_IGN)`) when testing malformed/abruptly closed connections (`NFR-D1`).
