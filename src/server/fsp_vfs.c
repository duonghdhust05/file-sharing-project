/* realpath() is an XSI interface, hidden by strict C11 without this macro. */
#define _XOPEN_SOURCE 700

#include "server/fsp_vfs.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/fsp_json.h"
#include "server/fsp_dispatcher.h"
#include "server/fsp_perm.h"
#include "server/fsp_session.h"
#include "server/fsp_transfer.h"
#include "server/fsp_user.h"

static fsp_status_t path_error(int error) {
    switch (error) {
        case ENOENT:
        case ENOTDIR:
            return FSP_STATUS_NOT_FOUND;
        case EACCES:
        case EPERM:
        case ELOOP:
            return FSP_STATUS_FORBIDDEN;
        case ENAMETOOLONG:
            return FSP_STATUS_BAD_REQUEST;
        default:
            return FSP_STATUS_INTERNAL_SERVER_ERROR;
    }
}

/* Require a path-component boundary, not just a string prefix. */
static bool inside_root(const char* root, const char* path) {
    size_t n = strlen(root);
    return strcmp(root, "/") == 0 ||
           (strncmp(root, path, n) == 0 && (path[n] == '\0' || path[n] == '/'));
}

/* Append components without allocation; reject any attempt to pop past '/'. */
static fsp_status_t normalize(const char* input, char path[FSP_PATH_MAX]) {
    size_t used = strlen(path);
    const char* p = input;
    while (*p != '\0') {
        while (*p == '/')
            ++p;
        const char* start = p;
        while (*p != '\0' && *p != '/')
            ++p;
        size_t n = (size_t)(p - start);
        if (n == 0 || (n == 1 && start[0] == '.'))
            continue;
        if (n == 2 && start[0] == '.' && start[1] == '.') {
            if (used == 1)
                return FSP_STATUS_FORBIDDEN;
            while (used > 1 && path[used - 1] != '/')
                --used;
            if (used > 1)
                --used;
            path[used] = '\0';
        } else {
            size_t separator = used > 1 ? 1 : 0;
            if (used + separator + n >= FSP_PATH_MAX)
                return FSP_STATUS_BAD_REQUEST;
            if (separator != 0)
                path[used++] = '/';
            memcpy(path + used, start, n);
            used += n;
            path[used] = '\0';
        }
    }
    return FSP_STATUS_OK;
}

/* VFS -> permission DB -> user DB is the lock order. Never hold this lock while
 * sending a response: a slow client must not block filesystem work for others. */
static pthread_mutex_t vfs_lock = PTHREAD_MUTEX_INITIALIZER;

void fsp_vfs_lock(void) {
    pthread_mutex_lock(&vfs_lock);
}

void fsp_vfs_unlock(void) {
    pthread_mutex_unlock(&vfs_lock);
}

static bool safe_text(const char* text) {
    for (const unsigned char* p = (const unsigned char*)text; *p; ++p)
        if (*p < 32 || *p == 127)
            return false;
    return true;
}

static bool temporary_name(const char* name) {
    size_t n = strlen(name);
    return n >= 5 && strcmp(name + n - 5, ".part") == 0;
}

/* Walk from a trusted root fd, rejecting symlinks at EVERY component. realpath
 * checks the sandbox first; openat/O_NOFOLLOW prevents a replacement symlink
 * being followed between that check and the operation. No process-wide chdir. */
int fsp_vfs_open_parent(const char* vpath, char leaf[FSP_PATH_MAX]) {
    char components[FSP_PATH_MAX];
    memcpy(components, vpath + 1, strlen(vpath));
    char* slash = strrchr(components, '/');
    snprintf(leaf, FSP_PATH_MAX, "%s", slash ? slash + 1 : components);
    if (slash)
        *slash = '\0';
    int fd = open(FSP_DEFAULT_SERVER_STORAGE, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return -1;
    if (slash) {
        char* state = NULL;
        for (char* p = strtok_r(components, "/", &state); p; p = strtok_r(NULL, "/", &state)) {
            int next = openat(fd, p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            int error = errno;
            close(fd);
            if (next < 0) {
                errno = error;
                return -1;
            }
            fd = next;
        }
    }
    return fd;
}

static fsp_status_t fs_error(int error) {
    if (error == EEXIST || error == ENOTEMPTY)
        return FSP_STATUS_CONFLICT;
    return path_error(error);
}

/* Restore metadata if unlinkat fails after a successful permission removal.
 * Calls real M2 APIs, including ACL/group restoration; any failure is surfaced. */
static int restore_meta(const fsp_path_meta_t* meta) {
    if (fsp_perm_register(meta->path, meta->owner_id, meta->perm_bits, meta->sharing_level) !=
        FSP_STATUS_CREATED)
        return -1;
    fsp_path_meta_t current;
    if (fsp_perm_get_meta(meta->path, &current) != 0)
        return -1;
    if (current.group_id != meta->group_id &&
        fsp_perm_chown(meta->path, meta->owner_id, meta->group_id) != FSP_STATUS_OK)
        return -1;
    for (size_t i = 0; i < meta->acl_count; ++i)
        if (fsp_perm_grant(meta->owner_id, meta->path, meta->acl[i].user_id, meta->acl[i].mask) !=
            FSP_STATUS_OK)
            return -1;
    /* All grant() mutations propagate persistence errors directly; confirm final
     * perm_bits match meta before returning success. */
    return fsp_perm_chmod(meta->owner_id, meta->path, meta->perm_bits) == FSP_STATUS_OK ? 0 : -1;
}

/* A single bounded response, per SDD 3.4. No silent truncation or fake count. */
static fsp_status_t list_directory(int fd, const char* vpath, uint32_t user_id, char* lines,
                                   size_t capacity, size_t* count) {
    DIR* dir = fdopendir(fd);
    if (!dir) {
        int error = errno;
        close(fd);
        return fs_error(error);
    }
    fsp_status_t status = FSP_STATUS_OK;
    size_t used = 0;
    *count = 0;
    for (;;) {
        errno = 0;
        struct dirent* entry = readdir(dir);
        if (!entry) {
            if (errno != 0)
                status = fs_error(errno);
            break;
        }
        const char* name = entry->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 || temporary_name(name) ||
            !safe_text(name))
            continue;
        struct stat st;
        if (fstatat(dirfd(dir), name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno == ENOENT)
                continue; /* concurrently removed outside this module */
            status = fs_error(errno);
            break;
        }
        if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))
            continue;
        char child[FSP_PATH_MAX];
        int n = snprintf(child, sizeof(child), "%s%s%s", vpath, strcmp(vpath, "/") == 0 ? "" : "/",
                         name);
        if (n < 0 || (size_t)n >= sizeof(child)) {
            status = FSP_STATUS_BAD_REQUEST;
            break;
        }
        fsp_path_meta_t meta;
        if (!fsp_can_access(user_id, child, FSP_ACCESS_READ) ||
            fsp_perm_get_meta(child, &meta) != 0)
            continue;
        char owner_name[64];
        fsp_user_t owner_rec;
        if (meta.owner_id == FSP_SYSTEM_OWNER_ID) {
            snprintf(owner_name, sizeof(owner_name), "system");
        } else if (fsp_user_find_by_id(meta.owner_id, &owner_rec) == 0 &&
                   safe_text(owner_rec.username) && owner_rec.username[0] != '\0') {
            snprintf(owner_name, sizeof(owner_name), "%s", owner_rec.username);
        } else {
            snprintf(owner_name, sizeof(owner_name), "%u", meta.owner_id);
        }
        n = snprintf(lines + used, capacity - used, "%s\t%c\t%lld\t%lld\t%s\t%04o\t%d\n", name,
                     S_ISDIR(st.st_mode) ? 'd' : 'f', (long long)st.st_size, (long long)st.st_mtime,
                     owner_name, (unsigned)meta.perm_bits, (int)meta.sharing_level);
        if (n < 0 || (size_t)n >= capacity - used) {
            status = FSP_STATUS_PAYLOAD_TOO_LARGE;
            break;
        }
        used += (size_t)n;
        ++*count;
    }
    if (closedir(dir) != 0 && status == FSP_STATUS_OK)
        status = fs_error(errno);
    return status;
}

