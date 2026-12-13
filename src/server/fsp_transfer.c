#define _POSIX_C_SOURCE 200809L

#include "server/fsp_transfer.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/fsp_crc32.h"
#include "common/fsp_json.h"
#include "common/fsp_sha256.h"
#include "server/fsp_perm.h"
#include "server/fsp_session.h"
#include "server/fsp_user.h"
#include "server/fsp_vfs.h"

typedef struct fsp_upload {
    struct fsp_upload* next;
    char id[FSP_UUID_MAX_LEN];
    char token[65];
    char path[FSP_PATH_MAX];
    char parent_path[FSP_PATH_MAX];
    char leaf[FSP_PATH_MAX];
    char part[FSP_PATH_MAX + 5];
    uint32_t owner;
    uint64_t size, total, index, received;
    int parent_fd;
    FILE* fp;
} fsp_upload_t;

/* Reservations are guarded by the shared VFS mutex, never by a second lock. */
static fsp_upload_t* uploads;

static uint64_t chunk_count(uint64_t size) {
    return size / FSP_DEFAULT_CHUNK_SIZE + (size % FSP_DEFAULT_CHUNK_SIZE != 0);
}

static uint64_t read_u64(const void* bytes) {
    const unsigned char* p = bytes;
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i)
        value = (value << 8) | p[i];
    return value;
}

static void write_u64(void* bytes, uint64_t value) {
    unsigned char* p = bytes;
    for (int i = 7; i >= 0; --i) {
        p[i] = (unsigned char)value;
        value >>= 8;
    }
}

bool fsp_transfer_path_busy(const char* path) {
    size_t n = strlen(path);
    for (fsp_upload_t* u = uploads; u; u = u->next)
        if (!strcmp(path, "/") ||
            (strncmp(u->path, path, n) == 0 && (u->path[n] == '\0' || u->path[n] == '/')))
            return true;
    return false;
}

static int abort_locked(client_ctx_t* ctx) {
    fsp_upload_t* u = ctx->upload;
    if (!u)
        return 0;
    int failed = 0;
    if (u->fp && fclose(u->fp) != 0)
        failed = 1;
    if (unlinkat(u->parent_fd, u->part, 0) != 0 && errno != ENOENT)
        failed = 1;
    if (close(u->parent_fd) != 0)
        failed = 1;
    fsp_upload_t** slot = &uploads;
    while (*slot && *slot != u)
        slot = &(*slot)->next;
    if (*slot)
        *slot = u->next;
    free(u);
    ctx->upload = NULL;
    return failed ? -1 : 0;
}

int fsp_transfer_abort(client_ctx_t* ctx) {
    if (!ctx)
        return 0;
    fsp_vfs_lock();
    int rc = abort_locked(ctx);
    fsp_vfs_unlock();
    return rc;
}

static void on_disconnect(client_ctx_t* ctx) {
    if (fsp_transfer_abort(ctx) != 0)
        fprintf(stderr, "[transfer] could not completely clean up disconnected upload\n");
}

static int error_reply(client_ctx_t* ctx, const fsp_frame_t* req, int status, const char* error,
                       bool cancel) {
    if (cancel && fsp_transfer_abort(ctx) != 0) {
        status = FSP_STATUS_INTERNAL_SERVER_ERROR;
        error = "Could not completely clean up upload";
    }
    return fsp_send_error(ctx->fd, req->event, status, error);
}

static fsp_status_t filesystem_error(int error) {
    switch (error) {
        case EEXIST:
        case ENOTEMPTY:
            return FSP_STATUS_CONFLICT;
        case ENOENT:
        case ENOTDIR:
            return FSP_STATUS_NOT_FOUND;
        case EACCES:
        case EPERM:
        case ELOOP:
            return FSP_STATUS_FORBIDDEN;
        case ENAMETOOLONG:
        case EOVERFLOW:
            return FSP_STATUS_BAD_REQUEST;
        default:
            return FSP_STATUS_INTERNAL_SERVER_ERROR;
    }
}

static bool valid_session(client_ctx_t* ctx, const char* token, fsp_session_t* session) {
    fsp_user_t user;
    return (!ctx->token[0] || !strcmp(ctx->token, token)) &&
           fsp_session_validate(token, session) == 0 &&
           fsp_user_find_by_id(session->user_id, &user) == 0;
}

static bool authenticate(client_ctx_t* ctx, const fsp_frame_t* req, fsp_session_t* session) {
    const char* json = (const char*)req->payload;
    char token[65];
    if (!json || !req->payload_len || req->payload_len > FSP_BUFFER_SIZE ||
        memchr(json, '\0', req->payload_len) ||
        (strcmp(req->event, FSP_EV_FOLDER_UPLOAD_REQ) && strchr(json, '\n')) ||
        fsp_json_validate(json) != 0 ||
        fsp_json_get_str(json, "token", token, sizeof(token)) != 0 ||
        !valid_session(ctx, token, session))
        return false;
    snprintf(ctx->token, sizeof(ctx->token), "%s", token);
    snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", session->cwd);
    ctx->user_id = session->user_id;
    return true;
}

