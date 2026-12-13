#define _POSIX_C_SOURCE 200809L

#include "server/fsp_search.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/fsp_json.h"
#include "server/fsp_dispatcher.h"
#include "server/fsp_perm.h"
#include "server/fsp_session.h"
#include "server/fsp_user.h"
#include "server/fsp_vfs.h"

static bool safe_text(const char* text) {
    for (const unsigned char* p = (const unsigned char*)text; *p; ++p)
        if (*p < 32 || *p == 127)
            return false;
    return true;
}

static unsigned char fold(unsigned char c) {
    return c >= 'A' && c <= 'Z' ? (unsigned char)(c + ('a' - 'A')) : c;
}

static bool equal_folded(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (fold((unsigned char)a[i]) != fold((unsigned char)b[i]))
            return false;
    return true;
}

static bool matches(const char* name, const char* keyword, const char* ext) {
    size_t length = strlen(name), key_len = strlen(keyword);
    bool found = false;
    for (size_t i = 0; i + key_len <= length; ++i) {
        if (equal_folded(name + i, keyword, key_len)) {
            found = true;
            break;
        }
    }
    if (!found || !ext || !*ext)
        return found;
    size_t ext_len = strlen(ext);
    if (ext_len > length || !equal_folded(name + length - ext_len, ext, ext_len))
        return false;
    /* A filter "pdf" means extension .pdf, not an arbitrary "notpdf" suffix. */
    return ext[0] == '.' || (length > ext_len && name[length - ext_len - 1] == '.');
}

static bool is_partial(const char* name) {
    size_t n = strlen(name);
    return n >= 5 && !strcmp(name + n - 5, ".part");
}

static fsp_status_t fs_error(int error) {
    switch (error) {
        case EACCES:
        case EPERM:
        case ELOOP:
            return FSP_STATUS_FORBIDDEN;
        case ENOENT:
        case ENOTDIR:
            return FSP_STATUS_NOT_FOUND;
        case ENAMETOOLONG:
            return FSP_STATUS_PAYLOAD_TOO_LARGE;
        default:
            return FSP_STATUS_INTERNAL_SERVER_ERROR;
    }
}

typedef struct {
    uint32_t user_id;
    const char* keyword;
    const char* ext;
    fsp_search_result_t* results;
    size_t count, limit;
} search_walk_t;

/* Owns fd on every path. fstatat(NO_FOLLOW) examines the entry itself, and
 * openat(NO_FOLLOW) refuses a replacement symlink before descending into a dir.
 * No file contents are opened/read; memory is bounded by paths and result cap. */
static fsp_status_t walk_files(int fd, const char* parent, search_walk_t* walk) {
    DIR* dir = fdopendir(fd);
    if (!dir) {
        int error = errno;
        close(fd);
        return fs_error(error);
    }
    fsp_status_t status = FSP_STATUS_OK;
    while (walk->count < walk->limit) {
        errno = 0;
        struct dirent* entry = readdir(dir);
        if (!entry) {
            if (errno)
                status = fs_error(errno);
            break;
        }
        const char* name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..") || is_partial(name) || !safe_text(name))
            continue;
        struct stat st;
        if (fstatat(dirfd(dir), name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
            status = fs_error(errno);
            break;
        }
        if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))
            continue;
        char path[FSP_PATH_MAX];
        int n =
            snprintf(path, sizeof(path), "%s%s%s", parent, !strcmp(parent, "/") ? "" : "/", name);
        if (n < 0 || (size_t)n >= sizeof(path)) {
            status = FSP_STATUS_PAYLOAD_TOO_LARGE;
            break;
        }
        if (S_ISDIR(st.st_mode)) {
            /* SRS checks permissions on the file, not the chain of parents. */
            int child = openat(dirfd(dir), name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (child < 0) {
                status = fs_error(errno);
                break;
            }
            status = walk_files(child, path, walk);
            if (status != FSP_STATUS_OK)
                break;
        } else if (matches(name, walk->keyword, walk->ext) &&
                   fsp_can_access(walk->user_id, path, FSP_ACCESS_READ)) {
            fsp_path_meta_t meta;
            if (fsp_perm_get_meta(path, &meta) != 0) {
                status = FSP_STATUS_FORBIDDEN;
                break;
            }
            if (st.st_size < 0) {
                status = FSP_STATUS_INTERNAL_SERVER_ERROR;
                break;
            }
            fsp_search_result_t* result = &walk->results[walk->count++];
            memcpy(result->path, path, (size_t)n + 1);
            result->size = (uint64_t)st.st_size;
            result->owner_id = meta.owner_id;
        }
    }
    if (closedir(dir) != 0 && status == FSP_STATUS_OK)
        status = fs_error(errno);
    return status;
}

