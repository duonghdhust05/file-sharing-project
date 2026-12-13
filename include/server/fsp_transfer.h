#ifndef FSP_TRANSFER_H
#define FSP_TRANSFER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "server/fsp_dispatcher.h"

/* Register upload begin/chunk/finish, download, and disconnect cleanup before
 * accepting clients. Return 0 on success, -1 on registration failure. One active
 * upload per connection. FILE_CHUNK has no per-chunk acknowledgement (SDD 3.4).
 * Header numbers are big-endian; transfer_id is zero-padded ASCII hex. */
int fsp_transfer_register_handlers(void);

#define FSP_MANIFEST_MAX_ENTRIES 1024u

typedef struct {
    bool is_dir;
    char path[FSP_PATH_MAX]; /* canonical relative path, no . or .. components */
    uint64_t size;
} fsp_server_manifest_entry_t;

/* Sans-I/O: parse d\trel/path or f\trel/path\tsize lines. Parents must precede
 * children, paths must be unique. Returns an FSP status; out_count=0 on error.
 * Empty text represents an empty folder. Buffers remain owned by the caller. */
fsp_status_t manifest_parse(const char* text, fsp_server_manifest_entry_t* entries, size_t capacity,
                            size_t* out_count);

/* Server filesystem operations, internally serialized with the shared VFS lock.
 * apply creates a NEW destination and its directories, never placeholder files.
 * On phase-one failure it rolls back the directories/metadata it created.
 * build emits parent-first TSV for readable items, skipping symlinks and .part.
 * A denied directory counts as one skipped subtree and is never traversed.
 * Oversized manifests return 413; no partial response is published.
 * Bulk folder transfer is two-phase; per-file CRC/cleanup use the file handlers.
 */
fsp_status_t manifest_apply(uint32_t user_id, const char* cwd, const char* destination,
                            const fsp_server_manifest_entry_t* entries, size_t count,
                            size_t* out_dirs);
fsp_status_t manifest_build(uint32_t user_id, const char* cwd, const char* source, char* lines,
                            size_t capacity, size_t* out_count, size_t* out_skipped);

/* Cancel a connection's upload: close file, unlink .part, release reservation.
 * Also called on logout/re-login. Returns -1 if cleanup hits a filesystem error.
 * Never call while holding the VFS lock. */
int fsp_transfer_abort(client_ctx_t* ctx);

/* True if path is an active upload's target or an ancestor. Caller MUST hold
 * the shared VFS lock. Used to refuse conflicting VFS mutations with 409. */
bool fsp_transfer_path_busy(const char* path);

#endif /* FSP_TRANSFER_H */