static fsp_status_t resolve_path(const fsp_session_t* session, const char* json, bool exists,
                                 char path[FSP_PATH_MAX]) {
    char input[FSP_PATH_MAX], disk[PATH_MAX];
    if (fsp_json_get_str(json, "path", input, sizeof(input)) != 0)
        return FSP_STATUS_BAD_REQUEST;
    for (const unsigned char* p = (unsigned char*)input; *p; ++p)
        if (*p < 32 || *p == 127)
            return FSP_STATUS_BAD_REQUEST;
    fsp_status_t status =
        vfs_resolve(session->cwd, input, exists, path, FSP_PATH_MAX, disk, sizeof(disk));
    if (status != FSP_STATUS_OK)
        return status;
    size_t n = strlen(path);
    if (!strcmp(path, "/") || (n >= 5 && !strcmp(path + n - 5, ".part")))
        return FSP_STATUS_FORBIDDEN;
    return FSP_STATUS_OK;
}

static int upload_begin(client_ctx_t* ctx, const fsp_frame_t* req) {
    fsp_session_t session;
    if (!authenticate(ctx, req, &session))
        return error_reply(ctx, req, 401, "Missing or invalid session token", true);
    if (ctx->upload)
        return error_reply(ctx, req, 409, "This connection already has an active upload", false);
    long long size;
    if (fsp_json_get_int((char*)req->payload, "size", &size) != 0 || size < 0)
        return error_reply(ctx, req, 400, "Expected a nonnegative integer file size", false);
    fsp_upload_t* u = calloc(1, sizeof(*u));
    if (!u)
        return error_reply(ctx, req, 500, "Cannot allocate upload state", false);
    u->parent_fd = -1;
    u->size = (uint64_t)size;
    u->total = chunk_count(u->size);
    u->owner = session.user_id;
    snprintf(u->token, sizeof(u->token), "%s", session.token);
    fsp_status_t status = FSP_STATUS_INTERNAL_SERVER_ERROR;
    char escaped[FSP_PATH_MAX];
    fsp_vfs_lock();
    status = resolve_path(&session, (char*)req->payload, false, u->path);
    if (status != FSP_STATUS_OK)
        goto done;
    if (fsp_json_escape(u->path, escaped, sizeof(escaped)) >= sizeof(escaped)) {
        status = FSP_STATUS_BAD_REQUEST;
        goto done;
    }
    snprintf(u->parent_path, sizeof(u->parent_path), "%s", u->path);
    char* slash = strrchr(u->parent_path, '/');
    if (slash == u->parent_path)
        slash[1] = '\0';
    else
        *slash = '\0';
    if (!fsp_can_access(u->owner, u->parent_path, FSP_ACCESS_WRITE)) {
        status = FSP_STATUS_FORBIDDEN;
        goto done;
    }
    if (fsp_transfer_path_busy(u->path)) {
        status = FSP_STATUS_CONFLICT;
        goto done;
    }
    u->parent_fd = fsp_vfs_open_parent(u->path, u->leaf);
    if (u->parent_fd < 0) {
        status = filesystem_error(errno);
        goto done;
    }
    struct stat st;
    fsp_path_meta_t meta;
    int exists = fstatat(u->parent_fd, u->leaf, &st, AT_SYMLINK_NOFOLLOW);
    if (exists != 0 && errno != ENOENT) {
        status = filesystem_error(errno);
        goto done;
    }
    if (exists == 0 || fsp_perm_get_meta(u->path, &meta) == 0) {
        status = FSP_STATUS_CONFLICT;
        goto done;
    }
    snprintf(u->part, sizeof(u->part), "%s.part", u->leaf);
    if (fsp_random_hex(16, u->id, sizeof(u->id)) != 0) {
        status = FSP_STATUS_INTERNAL_SERVER_ERROR;
        goto done;
    }
    int fd = openat(u->parent_fd, u->part, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                    FSP_DEFAULT_FILE_PERM);
    if (fd < 0) {
        status = filesystem_error(errno);
        goto done;
    }
    u->fp = fdopen(fd, "wb");
    if (!u->fp) {
        close(fd);
        if (unlinkat(u->parent_fd, u->part, 0) != 0)
            fprintf(stderr, "[transfer] could not remove uninitialized upload\n");
        status = FSP_STATUS_INTERNAL_SERVER_ERROR;
        goto done;
    }
    u->next = uploads;
    uploads = u;
    ctx->upload = u;
    status = FSP_STATUS_OK;
done:
    if (status != FSP_STATUS_OK) {
        if (u->parent_fd >= 0)
            close(u->parent_fd);
        free(u);
    }
    fsp_vfs_unlock();
    if (status != FSP_STATUS_OK)
        return error_reply(ctx, req, status, "Upload path unavailable or permission denied", false);
    char fields[256];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    fsp_jf_str(&jf, "transfer_id", u->id);
    fsp_jf_int(&jf, "chunk_size", FSP_DEFAULT_CHUNK_SIZE);
    fsp_jf_int(&jf, "total_chunks", (long long)u->total);
    int rc = fsp_send_response(ctx->fd, req->event, 200, fields, NULL);
    if (rc != 0)
        on_disconnect(ctx);
    return rc;
}

