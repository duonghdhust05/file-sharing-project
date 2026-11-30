#ifndef FSP_TRANSFER_H
#define FSP_TRANSFER_H

#include <stdbool.h>

#include "server/fsp_dispatcher.h"

/* Register upload begin/chunk/finish, download, and disconnect cleanup before
 * accepting clients. Return 0 on success, -1 on registration failure. One active
 * upload per connection. FILE_CHUNK has no per-chunk acknowledgement (SDD 3.4).
 * Header numbers are big-endian; transfer_id is zero-padded ASCII hex. */
int fsp_transfer_register_handlers(void);

/* Cancel a connection's upload: close file, unlink .part, release reservation.
 * Also called on logout/re-login. Returns -1 if cleanup hits a filesystem error.
 * Never call while holding the VFS lock. */
int fsp_transfer_abort(client_ctx_t* ctx);

/* True if path is an active upload's target or an ancestor. Caller MUST hold
 * the shared VFS lock. Used to refuse conflicting VFS mutations with 409. */
bool fsp_transfer_path_busy(const char* path);

#endif /* FSP_TRANSFER_H */