fsp_status_t search_by_name(uint32_t user_id, const char* keyword, const char* ext,
                            fsp_search_result_t* results, size_t limit, size_t* out_count) {
    if (out_count)
        *out_count = 0;
    if (!out_count || !keyword || !*keyword || strnlen(keyword, FSP_PATH_MAX) == FSP_PATH_MAX ||
        (ext && strnlen(ext, FSP_PATH_MAX) == FSP_PATH_MAX) || (limit && !results))
        return FSP_STATUS_BAD_REQUEST;
    if (!safe_text(keyword) || (ext && !safe_text(ext)))
        return FSP_STATUS_BAD_REQUEST;
    fsp_user_t user;
    if (fsp_user_find_by_id(user_id, &user) != 0)
        return FSP_STATUS_FORBIDDEN;
    if (!limit)
        return FSP_STATUS_OK;
    if (limit > FSP_SEARCH_MAX_RESULTS)
        limit = FSP_SEARCH_MAX_RESULTS;
    search_walk_t walk = {user_id, keyword, ext, results, 0, limit};
    char virtual_root[FSP_PATH_MAX], disk_root[PATH_MAX], leaf[FSP_PATH_MAX];
    fsp_vfs_lock();
    fsp_status_t status = vfs_resolve("/", "/", true, virtual_root, sizeof(virtual_root), disk_root,
                                      sizeof(disk_root));
    if (status == FSP_STATUS_OK) {
        int root = fsp_vfs_open_parent(virtual_root, leaf);
        if (root < 0)
            status = fs_error(errno);
        else
            status = walk_files(root, virtual_root, &walk);
    }
    fsp_vfs_unlock();
    if (status == FSP_STATUS_OK)
        *out_count = walk.count;
    return status;
}

static void resolve_owner_name(uint32_t owner_id, char out[64]) {
    fsp_user_t owner_rec;
    if (fsp_user_find_by_id(owner_id, &owner_rec) == 0 && safe_text(owner_rec.username) &&
        owner_rec.username[0] != '\0') {
        snprintf(out, 64, "%s", owner_rec.username);
    } else {
        snprintf(out, 64, "%u", owner_id);
    }
}

static int handle_search(client_ctx_t* ctx, const fsp_frame_t* req) {
    const char* json = (const char*)req->payload;
    if (!json || !req->payload_len)
        return fsp_send_error(ctx->fd, req->event, 401, "Missing session token");
    if (req->payload_len > FSP_BUFFER_SIZE || memchr(json, '\0', req->payload_len) ||
        strchr(json, '\n') || fsp_json_validate(json) != 0)
        return fsp_send_error(ctx->fd, req->event, 400, "Invalid search JSON");
    char token[65], keyword[FSP_PATH_MAX], ext[FSP_PATH_MAX] = "";
    fsp_session_t session;
    fsp_user_t user;
    if (fsp_json_get_str(json, "token", token, sizeof(token)) != 0 ||
        fsp_session_validate(token, &session) != 0 ||
        fsp_user_find_by_id(session.user_id, &user) != 0 ||
        (ctx->token[0] && strcmp(ctx->token, token)))
        return fsp_send_error(ctx->fd, req->event, 401,
                              "Missing, invalid or expired session token");
    snprintf(ctx->token, sizeof(ctx->token), "%s", token);
    ctx->user_id = session.user_id;
    snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", session.cwd);
    if (fsp_json_get_str(json, "keyword", keyword, sizeof(keyword)) != 0 ||
        (fsp_json_has(json, "ext") && fsp_json_get_str(json, "ext", ext, sizeof(ext)) != 0))
        return fsp_send_error(ctx->fd, req->event, 400,
                              "Expected keyword and optional extension strings");
    fsp_search_result_t* results = calloc(FSP_SEARCH_MAX_RESULTS, sizeof(*results));
    size_t capacity = FSP_SEARCH_MAX_RESULTS * (FSP_PATH_MAX + 96u) + 1;
    char* lines = calloc(capacity, 1);
    int rc;
    if (!results || !lines) {
        rc = fsp_send_error(ctx->fd, req->event, 500, "Cannot allocate search results");
        goto cleanup;
    }
    size_t count = 0;
    fsp_status_t status =
        search_by_name(session.user_id, keyword, ext, results, FSP_SEARCH_MAX_RESULTS, &count);
    if (status != FSP_STATUS_OK) {
        rc = fsp_send_error(ctx->fd, req->event, status,
                            "Invalid search or filesystem operation failed");
        goto cleanup;
    }
    size_t used = 0;
    for (size_t i = 0; i < count; ++i) {
        char owner_name[64];
        resolve_owner_name(results[i].owner_id, owner_name);
        int n = snprintf(lines + used, capacity - used, "%s\t%llu\t%s\n", results[i].path,
                         (unsigned long long)results[i].size, owner_name);
        if (n < 0 || (size_t)n >= capacity - used) {
            rc = fsp_send_error(ctx->fd, req->event, 413, "Search response exceeds the size limit");
            goto cleanup;
        }
        used += (size_t)n;
    }
    char fields[64];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    fsp_jf_int(&jf, "count", (long long)count);
    if (jf.overflow) {
        rc = fsp_send_error(ctx->fd, req->event, 500, "Search response envelope overflow");
        goto cleanup;
    }
    rc = fsp_send_response(ctx->fd, req->event, 200, fields, lines);
cleanup:
    free(lines);
    free(results);
    return rc;
}

int fsp_search_register_handlers(void) {
    return dispatcher_register(FSP_EV_SEARCH_QUERY, handle_search);
}