static const char* status_message(fsp_status_t status) {
    switch (status) {
        case FSP_STATUS_BAD_REQUEST:
            return "Invalid path, name or request";
        case FSP_STATUS_UNAUTHORIZED:
            return "Missing, invalid or expired session token";
        case FSP_STATUS_FORBIDDEN:
            return "Permission denied, reserved path or unsafe symlink";
        case FSP_STATUS_NOT_FOUND:
            return "Path not found or not a directory";
        case FSP_STATUS_CONFLICT:
            return "Destination exists or directory is not empty";
        case FSP_STATUS_PAYLOAD_TOO_LARGE:
            return "Directory listing exceeds the frame size limit";
        default:
            return "Filesystem or permission database operation failed";
    }
}

static bool is_protected_vfs_path(const char* vpath) {
    if (strcmp(vpath, "/") == 0 || strcmp(vpath, "/home") == 0 || strcmp(vpath, "/groups") == 0)
        return true;
    if (strncmp(vpath, "/home/", 6) == 0 && strchr(vpath + 6, '/') == NULL)
        return true;
    if (strncmp(vpath, "/groups/", 8) == 0 && strchr(vpath + 8, '/') == NULL)
        return true;
    return false;
}

static int handle_vfs(client_ctx_t* ctx, const fsp_frame_t* req) {
    char token[65], input[FSP_PATH_MAX], vpath[FSP_PATH_MAX], real[PATH_MAX];
    char leaf[FSP_PATH_MAX], new_name[FSP_PATH_MAX], destination[FSP_PATH_MAX];
    char fields[FSP_PATH_MAX * 6 + 128] = "";
    char* lines = NULL;
    fsp_session_t session;
    fsp_user_t user;
    fsp_json_fields_t jf;
    struct stat st;
    int parent = -1, target = -1;
    fsp_status_t status = FSP_STATUS_UNAUTHORIZED;
    bool pwd = strcmp(req->event, FSP_EV_DIR_PWD) == 0;
    bool change = strcmp(req->event, FSP_EV_DIR_CHANGE) == 0;
    bool list = strcmp(req->event, FSP_EV_DIR_LIST) == 0;
    bool create = strcmp(req->event, FSP_EV_DIR_MKDIR) == 0;
    bool remove = strcmp(req->event, FSP_EV_FS_DELETE) == 0;
    const char* json = (const char*)req->payload;

    /* Missing token is always 401, even on a previously authenticated socket.
     * Packet layer supplies the terminator; reject embedded NUL/extra TSV. */
    if (!json || req->payload_len == 0 || req->payload_len > FSP_BUFFER_SIZE ||
        memchr(json, '\0', req->payload_len) != NULL || strchr(json, '\n') != NULL ||
        fsp_json_get_str(json, "token", token, sizeof(token)) != 0 ||
        fsp_session_validate(token, &session) != 0 ||
        fsp_user_find_by_id(session.user_id, &user) != 0 ||
        (ctx->token[0] && strcmp(ctx->token, token) != 0))
        goto reply;
    snprintf(ctx->token, sizeof(ctx->token), "%s", token);
    ctx->user_id = session.user_id;
    snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", session.cwd);
    status = FSP_STATUS_BAD_REQUEST;
    if (fsp_json_validate(json) != 0)
        goto reply;
    int has_path = fsp_json_has(json, "path");
    if (pwd || (list && has_path == 0)) {
        snprintf(input, sizeof(input), "%s", session.cwd);
    } else if (fsp_json_get_str(json, "path", input, sizeof(input)) != 0) {
        goto reply;
    }
    if (!safe_text(input))
        goto reply;

    pthread_mutex_lock(&vfs_lock);
    status = vfs_resolve(session.cwd, input, !create, vpath, sizeof(vpath), real, sizeof(real));
    if (status != FSP_STATUS_OK)
        goto unlock;
    bool root = strcmp(vpath, "/") == 0;
    if ((!pwd && !change && !list && root) ||
        (!pwd && !change && !list && !create && is_protected_vfs_path(vpath)) ||
        temporary_name(vpath)) {
        status = FSP_STATUS_FORBIDDEN;
        goto unlock;
    }
    parent = fsp_vfs_open_parent(vpath, leaf);
    if (parent < 0) {
        status = fs_error(errno);
        goto unlock;
    }

    if (create) {
        char parent_path[FSP_PATH_MAX];
        snprintf(parent_path, sizeof(parent_path), "%s", vpath);
        char* slash = strrchr(parent_path, '/');
        if (slash == parent_path)
            slash[1] = '\0';
        else
            *slash = '\0';
        if (!fsp_can_access(session.user_id, parent_path, FSP_ACCESS_WRITE)) {
            status = FSP_STATUS_FORBIDDEN;
            goto unlock;
        }
        if (fsp_transfer_path_busy(vpath)) {
            status = FSP_STATUS_CONFLICT;
            goto unlock;
        }
        fsp_path_meta_t existing;
        if (fsp_perm_get_meta(vpath, &existing) == 0) {
            status = FSP_STATUS_CONFLICT;
            goto unlock;
        }
        /* M2's persistence format has a bounded escaped path field. */
        char escaped[FSP_PATH_MAX];
        if (fsp_json_escape(vpath, escaped, sizeof(escaped)) >= sizeof(escaped)) {
            status = FSP_STATUS_BAD_REQUEST;
            goto unlock;
        }
        if (mkdirat(parent, leaf, 0755) != 0) {
            status = fs_error(errno);
            goto unlock;
        }
        status =
            (fsp_status_t)fsp_perm_register_inherit(vpath, session.user_id, FSP_DEFAULT_DIR_PERM);
        if (status != FSP_STATUS_CREATED && unlinkat(parent, leaf, AT_REMOVEDIR) != 0)
            status = FSP_STATUS_INTERNAL_SERVER_ERROR;
        goto unlock;
    }

    if (root) {
        if (fstat(parent, &st) != 0) {
            status = fs_error(errno);
            goto unlock;
        }
    } else if (fstatat(parent, leaf, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        status = fs_error(errno);
        goto unlock;
    }
    if (S_ISLNK(st.st_mode) || (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))) {
        status = FSP_STATUS_FORBIDDEN;
        goto unlock;
    }
    if (!fsp_can_access(session.user_id, vpath,
                        (pwd || change || list) ? FSP_ACCESS_READ : FSP_ACCESS_WRITE)) {
        status = FSP_STATUS_FORBIDDEN;
        goto unlock;
    }
    if (!pwd && !change && !list && fsp_transfer_path_busy(vpath)) {
        status = FSP_STATUS_CONFLICT;
        goto unlock;
    }
    if (pwd || change || list) {
        if (!S_ISDIR(st.st_mode)) {
            status = FSP_STATUS_NOT_FOUND;
            goto unlock;
        }
        target = openat(parent, root ? "." : leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (target < 0) {
            status = fs_error(errno);
            goto unlock;
        }
        fsp_jf_init(&jf, fields, sizeof(fields));
        fsp_jf_str(&jf, "path", vpath);
        if (list) {
            size_t count = 0;
            size_t capacity = FSP_BUFFER_SIZE - sizeof(fields) - 34;
            lines = calloc(capacity, 1);
            if (!lines) {
                status = FSP_STATUS_INTERNAL_SERVER_ERROR;
                goto unlock;
            }
            status = list_directory(target, vpath, session.user_id, lines, capacity, &count);
            target = -1; /* list_directory closes its fd on every path */
            if (status != FSP_STATUS_OK)
                goto unlock;
            fsp_jf_int(&jf, "count", (long long)count);
        } else if (change) {
            if (fsp_session_set_cwd(token, vpath) != 0) {
                status = FSP_STATUS_UNAUTHORIZED;
                goto unlock;
            }
            snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", vpath);
        }
        status = jf.overflow ? FSP_STATUS_INTERNAL_SERVER_ERROR : FSP_STATUS_OK;
    } else if (remove) {
        fsp_path_meta_t backup;
        if (fsp_perm_get_meta(vpath, &backup) != 0) {
            status = FSP_STATUS_FORBIDDEN;
            goto unlock;
        }
        /* Check nonempty directories before touching permission metadata. */
        if (S_ISDIR(st.st_mode)) {
            target = openat(parent, leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (target < 0) {
                status = fs_error(errno);
                goto unlock;
            }
            DIR* dir = fdopendir(target);
            if (!dir) {
                status = fs_error(errno);
                goto unlock;
            }
            target = -1;
            errno = 0;
            struct dirent* entry;
            bool nonempty = false;
            while ((entry = readdir(dir)) != NULL) {
                if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) {
                    nonempty = true;
                    break;
                }
            }
            int error = errno;
            if (closedir(dir) != 0)
                error = errno;
            if (error || nonempty) {
                status = error ? fs_error(error) : FSP_STATUS_CONFLICT;
                goto unlock;
            }
        }
        if (fsp_perm_remove(vpath) != 0) {
            status = FSP_STATUS_INTERNAL_SERVER_ERROR;
            goto unlock;
        }
        if (unlinkat(parent, leaf, S_ISDIR(st.st_mode) ? AT_REMOVEDIR : 0) != 0) {
            int error = errno;
            status =
                restore_meta(&backup) == 0 ? fs_error(error) : FSP_STATUS_INTERNAL_SERVER_ERROR;
            goto unlock;
        }
        status = FSP_STATUS_OK;
    } else {
        status = FSP_STATUS_BAD_REQUEST;
        if (fsp_json_get_str(json, "new_name", new_name, sizeof(new_name)) != 0 || !new_name[0] ||
            !safe_text(new_name) || strchr(new_name, '/') || !strcmp(new_name, ".") ||
            !strcmp(new_name, ".."))
            goto unlock;
        if (temporary_name(new_name)) {
            status = FSP_STATUS_FORBIDDEN;
            goto unlock;
        }
        size_t prefix = (size_t)(strrchr(vpath, '/') - vpath) + 1;
        int n = snprintf(destination, sizeof(destination), "%.*s%s", (int)prefix, vpath, new_name);
        char escaped[FSP_PATH_MAX];
        if (n < 0 || (size_t)n >= sizeof(destination) ||
            fsp_json_escape(destination, escaped, sizeof(escaped)) >= sizeof(escaped))
            goto unlock;
        if (!strcmp(vpath, destination)) {
            status = FSP_STATUS_OK;
            goto unlock;
        }
        if (fsp_transfer_path_busy(destination)) {
            status = FSP_STATUS_CONFLICT;
            goto unlock;
        }
        struct stat existing;
        if (fstatat(parent, new_name, &existing, AT_SYMLINK_NOFOLLOW) == 0) {
            status = FSP_STATUS_CONFLICT;
            goto unlock;
        }
        if (errno != ENOENT) {
            status = fs_error(errno);
            goto unlock;
        }
        /* Rename metadata first: a DB save failure leaves disk data untouched. */
        status = (fsp_status_t)fsp_perm_rename(session.user_id, vpath, destination);
        if (status != FSP_STATUS_OK)
            goto unlock;
        if (renameat(parent, leaf, parent, new_name) != 0) {
            int error = errno;
            status = fsp_perm_rename(session.user_id, destination, vpath) == FSP_STATUS_OK
                         ? fs_error(error)
                         : FSP_STATUS_INTERNAL_SERVER_ERROR;
        }
    }

unlock:
    if (target >= 0)
        close(target);
    if (parent >= 0)
        close(parent);
    pthread_mutex_unlock(&vfs_lock);
reply:;
    int rc;
    if (status == FSP_STATUS_OK || status == FSP_STATUS_CREATED)
        rc = fsp_send_response(ctx->fd, req->event, status, fields[0] ? fields : NULL, lines);
    else
        rc = fsp_send_error(ctx->fd, req->event, status, status_message(status));
    free(lines);
    return rc;
}

static void parent_vpath_of(const char* vpath, char out_parent[FSP_PATH_MAX]) {
    snprintf(out_parent, FSP_PATH_MAX, "%s", vpath);
    char* slash = strrchr(out_parent, '/');
    if (slash == out_parent)
        slash[1] = '\0';
    else if (slash)
        *slash = '\0';
}

static bool is_same_or_descendant_vpath(const char* parent, const char* candidate) {
    if (strcmp(parent, candidate) == 0)
        return true;
    size_t plen = strlen(parent);
    return strncmp(candidate, parent, plen) == 0 && candidate[plen] == '/';
}

static fsp_status_t validate_vfs_session(client_ctx_t* ctx, const fsp_frame_t* req,
                                         const char** out_json, char token[65],
                                         fsp_session_t* out_session) {
    if (!req->payload || req->payload_len == 0)
        return FSP_STATUS_BAD_REQUEST;
    const char* json = (const char*)req->payload;
    if (fsp_json_validate(json) != 0)
        return FSP_STATUS_BAD_REQUEST;
    if (fsp_json_get_str(json, "token", token, 65) != 0 || token[0] == '\0')
        return FSP_STATUS_UNAUTHORIZED;
    if (ctx->token[0] != '\0' && strcmp(ctx->token, token) != 0)
        return FSP_STATUS_UNAUTHORIZED;
    fsp_user_t user;
    if (fsp_session_validate(token, out_session) != 0 ||
        fsp_user_find_by_id(out_session->user_id, &user) != 0)
        return FSP_STATUS_UNAUTHORIZED;
    *out_json = json;
    return FSP_STATUS_OK;
}

typedef enum {
    VFS_CONFLICT_FAIL = 0,
    VFS_CONFLICT_OVERWRITE = 1,
    VFS_CONFLICT_RENAME = 2
} vfs_conflict_t;

static fsp_status_t parse_conflict_mode(const char* json, vfs_conflict_t* out) {
    *out = VFS_CONFLICT_FAIL;
    int has = fsp_json_has(json, "conflict");
    if (has < 0)
        return FSP_STATUS_BAD_REQUEST;
    if (has == 0)
        return FSP_STATUS_OK;
    char mode[32] = {0};
    if (fsp_json_get_str(json, "conflict", mode, sizeof(mode)) != 0)
        return FSP_STATUS_BAD_REQUEST;
    if (strcmp(mode, "fail") == 0) {
        *out = VFS_CONFLICT_FAIL;
        return FSP_STATUS_OK;
    }
    if (strcmp(mode, "overwrite") == 0) {
        *out = VFS_CONFLICT_OVERWRITE;
        return FSP_STATUS_OK;
    }
    if (strcmp(mode, "rename") == 0) {
        *out = VFS_CONFLICT_RENAME;
        return FSP_STATUS_OK;
    }
    return FSP_STATUS_BAD_REQUEST;
}

static fsp_status_t pick_unique_dest(int dst_parent, const char* dst_parent_vpath,
                                     const char* base_leaf, bool is_dir,
                                     char out_leaf[FSP_PATH_MAX], char out_vpath[FSP_PATH_MAX]) {
    const char* dot = NULL;
    if (!is_dir) {
        dot = strrchr(base_leaf, '.');
        if (dot == base_leaf)
            dot = NULL; /* dotfile such as .env has no extension */
    }
    size_t stem_len = dot ? (size_t)(dot - base_leaf) : strlen(base_leaf);
    const char* ext = dot ? dot : "";
    bool root_parent = (strcmp(dst_parent_vpath, "/") == 0);

    for (int n = 1; n <= 999; ++n) {
        char cand_leaf[FSP_PATH_MAX], cand_vpath[FSP_PATH_MAX], esc[FSP_PATH_MAX];
        int nl =
            snprintf(cand_leaf, sizeof(cand_leaf), "%.*s (%d)%s", (int)stem_len, base_leaf, n, ext);
        if (nl <= 0 || (size_t)nl >= sizeof(cand_leaf) || temporary_name(cand_leaf))
            return FSP_STATUS_BAD_REQUEST;
        int nv = snprintf(cand_vpath, sizeof(cand_vpath), "%s/%s",
                          root_parent ? "" : dst_parent_vpath, cand_leaf);
        if (nv <= 0 || (size_t)nv >= sizeof(cand_vpath))
            return FSP_STATUS_BAD_REQUEST;
        if (fsp_json_escape(cand_vpath, esc, sizeof(esc)) >= sizeof(esc))
            return FSP_STATUS_BAD_REQUEST;
        if (fsp_transfer_path_busy(cand_vpath))
            continue;
        fsp_path_meta_t meta;
        if (fsp_perm_get_meta(cand_vpath, &meta) == 0)
            continue;
        struct stat st;
        if (fstatat(dst_parent, cand_leaf, &st, AT_SYMLINK_NOFOLLOW) == 0)
            continue;
        if (errno != ENOENT)
            return fs_error(errno);
        memcpy(out_leaf, cand_leaf, (size_t)nl + 1);
        memcpy(out_vpath, cand_vpath, (size_t)nv + 1);
        return FSP_STATUS_OK;
    }
    return FSP_STATUS_CONFLICT;
}

static fsp_status_t check_overwrite_dir_tree(uint32_t user_id, int parent_fd, const char* leaf,
                                             const char* vpath, size_t depth) {
    if (depth >= 64)
        return FSP_STATUS_PAYLOAD_TOO_LARGE;
    if (is_protected_vfs_path(vpath) || !fsp_can_access(user_id, vpath, FSP_ACCESS_WRITE))
        return FSP_STATUS_FORBIDDEN;
    if (fsp_transfer_path_busy(vpath))
        return FSP_STATUS_CONFLICT;

    int dfd = openat(parent_fd, leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0)
        return fs_error(errno);
    DIR* dir = fdopendir(dfd);
    if (!dir) {
        int err = errno;
        close(dfd);
        return fs_error(err);
    }

    fsp_status_t st = FSP_STATUS_OK;
    for (;;) {
        errno = 0;
        struct dirent* entry = readdir(dir);
        if (!entry) {
            if (errno != 0)
                st = fs_error(errno);
            break;
        }
        const char* name = entry->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
            continue;
        struct stat est;
        if (fstatat(dirfd(dir), name, &est, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno == ENOENT)
                continue;
            st = fs_error(errno);
            break;
        }
        if (S_ISLNK(est.st_mode) || (!S_ISDIR(est.st_mode) && !S_ISREG(est.st_mode))) {
            st = FSP_STATUS_FORBIDDEN;
            break;
        }
        if (temporary_name(name)) {
            st = FSP_STATUS_CONFLICT;
            break;
        }
        char child_vpath[FSP_PATH_MAX];
        int nc = snprintf(child_vpath, sizeof(child_vpath), "%s/%s", vpath, name);
        if (nc <= 0 || (size_t)nc >= sizeof(child_vpath)) {
            st = FSP_STATUS_BAD_REQUEST;
            break;
        }
        if (S_ISDIR(est.st_mode)) {
            st = check_overwrite_dir_tree(user_id, dirfd(dir), name, child_vpath, depth + 1);
            if (st != FSP_STATUS_OK)
                break;
        } else {
            if (!fsp_can_access(user_id, child_vpath, FSP_ACCESS_WRITE)) {
                st = FSP_STATUS_FORBIDDEN;
                break;
            }
            if (fsp_transfer_path_busy(child_vpath)) {
                st = FSP_STATUS_CONFLICT;
                break;
            }
        }
    }
    closedir(dir);
    return st;
}

static void rm_dir_recursive_at(int parent_fd, const char* leaf, size_t depth) {
    if (depth >= 64)
        return;
    int dfd = openat(parent_fd, leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0)
        return;
    DIR* dir = fdopendir(dfd);
    if (!dir) {
        close(dfd);
        return;
    }
    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        const char* name = entry->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
            continue;
        struct stat est;
        if (fstatat(dirfd(dir), name, &est, AT_SYMLINK_NOFOLLOW) != 0)
            continue;
        if (S_ISDIR(est.st_mode)) {
            rm_dir_recursive_at(dirfd(dir), name, depth + 1);
        } else {
            (void)unlinkat(dirfd(dir), name, 0);
        }
    }
    closedir(dir);
    (void)unlinkat(parent_fd, leaf, AT_REMOVEDIR);
}

