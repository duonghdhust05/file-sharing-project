# ADR-0002: Multi-User Session Cap (PA1), Token Binding & Storage Split-Brain Lock

- **Date:** 2026-12-18
- **Status:** accepted
- **Module(s):** M1 | M2 | M3 | M4
- **SRS/SDD Ref:** [SRS.md](../pdf-document/SRS.md) v3.2 (`FR-1`, `FR-6`, `NFR-A5`, `NFR-C2`, `NFR-D4`, `NFR-E1`, `NFR-E2`), [ADR-0001](0001-nfr-d4-resilience-auto-reconnect-failover.md), [FSPProtocol.h](../../include/common/FSPProtocol.h)

## Context
During live multi-user demo walkthroughs (multiple GUI/CLI windows, same-account concurrent logins, NTFS/WSL2 filesystem, Active-Standby failover), five hardening gaps were identified:
1. A single user could open unlimited sessions until exhausting `FSP_MAX_CLIENTS = 64`.
2. `AUTH_LOGOUT`, `PERM_GET`, and `PERM_SET` fell back to `ctx->token` and lacked strict per-socket `ctx->token` binding (unlike VFS/Transfer/Search).
3. Case-sensitive username registration allowed `"an"` and `"An"` to collide on case-insensitive NTFS/WSL2 `/home/` directories, and `PERM_*` did not normalize relative/traversal virtual paths.
4. `handle_perm_set` performed unlocked pre-reads and multiple disk writes (TOCTOU lost update), `fsp_perm_set_recursive` skipped per-descendant `SHARE` checks and mishandled `"/"`, and ACL overflow returned `500` instead of `413`.
5. Running two `fsp_server` processes against the same `storage/` concurrently risked JSON-lines split-brain.

## Decision
Without modifying `include/common/FSPProtocol.h` or adding external dependencies:
1. **PA1 Per-User Session Cap (`FSP_MAX_SESSIONS_PER_USER = 8u`):** Enforce per-user cap in [fsp_session.c](../../src/server/fsp_session.c) after reaping expired TTL slots; return `409 Conflict` (`FSP_SESSION_ERR_LIMIT`) with EN/VI localization in [fsp_i18n.c](../../src/client_api/fsp_i18n.c), while allowing same-socket same-user re-login to replace its own slot.
2. **Strict `ctx->token` Binding (Probe 2):** Require explicit `"token"` matching `ctx->token` in `AUTH_LOGOUT`, `PERM_GET`, and `PERM_SET` via `auth_validate_session()` in [fsp_auth_handler.c](../../src/server/fsp_auth_handler.c).
3. **Case-Insensitive Registration & Virtual Path Normalization:** Reject ASCII case-insensitive duplicate usernames (`409`) in [fsp_user.c](../../src/server/fsp_user.c) while keeping login exact-match; share `fsp_vfs_normalize_virtual()` ([fsp_vfs.c](../../src/server/fsp_vfs.c)) across VFS and `PERM_*`.
4. **Atomic `fsp_perm_update()` & Recursive `SHARE` Guard:** Execute grant/revoke/chmod/level/recursive in one `g_perm_lock` critical section and one atomic `save_db_locked()` with full rollback ([fsp_perm.c](../../src/server/fsp_perm.c)), guard every descendant with `allowed_locked(..., FSP_ACCESS_SHARE)`, return `413` on 33rd ACL entry, and reject invalid octal mode fail-closed in [fsp_client_api.c](../../src/client_api/fsp_client_api.c).
5. **POSIX Storage Lockfile:** Acquire non-blocking `fcntl(F_SETLK, F_WRLCK)` on `storage/.fsp_server.lock` in [fsp_server.c](../../src/server/fsp_server.c) / [server_main.c](../../src/server/server_main.c) to block accidental Active-Active split-brain while allowing immediate OS-level release on crash/kill for Cold-Standby failover (`NFR-D4`).

## Alternatives Considered
- **PA2 (Single Session / Kick-Oldest):** Rejected because kicking an active tab breaks legitimate multi-window workflows (GUI + CLI) and breaks `test_concurrency.c` (which runs 7 concurrent sessions for one owner).
- **PA3 (Single Session / Reject-New):** Rejected because an orphaned/reconnecting client would block login until timeout expires.
- **BSD `flock()`:** Rejected in favor of strict POSIX `fcntl(F_SETLK)` so `-std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic` builds cleanly with zero extensions.

## Consequences
- **Positive:** Preserves multi-tab FileZilla-like UX and all existing concurrency tests, closes cross-socket token misuse, prevents NTFS home collision, eliminates permission lost-updates/recursive privilege escalation, and blocks split-brain daemon launches.
- **Negative / Risks:** A user with > 8 simultaneous windows must sign out of one (`409`); documented in EN/VI UI error messages. Verified under Release (+ GTK 3), ASan+UBSan, and TSan (16/16 CTest PASS).
