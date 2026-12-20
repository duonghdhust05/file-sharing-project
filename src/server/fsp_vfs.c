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
