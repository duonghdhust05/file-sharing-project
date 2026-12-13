---
name: error-handling
description: >-
  C11, POSIX socket, and FSP fail-closed error handling patterns: return codes,
  errno/EINTR, single-exit `goto cleanup`, FSP status mapping
  (400/401/403/404/409/413/500), global mutex order, and `.part` cleanup. Use
  when designing or reviewing C11 error paths.
---

# Skill: C11 & POSIX Fail-Closed Error Handling (FSP)

## 1. Core Principles

1. **Fail-Closed by Default:** Never silently ignore errors or substitute fake fallback values. Unauthenticated requests return `FSP_STATUS_UNAUTHORIZED` (`401`); unauthorized actions return `FSP_STATUS_FORBIDDEN` (`403`).
2. **Single Exit Cleanup (`goto cleanup`):** Every function acquiring heap memory, file descriptors, `FILE*`, or mutexes must release them deterministically on all error paths.
3. **Wire Status vs. Internal Error:** Map internal failures cleanly to `fsp_status_t` in `include/common/FSPProtocol.h` without leaking host paths or internal pointers to the client.
4. **Never Swallow Socket/IO Errors:** `recv()`/`send() <= 0` (except `EINTR` retry) must terminate the connection, release the session, and `unlink()` any in-progress `.part` file.

## 2. Canonical C11 `goto cleanup` Pattern

```c
int fsp_handle_example(int fd, const char *path) {
    int rc = -1;
    FILE *fp = NULL;
    uint8_t *buf = NULL;

    if (fd < 0 || path == NULL) {
        goto cleanup;
    }

    buf = malloc(FSP_DEFAULT_CHUNK_SIZE);
    if (buf == NULL) {
        goto cleanup;
    }

    fp = fopen(path, "rb");
    if (fp == NULL) {
        goto cleanup;
    }

    /* ... perform work ... */
    rc = 0;

cleanup:
    if (fp != NULL) {
        fclose(fp);
    }
    free(buf);
    return rc;
}
```

## 3. POSIX Socket `EINTR` & Short Read/Write Discipline

- Always use `send_exact()` / `recv_exact()` (`include/common/fsp_socket.h`, `src/common/fsp_socket.c`) for framed I/O.
- Retry ONLY when `ret < 0 && errno == EINTR`.
- Treat `ret == 0` (peer closed) and any other `ret < 0` as fatal connection errors: close socket, clean up session state, and remove `.part` files.
- Always validate `header.payload_len` against the protocol limit before allocating or reading payload bytes.

## 4. FSP Status Code Mapping (`include/common/FSPProtocol.h`)

| Condition | Status Code | Constant |
| :--- | :---: | :--- |
| Malformed JSON, missing required field, invalid CRC32/frame | `400` | `FSP_STATUS_BAD_REQUEST` |
| Missing, forged, or logged-out session token | `401` | `FSP_STATUS_UNAUTHORIZED` |
| `fsp_can_access()` false, path traversal / outside sandbox | `403` | `FSP_STATUS_FORBIDDEN` |
| Target file, directory, or user does not exist | `404` | `FSP_STATUS_NOT_FOUND` |
| Duplicate username or existing target conflict | `409` | `FSP_STATUS_CONFLICT` |
| Payload or file exceeds allowed limit | `413` | `FSP_STATUS_PAYLOAD_TOO_LARGE` |
| Unexpected OS/disk/allocation error (`malloc`, `open`, `write`) | `500` | `FSP_STATUS_INTERNAL_SERVER_ERROR` |

## 5. Mutex Safety on Error Paths

- Always pair `pthread_mutex_lock()` with `pthread_mutex_unlock()` on every exit path (never `return` while holding a lock).
- Acquire multiple locks strictly in the verified global order: **`fsp_vfs_lock` -> `g_perm_lock` -> `g_user_lock`** (leaf locks: `g_session_lock`, dispatcher `g_lock`, `server->lock`, `client_net->mu`).
- **NEVER** hold `fsp_vfs_lock()` or DB locks while blocking on socket I/O.
