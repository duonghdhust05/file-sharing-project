#ifndef FSP_VFS_H
#define FSP_VFS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

/* Pure virtual-path normalization against cwd without touching disk.
 * Resolves relative paths, strips trailing slashes, collapses '.' and '//'.
 * Rejects empty/control/overflow with 400 and '..' escaping '/' with 403. */
fsp_status_t fsp_vfs_normalize_virtual(const char* cwd, const char* input,
                                       char out_vpath[FSP_PATH_MAX]);

/* Register DIR_PWD/CHANGE/LIST/MKDIR and FS_DELETE/RENAME before accepting clients.
 * Returns 0 on success, -1 on registration failure (do not start the server).
 * Requests require an explicit valid token. Symlinks are not followed by these
 * handlers; cwd is stored in both the session and client context. Disconnect
 * cleanup invalidates the connection's session token.
 */
int fsp_vfs_register_handlers(void);

/* Auth integration (SDD 5.1): ensure the user's real home directory and default
 * metadata exist. Existing permissions are preserved. Returns an FSP status.
 * user_id must identify a real user; out_home must have FSP_PATH_MAX bytes. */
fsp_status_t fsp_vfs_prepare_home(uint32_t user_id, char out_home[FSP_PATH_MAX]);

/* Group Workspace integration (FR-6.7): if user belongs to a shared group
 * (group_id != user_id or >= 2 members share group_id), ensure /groups and
 * /groups/group_<gid> (owner=Admin, group_id=gid, 0770, SHARED) exist and
 * write its virtual path to out_group. For solo users, out_group is set to ""
 * and FSP_STATUS_OK is returned. */
fsp_status_t fsp_vfs_prepare_group_workspace(uint32_t user_id, char out_group[FSP_PATH_MAX]);

/* Shared M3 filesystem critical section: VFS -> permission DB -> user DB.
 * Do not hold while waiting for socket I/O. */
void fsp_vfs_lock(void);
void fsp_vfs_unlock(void);

/* Open parent of an already normalized absolute virtual path, walking each
 * component with O_NOFOLLOW. Caller owns the returned fd; -1 sets errno.
 * leaf needs FSP_PATH_MAX bytes. Call while holding the VFS lock. */
int fsp_vfs_open_parent(const char* vpath, char leaf[FSP_PATH_MAX]);

#endif /* FSP_VFS_H */