static int handle_fs_move(client_ctx_t* ctx, const fsp_frame_t* req) {
    const char* json = NULL;
    char token[65] = {0};
    fsp_session_t session;
    fsp_status_t status = validate_vfs_session(ctx, req, &json, token, &session);
    if (status != FSP_STATUS_OK)
        return fsp_send_error(ctx->fd, req->event, status, status_message(status));

    char src_in[FSP_PATH_MAX] = {0}, dst_in[FSP_PATH_MAX] = {0};
    vfs_conflict_t conflict = VFS_CONFLICT_FAIL;
    if (fsp_json_get_str(json, "path", src_in, sizeof(src_in)) != 0 ||
        fsp_json_get_str(json, "dest_path", dst_in, sizeof(dst_in)) != 0 || !safe_text(src_in) ||
        !safe_text(dst_in) || parse_conflict_mode(json, &conflict) != FSP_STATUS_OK)
        return fsp_send_error(ctx->fd, req->event, FSP_STATUS_BAD_REQUEST,
                              status_message(FSP_STATUS_BAD_REQUEST));

    char src_vpath[FSP_PATH_MAX], dst_vpath[FSP_PATH_MAX], dst_parent_vpath[FSP_PATH_MAX];
    char src_real[PATH_MAX], dst_real[PATH_MAX];
    char src_leaf[FSP_PATH_MAX], dst_leaf[FSP_PATH_MAX];
    char bak_leaf[FSP_PATH_MAX] = "", bak_vpath[FSP_PATH_MAX] = "";
    char fields[FSP_PATH_MAX * 6 + 64] = "";
    int src_parent = -1, dst_parent = -1;
    bool staged_disk_bak = false, staged_perm_bak = false;

    pthread_mutex_lock(&vfs_lock);
    status = vfs_resolve(session.cwd, src_in, true, src_vpath, sizeof(src_vpath), src_real,
                         sizeof(src_real));
    if (status != FSP_STATUS_OK)
        goto unlock;
    if (is_protected_vfs_path(src_vpath) || temporary_name(src_vpath)) {
        status = FSP_STATUS_FORBIDDEN;
        goto unlock;
    }
    status = vfs_resolve(session.cwd, dst_in, false, dst_vpath, sizeof(dst_vpath), dst_real,
                         sizeof(dst_real));
    if (status != FSP_STATUS_OK)
        goto unlock;
    if (is_protected_vfs_path(dst_vpath) || temporary_name(dst_vpath)) {
        status = FSP_STATUS_FORBIDDEN;
        goto unlock;
    }
    char escaped[FSP_PATH_MAX];
    if (fsp_json_escape(dst_vpath, escaped, sizeof(escaped)) >= sizeof(escaped)) {
        status = FSP_STATUS_BAD_REQUEST;
        goto unlock;
    }
    if (strcmp(src_vpath, dst_vpath) == 0) {
        status = FSP_STATUS_OK;
        goto format_ok;
    }
    if (is_same_or_descendant_vpath(src_vpath, dst_vpath)) {
        status = FSP_STATUS_BAD_REQUEST;
        goto unlock;
    }
    parent_vpath_of(dst_vpath, dst_parent_vpath);
    if (!fsp_can_access(session.user_id, src_vpath, FSP_ACCESS_WRITE) ||
        !fsp_can_access(session.user_id, dst_parent_vpath, FSP_ACCESS_WRITE)) {
        status = FSP_STATUS_FORBIDDEN;
        goto unlock;
    }
    if (fsp_transfer_path_busy(src_vpath) || fsp_transfer_path_busy(dst_vpath)) {
        status = FSP_STATUS_CONFLICT;
        goto unlock;
    }
    src_parent = fsp_vfs_open_parent(src_vpath, src_leaf);
    if (src_parent < 0) {
        status = fs_error(errno);
        goto unlock;
    }
    dst_parent = fsp_vfs_open_parent(dst_vpath, dst_leaf);
    if (dst_parent < 0) {
        status = fs_error(errno);
        goto unlock;
    }
    struct stat st;
    if (fstatat(src_parent, src_leaf, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        status = fs_error(errno);
        goto unlock;
    }
    if (S_ISLNK(st.st_mode) || (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))) {
        status = FSP_STATUS_FORBIDDEN;
        goto unlock;
    }

    struct stat existing;
    bool disk_exists = (fstatat(dst_parent, dst_leaf, &existing, AT_SYMLINK_NOFOLLOW) == 0);
    if (!disk_exists && errno != ENOENT) {
        status = fs_error(errno);
        goto unlock;
    }
    fsp_path_meta_t existing_meta;
    bool perm_exists = (fsp_perm_get_meta(dst_vpath, &existing_meta) == 0);

    if (disk_exists || perm_exists) {
        if (conflict == VFS_CONFLICT_FAIL) {
            status = FSP_STATUS_CONFLICT;
            goto unlock;
        }
        if (conflict == VFS_CONFLICT_RENAME) {
            status = pick_unique_dest(dst_parent, dst_parent_vpath, dst_leaf, S_ISDIR(st.st_mode),
                                      dst_leaf, dst_vpath);
            if (status != FSP_STATUS_OK)
                goto unlock;
        } else {
            /* VFS_CONFLICT_OVERWRITE */
            if (disk_exists && (S_ISLNK(existing.st_mode) ||
                                (!S_ISDIR(existing.st_mode) && !S_ISREG(existing.st_mode)))) {
                status = FSP_STATUS_FORBIDDEN;
                goto unlock;
            }
            if (disk_exists && (S_ISDIR(st.st_mode) != S_ISDIR(existing.st_mode))) {
                status = FSP_STATUS_CONFLICT;
                goto unlock;
            }
            if (!fsp_can_access(session.user_id, dst_vpath, FSP_ACCESS_WRITE)) {
                status = FSP_STATUS_FORBIDDEN;
                goto unlock;
            }
            if (disk_exists && S_ISDIR(existing.st_mode)) {
                status =
                    check_overwrite_dir_tree(session.user_id, dst_parent, dst_leaf, dst_vpath, 0);
                if (status != FSP_STATUS_OK)
                    goto unlock;
            }
            int bl = snprintf(bak_leaf, sizeof(bak_leaf), "%s.fsp_bak.part", dst_leaf);
            int bv = snprintf(bak_vpath, sizeof(bak_vpath), "%s.fsp_bak.part", dst_vpath);
            if (bl <= 0 || (size_t)bl >= sizeof(bak_leaf) || bv <= 0 ||
                (size_t)bv >= sizeof(bak_vpath) ||
                fsp_json_escape(bak_vpath, escaped, sizeof(escaped)) >= sizeof(escaped)) {
                status = FSP_STATUS_BAD_REQUEST;
                goto unlock;
            }
            if (disk_exists && S_ISDIR(existing.st_mode)) {
                if (renameat(dst_parent, dst_leaf, dst_parent, bak_leaf) != 0) {
                    status = fs_error(errno);
                    goto unlock;
                }
                staged_disk_bak = true;
            }
            if (perm_exists) {
                status = (fsp_status_t)fsp_perm_rename(session.user_id, dst_vpath, bak_vpath);
                if (status != FSP_STATUS_OK)
                    goto rollback_bak;
                staged_perm_bak = true;
            }
        }
    }

    status = (fsp_status_t)fsp_perm_rename(session.user_id, src_vpath, dst_vpath);
    if (status != FSP_STATUS_OK)
        goto rollback_bak;
    if (renameat(src_parent, src_leaf, dst_parent, dst_leaf) != 0) {
        int error = errno;
        status = fsp_perm_rename(session.user_id, dst_vpath, src_vpath) == FSP_STATUS_OK
                     ? fs_error(error)
                     : FSP_STATUS_INTERNAL_SERVER_ERROR;
        goto rollback_bak;
    }

    /* Success: purge staged overwrite backup */
    if (staged_disk_bak) {
        rm_dir_recursive_at(dst_parent, bak_leaf, 0);
        staged_disk_bak = false;
    }
    if (staged_perm_bak) {
        (void)fsp_perm_remove_subtree(bak_vpath);
        staged_perm_bak = false;
    }

format_ok:;
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    fsp_jf_str(&jf, "path", dst_vpath);
    status = jf.overflow ? FSP_STATUS_INTERNAL_SERVER_ERROR : FSP_STATUS_OK;
    goto unlock;

rollback_bak:
    if (staged_perm_bak)
        (void)fsp_perm_rename(session.user_id, bak_vpath, dst_vpath);
    if (staged_disk_bak)
        (void)renameat(dst_parent, bak_leaf, dst_parent, dst_leaf);

unlock:
    if (dst_parent >= 0)
        close(dst_parent);
    if (src_parent >= 0)
        close(src_parent);
    pthread_mutex_unlock(&vfs_lock);
    if (status == FSP_STATUS_OK)
        return fsp_send_response(ctx->fd, req->event, status, fields, NULL);
    return fsp_send_error(ctx->fd, req->event, status, status_message(status));
}

