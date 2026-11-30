#define _POSIX_C_SOURCE 200809L

#include "server/fsp_transfer.h"

#include <arpa/inet.h>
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
        memchr(json, '\0', req->payload_len) || strchr(json, '\n') ||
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

int fsp_transfer_register_handlers(void) {
    if (dispatcher_register(FSP_EV_FILE_UPLOAD_REQ, upload_begin) != 0 ||
        dispatcher_register(FSP_EV_FILE_UPLOAD_FINISH, upload_finish) != 0 ||
        dispatcher_register(FSP_EV_FILE_DOWNLOAD_REQ, download_file) != 0 ||
        dispatcher_register_chunk(upload_chunk) != 0 ||
        dispatcher_register_cleanup(on_disconnect) != 0)
        return -1;
    return 0;
}