static int upload_chunk(client_ctx_t* ctx, const fsp_frame_t* req) {
    fsp_upload_t* u = ctx->upload;
    fsp_session_t session;
    if (!u)
        return error_reply(ctx, req, 400, "No active upload", false);
    if (strcmp(ctx->token, u->token) || !valid_session(ctx, u->token, &session) ||
        session.user_id != u->owner)
        return error_reply(ctx, req, 401, "Upload session is no longer valid", true);
    if (!fsp_can_access(u->owner, u->parent_path, FSP_ACCESS_WRITE))
        return error_reply(ctx, req, 403, "Upload permission was revoked", true);
    if (!req->payload || req->payload_len < sizeof(FileChunkHeader))
        return error_reply(ctx, req, 400, "Truncated chunk header", true);
    FileChunkHeader h;
    memcpy(&h, req->payload, sizeof(h));
    uint32_t size = ntohl(h.chunk_size);
    uint64_t index = read_u64(&h.chunk_index), total = read_u64(&h.total_chunks);
    uint64_t remaining = u->size - u->received;
    uint32_t expected =
        remaining > FSP_DEFAULT_CHUNK_SIZE ? FSP_DEFAULT_CHUNK_SIZE : (uint32_t)remaining;
    if (memcmp(h.transfer_id, u->id, sizeof(h.transfer_id)) || index != u->index ||
        total != u->total || u->index >= u->total || size == 0 || size > FSP_DEFAULT_CHUNK_SIZE ||
        size != expected || req->payload_len != sizeof(h) + size ||
        fsp_crc32(req->payload + sizeof(h), size) != ntohl(h.chunk_crc))
        return error_reply(ctx, req, 400, "Invalid chunk ID, sequence, length or CRC32", true);
    if (fwrite(req->payload + sizeof(h), 1, size, u->fp) != size)
        return error_reply(ctx, req, 500, "Cannot write upload to disk", true);
    u->received += size;
    ++u->index;
    return 0; /* no ACK per chunk */
}

static int upload_finish(client_ctx_t* ctx, const fsp_frame_t* req) {
    fsp_session_t session;
    if (!authenticate(ctx, req, &session))
        return error_reply(ctx, req, 401, "Missing or invalid session token", true);
    fsp_upload_t* u = ctx->upload;
    char id[65];
    if (!u || fsp_json_get_str((char*)req->payload, "transfer_id", id, sizeof(id)) != 0 ||
        strcmp(id, u->id) || strcmp(u->token, session.token) || session.user_id != u->owner ||
        u->received != u->size || u->index != u->total)
        return error_reply(ctx, req, 400, "Incomplete or mismatched upload", true);
    fsp_vfs_lock();
    fsp_status_t status = FSP_STATUS_INTERNAL_SERVER_ERROR;
    if (!fsp_can_access(u->owner, u->parent_path, FSP_ACCESS_WRITE)) {
        status = FSP_STATUS_FORBIDDEN;
        goto done;
    }
    int closed = fclose(u->fp);
    u->fp = NULL;
    if (closed != 0)
        goto done;
    status = (fsp_status_t)fsp_perm_register(u->path, u->owner, FSP_DEFAULT_FILE_PERM,
                                             FSP_LEVEL_PRIVATE);
    if (status != FSP_STATUS_CREATED)
        goto done;
    /* POSIX no-clobber publication: link the completed inode under its final
     * name, then remove .part. Unlike rename(), linkat never replaces a target
     * created by another client/process between the existence check and commit. */
    if (linkat(u->parent_fd, u->part, u->parent_fd, u->leaf, 0) != 0) {
        int error = errno;
        status = fsp_perm_remove(u->path) == 0 ? filesystem_error(error)
                                               : FSP_STATUS_INTERNAL_SERVER_ERROR;
        goto done;
    }
    status = FSP_STATUS_CREATED;
done:;
    char fields[FSP_PATH_MAX * 6 + 32];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    fsp_jf_str(&jf, "path", u->path);
    if (jf.overflow)
        status = FSP_STATUS_INTERNAL_SERVER_ERROR;
    if (abort_locked(ctx) != 0)
        status = FSP_STATUS_INTERNAL_SERVER_ERROR;
    fsp_vfs_unlock();
    if (status != FSP_STATUS_CREATED)
        return error_reply(ctx, req, status, "Could not commit upload", false);
    return fsp_send_response(ctx->fd, req->event, status, fields, NULL);
}