typedef struct {
    char vpath[FSP_PATH_MAX];
    bool is_dir;
} copy_created_t;

typedef struct {
    uint32_t user_id;
    uint8_t* buf;
    size_t buf_size;
    copy_created_t* created;
    size_t created_count;
    size_t created_cap;
    size_t copied;
    size_t skipped;
} copy_ctx_t;

static fsp_status_t copy_reg_file_at(int src_parent, const char* src_leaf, int dst_parent,
                                     const char* dst_leaf, uint8_t* buf, size_t buf_size,
                                     bool overwrite) {
    char part_leaf[FSP_PATH_MAX];
    int pn = snprintf(part_leaf, sizeof(part_leaf), "%s.part", dst_leaf);
    if (pn < 0 || (size_t)pn >= sizeof(part_leaf))
        return FSP_STATUS_BAD_REQUEST;

    int sfd = openat(src_parent, src_leaf, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (sfd < 0)
        return fs_error(errno);
    struct stat st;
    if (fstat(sfd, &st) != 0) {
        int err = errno;
        close(sfd);
        return fs_error(err);
    }
    if (!S_ISREG(st.st_mode)) {
        close(sfd);
        return FSP_STATUS_FORBIDDEN;
    }

    int dfd = openat(dst_parent, part_leaf, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                     FSP_DEFAULT_FILE_PERM);
    if (dfd < 0) {
        int err = errno;
        close(sfd);
        return fs_error(err);
    }

    fsp_status_t status = FSP_STATUS_OK;
    for (;;) {
        ssize_t n = read(sfd, buf, buf_size);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            status = fs_error(errno);
            break;
        }
        if (n == 0)
            break;
        size_t off = 0;
        while (off < (size_t)n) {
            ssize_t w = write(dfd, buf + off, (size_t)n - off);
            if (w < 0) {
                if (errno == EINTR)
                    continue;
                status = fs_error(errno);
                break;
            }
            off += (size_t)w;
        }
        if (status != FSP_STATUS_OK)
            break;
    }

    int close_dst = close(dfd);
    close(sfd);
    if (status == FSP_STATUS_OK && close_dst != 0)
        status = fs_error(errno);
    if (status == FSP_STATUS_OK) {
        if (overwrite) {
            if (renameat(dst_parent, part_leaf, dst_parent, dst_leaf) != 0) {
                status = fs_error(errno);
                (void)unlinkat(dst_parent, part_leaf, 0);
            }
        } else {
            if (linkat(dst_parent, part_leaf, dst_parent, dst_leaf, 0) != 0)
                status = fs_error(errno);
            (void)unlinkat(dst_parent, part_leaf, 0);
        }
    } else {
        (void)unlinkat(dst_parent, part_leaf, 0);
    }
    return status;
}

