#ifndef FSP_VFS_H
#define FSP_VFS_H

#include <stdbool.h>
#include <stddef.h>

#include "common/Config.h"
#include "common/FSPProtocol.h"

/* Resolve a virtual path inside FSP_DEFAULT_SERVER_STORAGE (SDD 6.1).
 * cwd must be absolute; input may be absolute or relative. Both are NUL-terminated
 * strings shorter than FSP_PATH_MAX. Empty input is rejected.
 * must_exist=false permits a missing final entry, but its parent must exist.
 * Existing symlinks are resolved and checked, including the final entry.
 * Output buffers must be distinct from each other and from the input strings.
 * On success: 200, normalized virtual path and canonical absolute disk path.
 * On failure: 400 (arguments/length), 403 (escape/access/symlink loop),
 * 404 (missing path/non-directory parent), or 500 (server filesystem error).
 * Outputs are cleared on failure; cwd is never modified. No heap ownership.
 * This checks paths, not user permissions. Callers must authorize separately.
 * A later filesystem operation must also guard against symlink replacement
 * between resolution and use; this function does not open or lock the target.
 */
fsp_status_t vfs_resolve(const char* cwd, const char* input, bool must_exist, char* out_vpath,
                         size_t vpath_size, char* out_realpath, size_t realpath_size);

#endif /* FSP_VFS_H */