static int download_file(client_ctx_t* ctx, const fsp_frame_t* req) {
    fsp_session_t session;
    if (!authenticate(ctx, req, &session))
        return error_reply(ctx, req, 401, "Missing or invalid session token", true);
    char path[FSP_PATH_MAX], leaf[FSP_PATH_MAX], id[64] = {0};
    int parent = -1, fd = -1;
    FILE* fp = NULL;
    struct stat st;
    fsp_vfs_lock();
    fsp_status_t status = resolve_path(&session, (char*)req->payload, true, path);
    if (status != FSP_STATUS_OK)
        goto opened;
    if (!fsp_can_access(session.user_id, path, FSP_ACCESS_READ)) {
        status = FSP_STATUS_FORBIDDEN;
        goto opened;
    }
    parent = fsp_vfs_open_parent(path, leaf);
    if (parent >= 0)
        fd = openat(parent, leaf, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (parent < 0 || fd < 0 || fstat(fd, &st) != 0) {
        status = filesystem_error(errno);
        goto opened;
    }
    if (!S_ISREG(st.st_mode) || st.st_size < 0) {
        status = FSP_STATUS_BAD_REQUEST;
        goto opened;
    }
    fp = fdopen(fd, "rb");
    if (!fp)
        status = FSP_STATUS_INTERNAL_SERVER_ERROR;
    else
        fd = -1;
opened:
    if (parent >= 0)
        close(parent);
    if (fd >= 0)
        close(fd);
    fsp_vfs_unlock();
    if (status != FSP_STATUS_OK)
        return error_reply(ctx, req, status, "Cannot open file or permission denied", false);
    if (fsp_random_hex(16, id, sizeof(id)) != 0) {
        fclose(fp);
        return error_reply(ctx, req, 500, "Cannot generate transfer ID", false);
    }
    uint64_t size = (uint64_t)st.st_size, total = chunk_count(size);
    char fields[256];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    fsp_jf_str(&jf, "transfer_id", id);
    fsp_jf_int(&jf, "size", (long long)size);
    fsp_jf_int(&jf, "total_chunks", (long long)total);
    int rc = fsp_send_response(ctx->fd, req->event, 200, fields, NULL);
    uint8_t payload[sizeof(FileChunkHeader) + FSP_DEFAULT_CHUNK_SIZE];
    uint64_t sent = 0;
    for (uint64_t i = 0; rc == 0 && i < total; ++i) {
        fsp_session_t current;
        if (!valid_session(ctx, session.token, &current)) {
            rc = error_reply(ctx, req, 401, "Download session expired", false);
            break;
        }
        if (!fsp_can_access(session.user_id, path, FSP_ACCESS_READ)) {
            rc = error_reply(ctx, req, 403, "Download permission was revoked", false);
            break;
        }
        size_t wanted =
            size - sent > FSP_DEFAULT_CHUNK_SIZE ? FSP_DEFAULT_CHUNK_SIZE : (size_t)(size - sent);
        size_t n = fread(payload + sizeof(FileChunkHeader), 1, wanted, fp);
        if (n != wanted) {
            rc = error_reply(ctx, req, 500, "File read failed or file changed during download",
                             false);
            break;
        }
        FileChunkHeader h = {0};
        memcpy(h.transfer_id, id, sizeof(h.transfer_id));
        write_u64(&h.chunk_index, i);
        write_u64(&h.total_chunks, total);
        h.chunk_size = htonl((uint32_t)n);
        h.chunk_crc = htonl(fsp_crc32(payload + sizeof(h), n));
        memcpy(payload, &h, sizeof(h));
        rc = fsp_send_frame(ctx->fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload,
                            (uint32_t)(sizeof(h) + n));
        sent += n;
    }
    if (fclose(fp) != 0 && rc == 0)
        return -1;
    return rc;
}

static bool part_name(const char* name) {
    size_t n = strlen(name);
    return n >= 5 && !strcmp(name + n - 5, ".part");
}

static fsp_status_t relative_path_status(const char* path) {
    size_t n = strnlen(path, FSP_PATH_MAX);
    if (!n || n == FSP_PATH_MAX)
        return FSP_STATUS_BAD_REQUEST;
    if (path[0] == '/')
        return FSP_STATUS_FORBIDDEN;
    const char* component = path;
    for (const char* p = path;; ++p) {
        if (*p && ((unsigned char)*p < 32 || (unsigned char)*p == 127))
            return FSP_STATUS_BAD_REQUEST;
        if (*p == '/' || !*p) {
            size_t length = (size_t)(p - component);
            if (length == 2 && !memcmp(component, "..", 2))
                return FSP_STATUS_FORBIDDEN;
            if (!length || (length == 1 && component[0] == '.'))
                return FSP_STATUS_BAD_REQUEST;
            if (length >= 5 && !memcmp(p - 5, ".part", 5))
                return FSP_STATUS_FORBIDDEN;
            if (!*p)
                break;
            component = p + 1;
        }
    }
    return FSP_STATUS_OK;
}

static fsp_status_t validate_entries(const fsp_server_manifest_entry_t* entries, size_t count) {
    if ((!entries && count) || count > FSP_MANIFEST_MAX_ENTRIES)
        return count > FSP_MANIFEST_MAX_ENTRIES ? FSP_STATUS_PAYLOAD_TOO_LARGE
                                                : FSP_STATUS_BAD_REQUEST;
    for (size_t i = 0; i < count; ++i) {
        fsp_status_t status = relative_path_status(entries[i].path);
        if (status != FSP_STATUS_OK)
            return status;
        if (entries[i].size > LLONG_MAX || (entries[i].is_dir && entries[i].size))
            return FSP_STATUS_BAD_REQUEST;
        const char* slash = strrchr(entries[i].path, '/');
        size_t parent_len = slash ? (size_t)(slash - entries[i].path) : 0;
        bool parent_found = !slash;
        for (size_t j = 0; j < i; ++j) {
            if (!strcmp(entries[i].path, entries[j].path))
                return FSP_STATUS_BAD_REQUEST;
            if (slash && entries[j].is_dir && strlen(entries[j].path) == parent_len &&
                !memcmp(entries[j].path, entries[i].path, parent_len))
                parent_found = true;
        }
        if (!parent_found)
            return FSP_STATUS_BAD_REQUEST;
    }
    return FSP_STATUS_OK;
}

fsp_status_t manifest_parse(const char* text, fsp_server_manifest_entry_t* entries, size_t capacity,
                            size_t* out_count) {
    if (out_count)
        *out_count = 0;
    if (!text || !out_count || (!entries && capacity))
        return FSP_STATUS_BAD_REQUEST;
    if (strnlen(text, FSP_BUFFER_SIZE + 1u) > FSP_BUFFER_SIZE)
        return FSP_STATUS_PAYLOAD_TOO_LARGE;
    size_t count = 0;
    const char* p = text;
    while (*p) {
        if (count >= capacity || count >= FSP_MANIFEST_MAX_ENTRIES)
            return FSP_STATUS_PAYLOAD_TOO_LARGE;
        const char* end = strchr(p, '\n');
        if (!end)
            end = p + strlen(p);
        if (end - p < 3 || (p[0] != 'd' && p[0] != 'f') || p[1] != '\t')
            return FSP_STATUS_BAD_REQUEST;
        const char* tab = memchr(p + 2, '\t', (size_t)(end - p - 2));
        bool directory = p[0] == 'd';
        if ((directory && tab) || (!directory && !tab))
            return FSP_STATUS_BAD_REQUEST;
        size_t path_len = (size_t)((directory ? end : tab) - (p + 2));
        if (!path_len || path_len >= sizeof(entries[count].path))
            return FSP_STATUS_BAD_REQUEST;
        memset(&entries[count], 0, sizeof(entries[count]));
        memcpy(entries[count].path, p + 2, path_len);
        entries[count].is_dir = directory;
        if (!directory) {
            if (tab + 1 == end)
                return FSP_STATUS_BAD_REQUEST;
            uint64_t value = 0;
            for (const char* digit = tab + 1; digit < end; ++digit) {
                if (*digit < '0' || *digit > '9' ||
                    value > ((uint64_t)LLONG_MAX - (unsigned)(*digit - '0')) / 10)
                    return FSP_STATUS_BAD_REQUEST;
                value = value * 10 + (unsigned)(*digit - '0');
            }
            entries[count].size = value;
        }
        ++count;
        p = *end ? end + 1 : end;
    }
    fsp_status_t status = validate_entries(entries, count);
    if (status == FSP_STATUS_OK)
        *out_count = count;
    return status;
}

static fsp_status_t folder_path(const char* cwd, const char* input, bool exists,
                                char path[FSP_PATH_MAX]) {
    if (!input)
        return FSP_STATUS_BAD_REQUEST;
    for (const unsigned char* p = (const unsigned char*)input; *p; ++p)
        if (*p < 32 || *p == 127)
            return FSP_STATUS_BAD_REQUEST;
    char disk[PATH_MAX];
    fsp_status_t status = vfs_resolve(cwd, input, exists, path, FSP_PATH_MAX, disk, sizeof(disk));
    if (status != FSP_STATUS_OK)
        return status;
    /* Validate all components, including reserved .part directory names. */
    return !strcmp(path, "/") ? FSP_STATUS_OK : relative_path_status(path + 1);
}

static fsp_status_t join_path(const char* root, const char* relative, char out[FSP_PATH_MAX]) {
    int n = snprintf(out, FSP_PATH_MAX, "%s%s%s", root, !strcmp(root, "/") ? "" : "/", relative);
    char escaped[FSP_PATH_MAX];
    if (n < 0 || n >= FSP_PATH_MAX ||
        fsp_json_escape(out, escaped, sizeof(escaped)) >= sizeof(escaped))
        return FSP_STATUS_BAD_REQUEST;
    return FSP_STATUS_OK;
}

fsp_status_t manifest_apply(uint32_t user_id, const char* cwd, const char* destination,
                            const fsp_server_manifest_entry_t* entries, size_t count,
                            size_t* out_dirs) {
    if (out_dirs)
        *out_dirs = 0;
    if (!out_dirs)
        return FSP_STATUS_BAD_REQUEST;
    fsp_status_t status = validate_entries(entries, count);
    if (status != FSP_STATUS_OK)
        return status;
    /* Record only objects created here, so rollback never touches an old tree. */
    char(*created)[FSP_PATH_MAX] = calloc(count + 1, sizeof(*created));
    if (!created)
        return FSP_STATUS_INTERNAL_SERVER_ERROR;
    size_t made = 0;
    char root[FSP_PATH_MAX], path[FSP_PATH_MAX], leaf[FSP_PATH_MAX], parent_path[FSP_PATH_MAX];
    fsp_vfs_lock();
    status = folder_path(cwd, destination, false, root);
    if (status != FSP_STATUS_OK)
        goto cleanup;
    if (!strcmp(root, "/")) {
        status = FSP_STATUS_CONFLICT;
        goto cleanup;
    }
    snprintf(parent_path, sizeof(parent_path), "%s", root);
    char* slash = strrchr(parent_path, '/');
    if (slash == parent_path)
        slash[1] = '\0';
    else
        *slash = '\0';
    if (!fsp_can_access(user_id, parent_path, FSP_ACCESS_WRITE)) {
        status = FSP_STATUS_FORBIDDEN;
        goto cleanup;
    }
    if (fsp_transfer_path_busy(root)) {
        status = FSP_STATUS_CONFLICT;
        goto cleanup;
    }
    /* Preflight every joined/escaped path, including files, before any mutation. */
    for (size_t i = 0; i <= count; ++i) {
        if (!i)
            snprintf(path, sizeof(path), "%s", root);
        else if ((status = join_path(root, entries[i - 1].path, path)) != FSP_STATUS_OK)
            goto cleanup;
        char escaped[FSP_PATH_MAX];
        if (fsp_json_escape(path, escaped, sizeof(escaped)) >= sizeof(escaped)) {
            status = FSP_STATUS_BAD_REQUEST;
            goto cleanup;
        }
        fsp_path_meta_t meta;
        if (fsp_perm_get_meta(path, &meta) == 0) {
            status = FSP_STATUS_CONFLICT;
            goto cleanup;
        }
    }
    for (size_t i = 0; i <= count; ++i) {
        if (i && !entries[i - 1].is_dir)
            continue;
        if (!i)
            snprintf(path, sizeof(path), "%s", root);
        else {
            status = join_path(root, entries[i - 1].path, path);
            if (status != FSP_STATUS_OK)
                goto cleanup;
        }
        snprintf(parent_path, sizeof(parent_path), "%s", path);
        slash = strrchr(parent_path, '/');
        if (slash == parent_path)
            slash[1] = '\0';
        else
            *slash = '\0';
        if (!fsp_can_access(user_id, parent_path, FSP_ACCESS_WRITE)) {
            status = FSP_STATUS_FORBIDDEN;
            goto cleanup;
        }
        int fd = fsp_vfs_open_parent(path, leaf);
        if (fd < 0) {
            status = filesystem_error(errno);
            goto cleanup;
        }
        int result = mkdirat(fd, leaf, 0755);
        int error = errno;
        close(fd);
        if (result != 0) {
            status = filesystem_error(error);
            goto cleanup;
        }
        snprintf(created[made++], FSP_PATH_MAX, "%s", path);
        status =
            (fsp_status_t)fsp_perm_register(path, user_id, FSP_DEFAULT_DIR_PERM, FSP_LEVEL_PRIVATE);
        if (status != FSP_STATUS_CREATED)
            goto cleanup;
    }
    *out_dirs = made;
    status = FSP_STATUS_CREATED;
cleanup:
    if (status != FSP_STATUS_CREATED) {
        while (made) {
            const char* undo = created[--made];
            fsp_path_meta_t meta;
            if (fsp_perm_get_meta(undo, &meta) == 0 && fsp_perm_remove(undo) != 0)
                status = FSP_STATUS_INTERNAL_SERVER_ERROR;
            int fd = fsp_vfs_open_parent(undo, leaf);
            if (fd < 0)
                status = FSP_STATUS_INTERNAL_SERVER_ERROR;
            else {
                if (unlinkat(fd, leaf, AT_REMOVEDIR) != 0)
                    status = FSP_STATUS_INTERNAL_SERVER_ERROR;
                close(fd);
            }
        }
    }
    fsp_vfs_unlock();
    free(created);
    return status;
}

typedef struct {
    char* lines;
    size_t capacity, used, count, skipped;
    uint32_t user_id;
} manifest_writer_t;

/* Takes ownership of fd even on error. fstatat(...NOFOLLOW) is the descriptor
 * equivalent of lstat; openat(...NOFOLLOW) also guards replacement symlinks. */
static fsp_status_t walk_manifest(int fd, const char* root, const char* relative,
                                  manifest_writer_t* writer) {
    DIR* dir = fdopendir(fd);
    if (!dir) {
        int error = errno;
        close(fd);
        return filesystem_error(error);
    }
    fsp_status_t status = FSP_STATUS_OK;
    for (;;) {
        errno = 0;
        struct dirent* entry = readdir(dir);
        if (!entry) {
            if (errno)
                status = filesystem_error(errno);
            break;
        }
        const char* name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..") || part_name(name))
            continue;
        struct stat st;
        if (fstatat(dirfd(dir), name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
            status = filesystem_error(errno);
            break;
        }
        if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))
            continue;
        char rel[FSP_PATH_MAX], path[FSP_PATH_MAX];
        int n = snprintf(rel, sizeof(rel), "%s%s%s", relative, relative[0] ? "/" : "", name);
        if (n < 0 || (size_t)n >= sizeof(rel)) {
            status = FSP_STATUS_BAD_REQUEST;
            break;
        }
        status = relative_path_status(rel);
        if (status != FSP_STATUS_OK || (status = join_path(root, rel, path)) != FSP_STATUS_OK)
            break;
        if (!fsp_can_access(writer->user_id, path, FSP_ACCESS_READ)) {
            ++writer->skipped;
            continue;
        }
        if (writer->count >= FSP_MANIFEST_MAX_ENTRIES) {
            status = FSP_STATUS_PAYLOAD_TOO_LARGE;
            break;
        }
        if (S_ISDIR(st.st_mode))
            n = snprintf(writer->lines + writer->used, writer->capacity - writer->used, "d\t%s\n",
                         rel);
        else
            n = snprintf(writer->lines + writer->used, writer->capacity - writer->used,
                         "f\t%s\t%lld\n", rel, (long long)st.st_size);
        if (n < 0 || (size_t)n >= writer->capacity - writer->used) {
            status = FSP_STATUS_PAYLOAD_TOO_LARGE;
            break;
        }
        writer->used += (size_t)n;
        ++writer->count;
        if (S_ISDIR(st.st_mode)) {
            int child = openat(dirfd(dir), name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (child < 0) {
                status = filesystem_error(errno);
                break;
            }
            status = walk_manifest(child, root, rel, writer);
            if (status != FSP_STATUS_OK)
                break;
        }
    }
    if (closedir(dir) != 0 && status == FSP_STATUS_OK)
        status = filesystem_error(errno);
    return status;
}

fsp_status_t manifest_build(uint32_t user_id, const char* cwd, const char* source, char* lines,
                            size_t capacity, size_t* out_count, size_t* out_skipped) {
    if (out_count)
        *out_count = 0;
    if (out_skipped)
        *out_skipped = 0;
    if (!lines || !capacity || !out_count || !out_skipped)
        return FSP_STATUS_BAD_REQUEST;
    lines[0] = '\0';
    char path[FSP_PATH_MAX], leaf[FSP_PATH_MAX];
    fsp_vfs_lock();
    fsp_status_t status = folder_path(cwd, source, true, path);
    if (status != FSP_STATUS_OK)
        goto done;
    if (!fsp_can_access(user_id, path, FSP_ACCESS_READ)) {
        status = FSP_STATUS_FORBIDDEN;
        goto done;
    }
    int parent = fsp_vfs_open_parent(path, leaf);
    if (parent < 0) {
        status = filesystem_error(errno);
        goto done;
    }
    int fd = openat(parent, !strcmp(path, "/") ? "." : leaf,
                    O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int error = errno;
    close(parent);
    if (fd < 0) {
        status = filesystem_error(error);
        goto done;
    }
    size_t bounded = capacity < FSP_BUFFER_SIZE - 256u ? capacity : FSP_BUFFER_SIZE - 256u;
    manifest_writer_t writer = {lines, bounded, 0, 0, 0, user_id};
    status = walk_manifest(fd, path, "", &writer);
    if (status == FSP_STATUS_OK) {
        *out_count = writer.count;
        *out_skipped = writer.skipped;
    }
done:
    if (status != FSP_STATUS_OK)
        lines[0] = '\0';
    fsp_vfs_unlock();
    return status;
}

static int folder_upload(client_ctx_t* ctx, const fsp_frame_t* req) {
    fsp_session_t session;
    if (!authenticate(ctx, req, &session))
        return error_reply(ctx, req, 401, "Missing or invalid session token", true);
    if (ctx->upload)
        return error_reply(ctx, req, 409, "This connection has an active upload", false);
    char destination[FSP_PATH_MAX];
    if (fsp_json_get_str((char*)req->payload, "path", destination, sizeof(destination)) != 0)
        return error_reply(ctx, req, 400, "Missing destination path", false);
    const char* body = strchr((char*)req->payload, '\n');
    fsp_server_manifest_entry_t* entries = calloc(FSP_MANIFEST_MAX_ENTRIES, sizeof(*entries));
    if (!entries)
        return error_reply(ctx, req, 500, "Cannot allocate manifest", false);
    size_t count = 0, directories = 0;
    fsp_status_t status =
        manifest_parse(body ? body + 1 : "", entries, FSP_MANIFEST_MAX_ENTRIES, &count);
    if (status == FSP_STATUS_OK)
        status =
            manifest_apply(session.user_id, session.cwd, destination, entries, count, &directories);
    free(entries);
    if (status != FSP_STATUS_CREATED)
        return error_reply(ctx, req, status,
                           "Invalid manifest, destination conflict or permission denied", false);
    char fields[64];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    fsp_jf_int(&jf, "dirs", (long long)directories);
    if (jf.overflow)
        return error_reply(ctx, req, 500, "Folder upload response envelope overflow", false);
    return fsp_send_response(ctx->fd, req->event, status, fields, NULL);
}

static int folder_download(client_ctx_t* ctx, const fsp_frame_t* req) {
    fsp_session_t session;
    if (!authenticate(ctx, req, &session))
        return error_reply(ctx, req, 401, "Missing or invalid session token", true);
    char source[FSP_PATH_MAX];
    if (fsp_json_get_str((char*)req->payload, "path", source, sizeof(source)) != 0)
        return error_reply(ctx, req, 400, "Missing source path", false);
    /* Leave room for the JSON envelope and the response helper's allocation. */
    size_t capacity = FSP_BUFFER_SIZE - 256u;
    char* lines = calloc(capacity, 1);
    if (!lines)
        return error_reply(ctx, req, 500, "Cannot allocate manifest response", false);
    size_t count = 0, skipped = 0;
    fsp_status_t status =
        manifest_build(session.user_id, session.cwd, source, lines, capacity, &count, &skipped);
    int rc;
    if (status == FSP_STATUS_OK) {
        char fields[128];
        fsp_json_fields_t jf;
        fsp_jf_init(&jf, fields, sizeof(fields));
        fsp_jf_int(&jf, "count", (long long)count);
        fsp_jf_int(&jf, "skipped", (long long)skipped);
        if (jf.overflow)
            rc = error_reply(ctx, req, 500, "Folder download response envelope overflow", false);
        else
            rc = fsp_send_response(ctx->fd, req->event, status, fields, lines);
    } else {
        rc = error_reply(ctx, req, status, "Cannot build readable folder manifest", false);
    }
    free(lines);
    return rc;
}

int fsp_transfer_register_handlers(void) {
    if (dispatcher_register(FSP_EV_FILE_UPLOAD_REQ, upload_begin) != 0 ||
        dispatcher_register(FSP_EV_FILE_UPLOAD_FINISH, upload_finish) != 0 ||
        dispatcher_register(FSP_EV_FILE_DOWNLOAD_REQ, download_file) != 0 ||
        dispatcher_register(FSP_EV_FOLDER_UPLOAD_REQ, folder_upload) != 0 ||
        dispatcher_register(FSP_EV_FOLDER_DOWNLOAD_REQ, folder_download) != 0 ||
        dispatcher_register_chunk(upload_chunk) != 0 ||
        dispatcher_register_cleanup(on_disconnect) != 0)
        return -1;
    return 0;
}