static fsp_status_t copy_record_created(copy_ctx_t* c, const char* vpath, bool is_dir) {
    if (c->created_count >= c->created_cap)
        return FSP_STATUS_PAYLOAD_TOO_LARGE;
    snprintf(c->created[c->created_count].vpath, FSP_PATH_MAX, "%s", vpath);
    c->created[c->created_count].is_dir = is_dir;
    c->created_count++;
    return FSP_STATUS_OK;
}

static fsp_status_t copy_dir_recursive(copy_ctx_t* c, int src_parent, const char* src_leaf,
                                       const char* src_vpath, int dst_parent, const char* dst_leaf,
                                       const char* dst_vpath, size_t depth) {
    if (depth >= 64)
        return FSP_STATUS_PAYLOAD_TOO_LARGE;
    if (c->created_count >= c->created_cap)
        return FSP_STATUS_PAYLOAD_TOO_LARGE;
    char escaped[FSP_PATH_MAX];
    if (fsp_json_escape(dst_vpath, escaped, sizeof(escaped)) >= sizeof(escaped))
        return FSP_STATUS_BAD_REQUEST;

    if (mkdirat(dst_parent, dst_leaf, 0755) != 0)
        return fs_error(errno);
    fsp_status_t st =
        (fsp_status_t)fsp_perm_register_inherit(dst_vpath, c->user_id, FSP_DEFAULT_DIR_PERM);
    if (st != FSP_STATUS_CREATED) {
        (void)unlinkat(dst_parent, dst_leaf, AT_REMOVEDIR);
        return st;
    }
    st = copy_record_created(c, dst_vpath, true);
    if (st != FSP_STATUS_OK)
        return st;
    c->copied++;

    int sdfd = openat(src_parent, src_leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (sdfd < 0)
        return fs_error(errno);
    DIR* dir = fdopendir(sdfd);
    if (!dir) {
        int err = errno;
        close(sdfd);
        return fs_error(err);
    }
    int ddfd = openat(dst_parent, dst_leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (ddfd < 0) {
        int err = errno;
        closedir(dir);
        return fs_error(err);
    }

    st = FSP_STATUS_OK;
    for (;;) {
        errno = 0;
        struct dirent* entry = readdir(dir);
        if (!entry) {
            if (errno != 0)
                st = fs_error(errno);
            break;
        }
        const char* name = entry->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 || temporary_name(name) ||
            !safe_text(name))
            continue;
        struct stat est;
        if (fstatat(dirfd(dir), name, &est, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno == ENOENT)
                continue;
            st = fs_error(errno);
            break;
        }
        if (S_ISLNK(est.st_mode) || (!S_ISDIR(est.st_mode) && !S_ISREG(est.st_mode)))
            continue;

        char child_src[FSP_PATH_MAX], child_dst[FSP_PATH_MAX];
        int ns = snprintf(child_src, sizeof(child_src), "%s/%s", src_vpath, name);
        int nd = snprintf(child_dst, sizeof(child_dst), "%s/%s", dst_vpath, name);
        if (ns < 0 || (size_t)ns >= sizeof(child_src) || nd < 0 ||
            (size_t)nd >= sizeof(child_dst)) {
            st = FSP_STATUS_BAD_REQUEST;
            break;
        }
        if (!fsp_can_access(c->user_id, child_src, FSP_ACCESS_READ)) {
            c->skipped++;
            continue;
        }
        if (S_ISDIR(est.st_mode)) {
            st = copy_dir_recursive(c, dirfd(dir), name, child_src, ddfd, name, child_dst,
                                    depth + 1);
            if (st != FSP_STATUS_OK)
                break;
        } else {
            if (c->created_count >= c->created_cap) {
                st = FSP_STATUS_PAYLOAD_TOO_LARGE;
                break;
            }
            if (fsp_json_escape(child_dst, escaped, sizeof(escaped)) >= sizeof(escaped)) {
                st = FSP_STATUS_BAD_REQUEST;
                break;
            }
            st = copy_reg_file_at(dirfd(dir), name, ddfd, name, c->buf, c->buf_size, false);
            if (st != FSP_STATUS_OK)
                break;
            fsp_status_t pst = (fsp_status_t)fsp_perm_register_inherit(child_dst, c->user_id,
                                                                       FSP_DEFAULT_FILE_PERM);
            if (pst != FSP_STATUS_CREATED) {
                (void)unlinkat(ddfd, name, 0);
                st = pst;
                break;
            }
            st = copy_record_created(c, child_dst, false);
            if (st != FSP_STATUS_OK)
                break;
            c->copied++;
        }
    }

    close(ddfd);
    closedir(dir);
    return st;
}

static void copy_rollback_created(const copy_ctx_t* c) {
    char leaf[FSP_PATH_MAX];
    for (size_t i = c->created_count; i > 0; --i) {
        const copy_created_t* item = &c->created[i - 1];
        (void)fsp_perm_remove(item->vpath);
        int pfd = fsp_vfs_open_parent(item->vpath, leaf);
        if (pfd >= 0) {
            (void)unlinkat(pfd, leaf, item->is_dir ? AT_REMOVEDIR : 0);
            close(pfd);
        }
    }
}

static int handle_fs_copy(client_ctx_t* ctx, const fsp_frame_t* req) {
    const char* json = NULL;
    char token[65] = {0};
    fsp_session_t session;
    fsp_status_t status = validate_vfs_session(ctx, req, &json, token, &session);
    if (status != FSP_STATUS_OK)
        return fsp_send_error(ctx->fd, req->event, status, status_message(status));

    char src_in[FSP_PATH_MAX] = {0}, dst_in[FSP_PATH_MAX] = {0};
    vfs_conflict_t conflict = VFS_CONFLICT_FAIL;
    if (fsp_json_get_str(json, "path", src_in, sizeof(src_in)) != 0 ||
        fsp_json_get_str(json, "dest_path", dst_in, sizeof(dst_in)) != 0 || !safe_text(src_in) ||
        !safe_text(dst_in) || parse_conflict_mode(json, &conflict) != FSP_STATUS_OK)
        return fsp_send_error(ctx->fd, req->event, FSP_STATUS_BAD_REQUEST,
                              status_message(FSP_STATUS_BAD_REQUEST));

    char src_vpath[FSP_PATH_MAX], dst_vpath[FSP_PATH_MAX], dst_parent_vpath[FSP_PATH_MAX];
    char src_real[PATH_MAX], dst_real[PATH_MAX];
    char src_leaf[FSP_PATH_MAX], dst_leaf[FSP_PATH_MAX];
    char bak_leaf[FSP_PATH_MAX] = "", bak_vpath[FSP_PATH_MAX] = "";
    char fields[FSP_PATH_MAX * 6 + 128] = "";
    int src_parent = -1, dst_parent = -1;
    bool overwrite_file = false, had_dst_perm = false;
    bool staged_disk_bak = false, staged_perm_bak = false;
    copy_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.user_id = session.user_id;
    c.buf_size = FSP_DEFAULT_CHUNK_SIZE;
    c.created_cap = FSP_MANIFEST_MAX_ENTRIES;
    c.buf = malloc(c.buf_size);
    c.created = calloc(c.created_cap, sizeof(*c.created));
    if (!c.buf || !c.created) {
        free(c.buf);
        free(c.created);
        return fsp_send_error(ctx->fd, req->event, FSP_STATUS_INTERNAL_SERVER_ERROR,
                              status_message(FSP_STATUS_INTERNAL_SERVER_ERROR));
    }

    pthread_mutex_lock(&vfs_lock);
    status = vfs_resolve(session.cwd, src_in, true, src_vpath, sizeof(src_vpath), src_real,
                         sizeof(src_real));
    if (status != FSP_STATUS_OK)
        goto unlock;
    if (strcmp(src_vpath, "/") == 0 || temporary_name(src_vpath)) {
        status = FSP_STATUS_FORBIDDEN;
        goto unlock;
    }
    status = vfs_resolve(session.cwd, dst_in, false, dst_vpath, sizeof(dst_vpath), dst_real,
                         sizeof(dst_real));
    if (status != FSP_STATUS_OK)
        goto unlock;
    if (is_protected_vfs_path(dst_vpath) || temporary_name(dst_vpath)) {
        status = FSP_STATUS_FORBIDDEN;
        goto unlock;
    }
    char escaped[FSP_PATH_MAX];
    if (fsp_json_escape(dst_vpath, escaped, sizeof(escaped)) >= sizeof(escaped)) {
        status = FSP_STATUS_BAD_REQUEST;
        goto unlock;
    }
    if (strcmp(src_vpath, dst_vpath) == 0 && conflict != VFS_CONFLICT_RENAME) {
        status = FSP_STATUS_CONFLICT;
        goto unlock;
    }
    if (strcmp(src_vpath, dst_vpath) != 0 && is_same_or_descendant_vpath(src_vpath, dst_vpath)) {
        status = FSP_STATUS_BAD_REQUEST;
        goto unlock;
    }
    parent_vpath_of(dst_vpath, dst_parent_vpath);
    if (!fsp_can_access(session.user_id, src_vpath, FSP_ACCESS_READ) ||
        !fsp_can_access(session.user_id, dst_parent_vpath, FSP_ACCESS_WRITE)) {
        status = FSP_STATUS_FORBIDDEN;
        goto unlock;
    }
    if (fsp_transfer_path_busy(src_vpath) || fsp_transfer_path_busy(dst_vpath)) {
        status = FSP_STATUS_CONFLICT;
        goto unlock;
    }
    src_parent = fsp_vfs_open_parent(src_vpath, src_leaf);
    if (src_parent < 0) {
        status = fs_error(errno);
        goto unlock;
    }
    dst_parent = fsp_vfs_open_parent(dst_vpath, dst_leaf);
    if (dst_parent < 0) {
        status = fs_error(errno);
        goto unlock;
    }
    struct stat st;
    if (fstatat(src_parent, src_leaf, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        status = fs_error(errno);
        goto unlock;
    }
    if (S_ISLNK(st.st_mode) || (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))) {
        status = FSP_STATUS_FORBIDDEN;
        goto unlock;
    }

    struct stat dst_st;
    bool disk_exists = (fstatat(dst_parent, dst_leaf, &dst_st, AT_SYMLINK_NOFOLLOW) == 0);
    if (!disk_exists && errno != ENOENT) {
        status = fs_error(errno);
        goto unlock;
    }
    fsp_path_meta_t existing_meta;
    had_dst_perm = (fsp_perm_get_meta(dst_vpath, &existing_meta) == 0);

    if (disk_exists || had_dst_perm) {
        if (conflict == VFS_CONFLICT_FAIL) {
            status = FSP_STATUS_CONFLICT;
            goto unlock;
        }
        if (conflict == VFS_CONFLICT_RENAME) {
            status = pick_unique_dest(dst_parent, dst_parent_vpath, dst_leaf, S_ISDIR(st.st_mode),
                                      dst_leaf, dst_vpath);
            if (status != FSP_STATUS_OK)
                goto unlock;
            had_dst_perm = false;
        } else {
            /* VFS_CONFLICT_OVERWRITE */
            if (disk_exists && (S_ISLNK(dst_st.st_mode) ||
                                (!S_ISDIR(dst_st.st_mode) && !S_ISREG(dst_st.st_mode)))) {
                status = FSP_STATUS_FORBIDDEN;
                goto unlock;
            }
            if (disk_exists && (S_ISDIR(st.st_mode) != S_ISDIR(dst_st.st_mode))) {
                status = FSP_STATUS_CONFLICT;
                goto unlock;
            }
            if (!fsp_can_access(session.user_id, dst_vpath, FSP_ACCESS_WRITE)) {
                status = FSP_STATUS_FORBIDDEN;
                goto unlock;
            }
            if (S_ISDIR(st.st_mode)) {
                if (disk_exists) {
                    status = check_overwrite_dir_tree(session.user_id, dst_parent, dst_leaf,
                                                      dst_vpath, 0);
                    if (status != FSP_STATUS_OK)
                        goto unlock;
                }
                int bl = snprintf(bak_leaf, sizeof(bak_leaf), "%s.fsp_bak.part", dst_leaf);
                int bv = snprintf(bak_vpath, sizeof(bak_vpath), "%s.fsp_bak.part", dst_vpath);
                if (bl <= 0 || (size_t)bl >= sizeof(bak_leaf) || bv <= 0 ||
                    (size_t)bv >= sizeof(bak_vpath) ||
                    fsp_json_escape(bak_vpath, escaped, sizeof(escaped)) >= sizeof(escaped)) {
                    status = FSP_STATUS_BAD_REQUEST;
                    goto unlock;
                }
                if (disk_exists) {
                    if (renameat(dst_parent, dst_leaf, dst_parent, bak_leaf) != 0) {
                        status = fs_error(errno);
                        goto unlock;
                    }
                    staged_disk_bak = true;
                }
                if (had_dst_perm) {
                    status = (fsp_status_t)fsp_perm_rename(session.user_id, dst_vpath, bak_vpath);
                    if (status != FSP_STATUS_OK)
                        goto rollback_bak;
                    staged_perm_bak = true;
                }
            } else {
                overwrite_file = true;
            }
        }
    }

    if (S_ISDIR(st.st_mode)) {
        status = copy_dir_recursive(&c, src_parent, src_leaf, src_vpath, dst_parent, dst_leaf,
                                    dst_vpath, 0);
        if (status != FSP_STATUS_OK) {
            copy_rollback_created(&c);
            goto rollback_bak;
        }
        if (staged_disk_bak) {
            rm_dir_recursive_at(dst_parent, bak_leaf, 0);
            staged_disk_bak = false;
        }
        if (staged_perm_bak) {
            (void)fsp_perm_remove_subtree(bak_vpath);
            staged_perm_bak = false;
        }
    } else {
        status = copy_reg_file_at(src_parent, src_leaf, dst_parent, dst_leaf, c.buf, c.buf_size,
                                  overwrite_file);
        if (status != FSP_STATUS_OK)
            goto unlock;
        if (!had_dst_perm) {
            fsp_status_t pst = (fsp_status_t)fsp_perm_register_inherit(dst_vpath, session.user_id,
                                                                       FSP_DEFAULT_FILE_PERM);
            if (pst != FSP_STATUS_CREATED) {
                if (!overwrite_file)
                    (void)unlinkat(dst_parent, dst_leaf, 0);
                status = pst;
                goto unlock;
            }
        }
        c.copied = 1;
    }

    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    fsp_jf_str(&jf, "path", dst_vpath);
    fsp_jf_int(&jf, "copied", (long long)c.copied);
    fsp_jf_int(&jf, "skipped", (long long)c.skipped);
    status = jf.overflow ? FSP_STATUS_INTERNAL_SERVER_ERROR : FSP_STATUS_CREATED;
    goto unlock;

rollback_bak:
    if (staged_perm_bak)
        (void)fsp_perm_rename(session.user_id, bak_vpath, dst_vpath);
    if (staged_disk_bak)
        (void)renameat(dst_parent, bak_leaf, dst_parent, dst_leaf);

unlock:
    if (dst_parent >= 0)
        close(dst_parent);
    if (src_parent >= 0)
        close(src_parent);
    pthread_mutex_unlock(&vfs_lock);
    free(c.buf);
    free(c.created);
    if (status == FSP_STATUS_CREATED)
        return fsp_send_response(ctx->fd, req->event, status, fields, NULL);
    return fsp_send_error(ctx->fd, req->event, status, status_message(status));
}

static void vfs_disconnect(client_ctx_t* ctx) {
    if (ctx->token[0]) {
        fsp_session_destroy(ctx->token);
        ctx->token[0] = '\0';
        ctx->user_id = 0;
    }
}

int fsp_vfs_register_handlers(void) {
    const char* events[] = {FSP_EV_DIR_PWD,   FSP_EV_DIR_CHANGE, FSP_EV_DIR_LIST,
                            FSP_EV_DIR_MKDIR, FSP_EV_FS_DELETE,  FSP_EV_FS_RENAME};
    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); ++i)
        if (dispatcher_register(events[i], handle_vfs) != 0)
            return -1;
    if (dispatcher_register(FSP_EV_FS_MOVE, handle_fs_move) != 0 ||
        dispatcher_register(FSP_EV_FS_COPY, handle_fs_copy) != 0)
        return -1;
    return dispatcher_register_cleanup(vfs_disconnect);
}

static int ensure_storage_root(const char* path) {
    char tmp[PATH_MAX];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(tmp, path, len + 1);
    while (len > 1 && tmp[len - 1] == '/')
        tmp[--len] = '\0';
    for (char* p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (strcmp(tmp, ".") != 0 && mkdir(tmp, 0755) != 0 && errno != EEXIST)
                return -1;
            *p = '/';
        }
    }
    if (strcmp(tmp, ".") != 0 && mkdir(tmp, 0755) != 0 && errno != EEXIST)
        return -1;
    return 0;
}

fsp_status_t fsp_vfs_prepare_home(uint32_t user_id, char out_home[FSP_PATH_MAX]) {
    fsp_user_t user;
    fsp_path_meta_t meta;
    if (!out_home || fsp_user_find_by_id(user_id, &user) != 0)
        return FSP_STATUS_BAD_REQUEST;
    out_home[0] = '\0';
    int root = -1, home = -1, personal = -1;
    fsp_status_t status = FSP_STATUS_INTERNAL_SERVER_ERROR;
    pthread_mutex_lock(&vfs_lock);
    if (ensure_storage_root(FSP_DEFAULT_SERVER_STORAGE) != 0)
        goto done;
    root = open(FSP_DEFAULT_SERVER_STORAGE, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (root < 0)
        goto done;
    if (mkdirat(root, "home", 0755) != 0 && errno != EEXIST)
        goto done;
    home = openat(root, "home", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (home < 0)
        goto done;
    if (mkdirat(home, user.username, 0755) != 0 && errno != EEXIST)
        goto done;
    personal = openat(home, user.username, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (personal < 0)
        goto done;
    const char* containers[] = {"/", "/home"};
    for (size_t i = 0; i < sizeof(containers) / sizeof(containers[0]); ++i)
        if (fsp_perm_get_meta(containers[i], &meta) != 0 &&
            fsp_perm_register(containers[i], FSP_SYSTEM_OWNER_ID, FSP_DEFAULT_DIR_PERM,
                              FSP_LEVEL_PUBLIC) != FSP_STATUS_CREATED)
            goto done;
    char path[FSP_PATH_MAX];
    int n = snprintf(path, sizeof(path), "/home/%s", user.username);
    if (n < 0 || (size_t)n >= sizeof(path))
        goto done;
    if (fsp_perm_get_meta(path, &meta) != 0) {
        if (fsp_perm_register(path, user_id, FSP_DEFAULT_DIR_PERM, FSP_LEVEL_PRIVATE) !=
            FSP_STATUS_CREATED)
            goto done;
    } else if (meta.owner_id != user_id) {
        status = FSP_STATUS_FORBIDDEN;
        goto done;
    }
    memcpy(out_home, path, (size_t)n + 1);
    status = FSP_STATUS_OK;
done:
    if (personal >= 0)
        close(personal);
    if (home >= 0)
        close(home);
    if (root >= 0)
        close(root);
    pthread_mutex_unlock(&vfs_lock);
    return status;
}

fsp_status_t fsp_vfs_prepare_group_workspace(uint32_t user_id, char out_group[FSP_PATH_MAX]) {
    fsp_user_t user;
    fsp_path_meta_t meta;
    if (!out_group || fsp_user_find_by_id(user_id, &user) != 0)
        return FSP_STATUS_BAD_REQUEST;
    out_group[0] = '\0';

    if (user.group_id == user.id && fsp_user_group_member_count(user.group_id) < 2u)
        return FSP_STATUS_OK;

    char leaf[64];
    int ln = snprintf(leaf, sizeof(leaf), "group_%u", user.group_id);
    char path[FSP_PATH_MAX];
    int pn = snprintf(path, sizeof(path), "/groups/group_%u", user.group_id);
    if (ln < 0 || (size_t)ln >= sizeof(leaf) || pn < 0 || (size_t)pn >= sizeof(path))
        return FSP_STATUS_INTERNAL_SERVER_ERROR;

    int root = -1, groups = -1, ws = -1;
    fsp_status_t status = FSP_STATUS_INTERNAL_SERVER_ERROR;
    pthread_mutex_lock(&vfs_lock);
    if (ensure_storage_root(FSP_DEFAULT_SERVER_STORAGE) != 0)
        goto done;
    root = open(FSP_DEFAULT_SERVER_STORAGE, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (root < 0)
        goto done;
    if (mkdirat(root, "groups", 0755) != 0 && errno != EEXIST)
        goto done;
    groups = openat(root, "groups", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (groups < 0)
        goto done;
    if (mkdirat(groups, leaf, 0755) != 0 && errno != EEXIST)
        goto done;
    ws = openat(groups, leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (ws < 0)
        goto done;

    const char* containers[] = {"/", "/groups"};
    for (size_t i = 0; i < sizeof(containers) / sizeof(containers[0]); ++i) {
        if (fsp_perm_get_meta(containers[i], &meta) != 0 &&
            fsp_perm_register(containers[i], FSP_SYSTEM_OWNER_ID, FSP_DEFAULT_DIR_PERM,
                              FSP_LEVEL_PUBLIC) != FSP_STATUS_CREATED)
            goto done;
    }

    if (fsp_perm_get_meta(path, &meta) != 0) {
        if (fsp_perm_register(path, FSP_SYSTEM_OWNER_ID, 0770u, FSP_LEVEL_SHARED) !=
            FSP_STATUS_CREATED)
            goto done;
        if (fsp_perm_chown(path, FSP_SYSTEM_OWNER_ID, user.group_id) != FSP_STATUS_OK) {
            (void)fsp_perm_remove(path);
            goto done;
        }
    }

    memcpy(out_group, path, (size_t)pn + 1);
    status = FSP_STATUS_OK;
done:
    if (ws >= 0)
        close(ws);
    if (groups >= 0)
        close(groups);
    if (root >= 0)
        close(root);
    pthread_mutex_unlock(&vfs_lock);
    return status;
}

fsp_status_t fsp_vfs_normalize_virtual(const char* cwd, const char* input,
                                       char out_vpath[FSP_PATH_MAX]) {
    char vpath[FSP_PATH_MAX] = "/";
    if (out_vpath != NULL)
        out_vpath[0] = '\0';
    if (cwd == NULL || input == NULL || out_vpath == NULL || cwd[0] != '/' || input[0] == '\0' ||
        strnlen(cwd, FSP_PATH_MAX) == FSP_PATH_MAX ||
        strnlen(input, FSP_PATH_MAX) == FSP_PATH_MAX || !safe_text(cwd) || !safe_text(input))
        return FSP_STATUS_BAD_REQUEST;

    fsp_status_t status = normalize(cwd, vpath);
    if (status != FSP_STATUS_OK)
        return status;
    if (input[0] == '/')
        memcpy(vpath, "/", 2);
    status = normalize(input, vpath);
    if (status != FSP_STATUS_OK)
        return status;

    memcpy(out_vpath, vpath, strlen(vpath) + 1);
    return FSP_STATUS_OK;
}

fsp_status_t vfs_resolve(const char* cwd, const char* input, bool must_exist, char* out_vpath,
                         size_t vpath_size, char* out_realpath, size_t realpath_size) {
    char vpath[FSP_PATH_MAX];
    char root[PATH_MAX], candidate[PATH_MAX], parent[PATH_MAX], resolved[PATH_MAX];
    struct stat st;
    fsp_status_t status;

    if (out_vpath != NULL && vpath_size > 0)
        out_vpath[0] = '\0';
    if (out_realpath != NULL && realpath_size > 0)
        out_realpath[0] = '\0';
    if (out_vpath == NULL || out_realpath == NULL || vpath_size == 0 || realpath_size == 0)
        return FSP_STATUS_BAD_REQUEST;

    status = fsp_vfs_normalize_virtual(cwd, input, vpath);
    if (status != FSP_STATUS_OK)
        return status;

    /* A missing/misconfigured server root is a server error, not a client 404. */
    if (realpath(FSP_DEFAULT_SERVER_STORAGE, root) == NULL || stat(root, &st) != 0 ||
        !S_ISDIR(st.st_mode))
        return FSP_STATUS_INTERNAL_SERVER_ERROR;
    int n =
        snprintf(candidate, sizeof(candidate), "%s%s", strcmp(root, "/") == 0 ? "" : root, vpath);
    if (n < 0 || (size_t)n >= sizeof(candidate))
        return FSP_STATUS_BAD_REQUEST;

    if (strcmp(vpath, "/") != 0) {
        /* Resolve the parent even if the leaf does not exist. This also catches
         * an escape through a parent symlink when realpath(leaf) would fail. */
        char* leaf = strrchr(candidate, '/');
        size_t parent_len = (size_t)(leaf - candidate);
        memcpy(parent, candidate, parent_len);
        parent[parent_len] = '\0';
        if (realpath(parent_len == 0 ? "/" : parent, resolved) == NULL)
            return path_error(errno);
        if (!inside_root(root, resolved))
            return FSP_STATUS_FORBIDDEN;
        if (stat(resolved, &st) != 0)
            return path_error(errno);
        if (!S_ISDIR(st.st_mode))
            return FSP_STATUS_NOT_FOUND;

        if (!must_exist && lstat(candidate, &st) != 0) {
            if (errno != ENOENT)
                return path_error(errno);
            n = snprintf(parent, sizeof(parent), "%s%s%s", resolved,
                         strcmp(resolved, "/") == 0 ? "" : "/", leaf + 1);
            if (n < 0 || (size_t)n >= sizeof(parent))
                return FSP_STATUS_BAD_REQUEST;
            memcpy(resolved, parent, (size_t)n + 1);
            goto success;
        }
    }

    if (realpath(candidate, resolved) == NULL) {
        /* Never return a dangling symlink as a safe creation target. */
        int error = errno;
        if (!must_exist && lstat(candidate, &st) == 0 && S_ISLNK(st.st_mode))
            return FSP_STATUS_FORBIDDEN;
        return path_error(error);
    }
    if (!inside_root(root, resolved))
        return FSP_STATUS_FORBIDDEN;

success:
    if (strlen(vpath) >= vpath_size || strlen(resolved) >= realpath_size)
        return FSP_STATUS_BAD_REQUEST;
    memcpy(out_vpath, vpath, strlen(vpath) + 1);
    memcpy(out_realpath, resolved, strlen(resolved) + 1);
    return FSP_STATUS_OK;
}
