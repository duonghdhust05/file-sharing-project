#include "client/fsp_client_api.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/fsp_crc32.h"
#include "common/fsp_json.h"
#include "common/fsp_packet.h"
#include "common/fsp_socket.h"

/* ============================================================================
 * Tiện ích nội bộ (Big-Endian & đường dẫn an toàn)
 * ============================================================================ */

static void write_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void write_be64(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)(v >> 56);
    p[1] = (uint8_t)(v >> 48);
    p[2] = (uint8_t)(v >> 40);
    p[3] = (uint8_t)(v >> 32);
    p[4] = (uint8_t)(v >> 24);
    p[5] = (uint8_t)(v >> 16);
    p[6] = (uint8_t)(v >> 8);
    p[7] = (uint8_t)v;
}

static uint64_t read_be64(const uint8_t *p) {
    return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) | ((uint64_t)p[2] << 40) |
           ((uint64_t)p[3] << 32) | ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
           ((uint64_t)p[6] << 8) | (uint64_t)p[7];
}

static bool is_safe_rel_path(const char *rel) {
    if (!rel || rel[0] == '\0' || rel[0] == '/')
        return false;
    const char *p = rel;
    while (*p) {
        if (*p == '/')
            return false;
        if (p[0] == '.' && (p[1] == '/' || p[1] == '\0'))
            return false;
        if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\0'))
            return false;
        const char *slash = strchr(p, '/');
        if (!slash)
            break;
        p = slash + 1;
        if (*p == '\0')
            return false;
    }
    return true;
}

static int mkdir_p(const char *dir) {
    if (!dir || dir[0] == '\0')
        return -1;
    char tmp[1024];
    size_t len = strlen(dir);
    if (len >= sizeof(tmp))
        return -1;
    memcpy(tmp, dir, len + 1);
    while (len > 1 && tmp[len - 1] == '/') {
        tmp[--len] = '\0';
    }
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
                return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
        return -1;
    return 0;
}

static const char *find_tsv_body(const fsp_frame_t *resp) {
    if (!resp || !resp->payload)
        return NULL;
    const char *nl = strchr((const char *)resp->payload, '\n');
    return nl ? (nl + 1) : NULL;
}

static int parse_status_and_error(fsp_client_t *cli, const fsp_frame_t *resp) {
    long long status = 500;
    if (resp->payload) {
        fsp_json_get_int((const char *)resp->payload, "status", &status);
        if (status != 200 && status != 201) {
            char err[256] = {0};
            if (fsp_json_get_str((const char *)resp->payload, "error", err, sizeof(err)) == 0) {
                snprintf(cli->last_error, sizeof(cli->last_error), "%s", err);
            } else {
                snprintf(cli->last_error, sizeof(cli->last_error), "Error code %lld", status);
            }
        }
    }
    return (int)status;
}

static int send_and_recv(fsp_client_t *cli, const char *event, const char *payload,
                         fsp_frame_t *out_resp) {
    if (fsp_send_frame(cli->fd, (uint8_t)FSP_MSG_EVENT_REQ, event, payload,
                       (uint32_t)strlen(payload)) != 0) {
        fsp_client_disconnect(cli);
        return -1;
    }
    if (fsp_recv_frame(cli->fd, out_resp) != 0) {
        fsp_client_disconnect(cli);
        return -1;
    }
    return 0;
}

/* ============================================================================
 * 0. Tầng Sans-IO thuần (FileChunkHeader 88B & phân tích TSV)
 * ============================================================================ */

int fsp_chunk_header_pack(const FileChunkHeader *hdr, uint8_t out[FSP_CHUNK_HEADER_SIZE]) {
    if (!hdr || !out || hdr->chunk_size > FSP_DEFAULT_CHUNK_SIZE)
        return -1;
    memset(out, 0, FSP_CHUNK_HEADER_SIZE);
    size_t id_len = strnlen(hdr->transfer_id, FSP_UUID_MAX_LEN - 1u);
    memcpy(out, hdr->transfer_id, id_len);
    out[id_len] = '\0';
    write_be64(out + 64, hdr->chunk_index);
    write_be64(out + 72, hdr->total_chunks);
    write_be32(out + 80, hdr->chunk_size);
    write_be32(out + 84, hdr->chunk_crc);
    return 0;
}

int fsp_chunk_header_unpack(const uint8_t in[FSP_CHUNK_HEADER_SIZE], FileChunkHeader *out) {
    if (!in || !out)
        return -1;
    uint32_t csz = read_be32(in + 80);
    if (csz > FSP_DEFAULT_CHUNK_SIZE)
        return -1;
    memset(out, 0, sizeof(*out));
    size_t id_len = strnlen((const char *)in, FSP_UUID_MAX_LEN - 1u);
    memcpy(out->transfer_id, in, id_len);
    out->transfer_id[id_len] = '\0';
    out->chunk_index = read_be64(in + 64);
    out->total_chunks = read_be64(in + 72);
    out->chunk_size = csz;
    out->chunk_crc = read_be32(in + 84);
    return 0;
}

static size_t split_tabs(char *line, char *cols[], size_t max_cols) {
    size_t n = 0;
    char *p = line;
    while (n < max_cols) {
        cols[n++] = p;
        char *tab = strchr(p, '\t');
        if (!tab)
            break;
        *tab = '\0';
        p = tab + 1;
    }
    return n;
}

static int copy_bounded(char *dst, size_t dst_size, const char *src) {
    if (!dst || dst_size == 0 || !src)
        return -1;
    size_t len = strlen(src);
    if (len >= dst_size)
        return -1;
    memcpy(dst, src, len + 1u);
    return 0;
}

int fsp_client_parse_dir_list_tsv(const char *tsv, fsp_dir_entry_t *out, size_t max_out,
                                  size_t *out_count) {
    if (!out_count || (max_out > 0 && !out))
        return -1;
    *out_count = 0;
    if (!tsv || tsv[0] == '\0')
        return 0;

    const char *p = tsv;
    while (*p && *out_count < max_out) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 0) {
            char line[1024];
            if (len >= sizeof(line))
                return -1;
            memcpy(line, p, len);
            if (len > 0 && line[len - 1] == '\r')
                line[len - 1] = '\0';
            else
                line[len] = '\0';

            char *cols[8];
            if (split_tabs(line, cols, 8) < 7)
                return -1;

            fsp_dir_entry_t *e = &out[*out_count];
            memset(e, 0, sizeof(*e));
            if (copy_bounded(e->name, sizeof(e->name), cols[0]) != 0 ||
                copy_bounded(e->owner, sizeof(e->owner), cols[4]) != 0)
                return -1;
            e->is_dir = (cols[1][0] == 'd');
            e->size = (uint64_t)strtoull(cols[2], NULL, 10);
            e->mtime = (int64_t)strtoll(cols[3], NULL, 10);
            e->perm_bits = (uint16_t)strtoul(cols[5], NULL, 8);
            e->sharing_level = (int)strtol(cols[6], NULL, 10);
            (*out_count)++;
        }
        if (!nl)
            break;
        p = nl + 1;
    }
    return 0;
}

int fsp_client_parse_search_tsv(const char *tsv, fsp_search_entry_t *out, size_t max_out,
                                size_t *out_count) {
    if (!out_count || (max_out > 0 && !out))
        return -1;
    *out_count = 0;
    if (!tsv || tsv[0] == '\0')
        return 0;

    const char *p = tsv;
    while (*p && *out_count < max_out) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 0) {
            char line[1024];
            if (len >= sizeof(line))
                return -1;
            memcpy(line, p, len);
            if (len > 0 && line[len - 1] == '\r')
                line[len - 1] = '\0';
            else
                line[len] = '\0';

            char *cols[4];
            if (split_tabs(line, cols, 4) < 3)
                return -1;

            fsp_search_entry_t *e = &out[*out_count];
            memset(e, 0, sizeof(*e));
            if (copy_bounded(e->path, sizeof(e->path), cols[0]) != 0 ||
                copy_bounded(e->owner, sizeof(e->owner), cols[2]) != 0)
                return -1;
            e->size = (uint64_t)strtoull(cols[1], NULL, 10);
            (*out_count)++;
        }
        if (!nl)
            break;
        p = nl + 1;
    }
    return 0;
}

int fsp_client_parse_manifest_tsv(const char *tsv, fsp_manifest_entry_t *out, size_t max_out,
                                  size_t *out_count) {
    if (!out_count || (max_out > 0 && !out))
        return -1;
    *out_count = 0;
    if (!tsv || tsv[0] == '\0')
        return 0;

    const char *p = tsv;
    while (*p && *out_count < max_out) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 0) {
            char line[1024];
            if (len >= sizeof(line))
                return -1;
            memcpy(line, p, len);
            if (len > 0 && line[len - 1] == '\r')
                line[len - 1] = '\0';
            else
                line[len] = '\0';

            char *cols[4];
            size_t ncols = split_tabs(line, cols, 4);
            if (ncols < 2)
                return -1;

            fsp_manifest_entry_t *e = &out[*out_count];
            memset(e, 0, sizeof(*e));
            if (cols[0][0] == 'd' && cols[0][1] == '\0') {
                e->is_dir = true;
                if (copy_bounded(e->rel_path, sizeof(e->rel_path), cols[1]) != 0)
                    return -1;
                e->size = 0;
            } else if (cols[0][0] == 'f' && cols[0][1] == '\0' && ncols >= 3) {
                e->is_dir = false;
                if (copy_bounded(e->rel_path, sizeof(e->rel_path), cols[1]) != 0)
                    return -1;
                e->size = (uint64_t)strtoull(cols[2], NULL, 10);
            } else {
                return -1;
            }
            (*out_count)++;
        }
        if (!nl)
            break;
        p = nl + 1;
    }
    return 0;
}

/* ============================================================================
 * 1. Khởi tạo & Kết nối mạng
 * ============================================================================ */

void fsp_client_init(fsp_client_t *cli) {
    if (!cli)
        return;
    memset(cli, 0, sizeof(*cli));
    cli->fd = -1;
    cli->is_connected = false;
    cli->is_logged_in = false;
    snprintf(cli->current_dir, sizeof(cli->current_dir), "/");
}

int fsp_client_connect(fsp_client_t *cli, const char *host, uint16_t port) {
    if (!cli || !host)
        return -1;
    fsp_client_disconnect(cli);

    int fd = fsp_connect(host, port);
    if (fd < 0) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Cannot connect to %s:%u", host, port);
        return -1;
    }

    cli->fd = fd;
    cli->is_connected = true;
    return 0;
}

void fsp_client_disconnect(fsp_client_t *cli) {
    if (!cli)
        return;
    if (cli->fd >= 0) {
        fsp_close(cli->fd);
        cli->fd = -1;
    }
    cli->is_connected = false;
    cli->is_logged_in = false;
    cli->token[0] = '\0';
}

int fsp_client_ping(fsp_client_t *cli) {
    if (!cli || !cli->is_connected)
        return -1;

    if (fsp_send_frame(cli->fd, (uint8_t)FSP_MSG_PING, "PING", NULL, 0) != 0) {
        fsp_client_disconnect(cli);
        return -1;
    }

    fsp_frame_t resp;
    if (fsp_recv_frame(cli->fd, &resp) != 0) {
        fsp_client_disconnect(cli);
        return -1;
    }

    int ok = (resp.type == (uint8_t)FSP_MSG_PONG) ? 0 : -1;
    fsp_frame_free(&resp);
    return ok;
}

/* ============================================================================
 * 2. Xác thực & Phiên (AUTH)
 * ============================================================================ */

static int json_escape_checked(fsp_client_t *cli, const char *src, char *dst, size_t dst_size,
                               const char *err_msg) {
    if (fsp_json_escape(src, dst, dst_size) >= dst_size) {
        snprintf(cli->last_error, sizeof(cli->last_error), "%s", err_msg);
        return -1;
    }
    return 0;
}

static int build_auth_payload(fsp_client_t *cli, const char *username, const char *password,
                              char *payload, size_t payload_size) {
    char u_esc[392], p_esc[776];
    if (fsp_json_escape(username, u_esc, sizeof(u_esc)) >= sizeof(u_esc) ||
        fsp_json_escape(password, p_esc, sizeof(p_esc)) >= sizeof(p_esc)) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Username or password too long");
        return -1;
    }
    int n =
        snprintf(payload, payload_size, "{\"username\":\"%s\",\"password\":\"%s\"}", u_esc, p_esc);
    if (n < 0 || (size_t)n >= payload_size) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Auth payload too large");
        return -1;
    }
    return 0;
}

int fsp_client_login(fsp_client_t *cli, const char *username, const char *password) {
    if (!cli || !cli->is_connected || !username || !password)
        return -1;

    char payload[1280];
    if (build_auth_payload(cli, username, password, payload, sizeof(payload)) != 0)
        return -1;

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_AUTH_LOGIN, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    if (status == 200 && resp.payload) {
        char tok[65] = {0};
        if (fsp_json_get_str((const char *)resp.payload, "token", tok, sizeof(tok)) == 0) {
            snprintf(cli->token, sizeof(cli->token), "%s", tok);
            snprintf(cli->username, sizeof(cli->username), "%s", username);
            cli->is_logged_in = true;
            long long uid = 0;
            cli->user_id =
                (fsp_json_get_int((const char *)resp.payload, "user_id", &uid) == 0 && uid > 0)
                    ? (uint32_t)uid
                    : 0u;
            char home[FSP_PATH_MAX] = {0};
            if (fsp_json_get_str((const char *)resp.payload, "home", home, sizeof(home)) == 0 &&
                home[0] != '\0') {
                snprintf(cli->current_dir, sizeof(cli->current_dir), "%s", home);
                snprintf(cli->home_dir, sizeof(cli->home_dir), "%s", home);
            } else {
                snprintf(cli->home_dir, sizeof(cli->home_dir), "%s", cli->current_dir);
            }
            char gw[FSP_PATH_MAX] = {0};
            if (fsp_json_get_str((const char *)resp.payload, "group_workspace", gw, sizeof(gw)) ==
                    0 &&
                gw[0] != '\0') {
                snprintf(cli->group_dir, sizeof(cli->group_dir), "%s", gw);
            } else {
                cli->group_dir[0] = '\0';
            }
        }
    }

    fsp_frame_free(&resp);
    return status;
}

int fsp_client_register(fsp_client_t *cli, const char *username, const char *password) {
    if (!cli || !cli->is_connected || !username || !password)
        return -1;

    char payload[1280];
    if (build_auth_payload(cli, username, password, payload, sizeof(payload)) != 0)
        return -1;

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_AUTH_REGISTER, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_logout(fsp_client_t *cli) {
    if (!cli || !cli->is_connected)
        return -1;

    char payload[128];
    int n = snprintf(payload, sizeof(payload), "{\"token\":\"%s\"}", cli->token);
    int io_ok = 0;
    if (n > 0 && (size_t)n < sizeof(payload) &&
        fsp_send_frame(cli->fd, (uint8_t)FSP_MSG_EVENT_REQ, FSP_EV_AUTH_LOGOUT, payload,
                       (uint32_t)n) == 0) {
        fsp_frame_t resp;
        if (fsp_recv_frame(cli->fd, &resp) == 0) {
            fsp_frame_free(&resp);
            io_ok = 1;
        }
    }

    cli->is_logged_in = false;
    cli->user_id = 0;
    memset(cli->token, 0, sizeof(cli->token));
    cli->home_dir[0] = '\0';
    cli->group_dir[0] = '\0';
    if (!io_ok) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Logout request failed (disconnected)");
        fsp_client_disconnect(cli);
        return -1;
    }
    return 0;
}

/* ============================================================================
 * 3. Quản lý Thư mục & Tệp (FTP-like)
 * ============================================================================ */

static int build_token_path_payload(fsp_client_t *cli, const char *path, char *payload,
                                    size_t payload_size) {
    char p_esc[512];
    if (json_escape_checked(cli, path, p_esc, sizeof(p_esc), "Path too long") != 0)
        return -1;
    int n =
        snprintf(payload, payload_size, "{\"token\":\"%s\",\"path\":\"%s\"}", cli->token, p_esc);
    if (n < 0 || (size_t)n >= payload_size) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Request payload too large");
        return -1;
    }
    return 0;
}

int fsp_client_list(fsp_client_t *cli, const char *path, fsp_dir_entry_t *out_entries,
                    size_t max_entries, size_t *out_count) {
    if (!cli || !cli->is_connected || !out_count || (max_entries > 0 && !out_entries))
        return -1;
    *out_count = 0;

    char payload[640];
    if (path && path[0] != '\0') {
        if (build_token_path_payload(cli, path, payload, sizeof(payload)) != 0)
            return -1;
    } else {
        int n = snprintf(payload, sizeof(payload), "{\"token\":\"%s\"}", cli->token);
        if (n < 0 || (size_t)n >= sizeof(payload)) {
            snprintf(cli->last_error, sizeof(cli->last_error), "Request payload too large");
            return -1;
        }
    }

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_DIR_LIST, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    if (status == 200) {
        const char *tsv = find_tsv_body(&resp);
        if (tsv && fsp_client_parse_dir_list_tsv(tsv, out_entries, max_entries, out_count) != 0) {
            fsp_frame_free(&resp);
            return -1;
        }
    }
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_pwd(fsp_client_t *cli, char *out_path, size_t out_size) {
    if (!cli || !cli->is_connected || !out_path)
        return -1;

    char payload[128];
    snprintf(payload, sizeof(payload), "{\"token\":\"%s\"}", cli->token);

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_DIR_PWD, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    if (status == 200 && resp.payload) {
        char p[512] = {0};
        if (fsp_json_get_str((const char *)resp.payload, "path", p, sizeof(p)) == 0) {
            snprintf(out_path, out_size, "%s", p);
            snprintf(cli->current_dir, sizeof(cli->current_dir), "%s", p);
        }
    }
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_cd(fsp_client_t *cli, const char *path) {
    if (!cli || !cli->is_connected || !path)
        return -1;

    char payload[640];
    if (build_token_path_payload(cli, path, payload, sizeof(payload)) != 0)
        return -1;

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_DIR_CHANGE, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    if (status == 200) {
        char resolved[FSP_PATH_MAX] = {0};
        if (resp.payload &&
            fsp_json_get_str((const char *)resp.payload, "path", resolved, sizeof(resolved)) == 0 &&
            resolved[0] != '\0') {
            snprintf(cli->current_dir, sizeof(cli->current_dir), "%s", resolved);
        } else {
            snprintf(cli->current_dir, sizeof(cli->current_dir), "%s", path);
        }
    }
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_mkdir(fsp_client_t *cli, const char *path) {
    if (!cli || !cli->is_connected || !path)
        return -1;

    char payload[640];
    if (build_token_path_payload(cli, path, payload, sizeof(payload)) != 0)
        return -1;

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_DIR_MKDIR, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_delete(fsp_client_t *cli, const char *path) {
    if (!cli || !cli->is_connected || !path)
        return -1;

    char payload[640];
    if (build_token_path_payload(cli, path, payload, sizeof(payload)) != 0)
        return -1;

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_FS_DELETE, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_rename(fsp_client_t *cli, const char *path, const char *new_name) {
    if (!cli || !cli->is_connected || !path || !new_name)
        return -1;

    char payload[1024];
    char p_esc[512], n_esc[256];
    if (json_escape_checked(cli, path, p_esc, sizeof(p_esc), "Path too long") != 0 ||
        json_escape_checked(cli, new_name, n_esc, sizeof(n_esc), "New name too long") != 0)
        return -1;
    int n =
        snprintf(payload, sizeof(payload), "{\"token\":\"%s\",\"path\":\"%s\",\"new_name\":\"%s\"}",
                 cli->token, p_esc, n_esc);
    if (n < 0 || (size_t)n >= sizeof(payload)) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Rename payload too large");
        return -1;
    }

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_FS_RENAME, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    fsp_frame_free(&resp);
    return status;
}

static const char *conflict_mode_str(fsp_conflict_mode_t conflict) {
    switch (conflict) {
        case FSP_CONFLICT_OVERWRITE:
            return "overwrite";
        case FSP_CONFLICT_RENAME:
            return "rename";
        case FSP_CONFLICT_FAIL:
        default:
            return NULL;
    }
}

static int build_src_dst_payload(fsp_client_t *cli, const char *src_path, const char *dest_path,
                                 fsp_conflict_mode_t conflict, char *payload, size_t payload_size) {
    char s_esc[512], d_esc[512];
    if (json_escape_checked(cli, src_path, s_esc, sizeof(s_esc), "Source path too long") != 0 ||
        json_escape_checked(cli, dest_path, d_esc, sizeof(d_esc), "Destination path too long") != 0)
        return -1;
    const char *cf = conflict_mode_str(conflict);
    int n;
    if (cf) {
        n = snprintf(payload, payload_size,
                     "{\"token\":\"%s\",\"path\":\"%s\",\"dest_path\":\"%s\",\"conflict\":\"%s\"}",
                     cli->token, s_esc, d_esc, cf);
    } else {
        n = snprintf(payload, payload_size,
                     "{\"token\":\"%s\",\"path\":\"%s\",\"dest_path\":\"%s\"}", cli->token, s_esc,
                     d_esc);
    }
    if (n < 0 || (size_t)n >= payload_size) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Request payload too large");
        return -1;
    }
    return 0;
}

int fsp_client_move_ex(fsp_client_t *cli, const char *src_path, const char *dest_path,
                       fsp_conflict_mode_t conflict, char *out_path, size_t out_path_size) {
    if (out_path && out_path_size > 0)
        out_path[0] = '\0';
    if (!cli || !cli->is_connected || !src_path || !dest_path)
        return -1;

    char payload[1344];
    if (build_src_dst_payload(cli, src_path, dest_path, conflict, payload, sizeof(payload)) != 0)
        return -1;

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_FS_MOVE, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    if (status == (int)FSP_STATUS_OK && out_path && out_path_size > 0) {
        if (!resp.payload ||
            fsp_json_get_str((const char *)resp.payload, "path", out_path, out_path_size) != 0) {
            snprintf(out_path, out_path_size, "%s", dest_path);
        }
    }
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_move(fsp_client_t *cli, const char *src_path, const char *dest_path) {
    return fsp_client_move_ex(cli, src_path, dest_path, FSP_CONFLICT_FAIL, NULL, 0);
}

int fsp_client_copy_ex(fsp_client_t *cli, const char *src_path, const char *dest_path,
                       fsp_conflict_mode_t conflict, size_t *out_copied, size_t *out_skipped,
                       char *out_path, size_t out_path_size) {
    if (out_copied)
        *out_copied = 0;
    if (out_skipped)
        *out_skipped = 0;
    if (out_path && out_path_size > 0)
        out_path[0] = '\0';
    if (!cli || !cli->is_connected || !src_path || !dest_path)
        return -1;

    char payload[1344];
    if (build_src_dst_payload(cli, src_path, dest_path, conflict, payload, sizeof(payload)) != 0)
        return -1;

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_FS_COPY, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    if ((status == (int)FSP_STATUS_CREATED || status == (int)FSP_STATUS_OK) && resp.payload) {
        long long v = 0;
        if (out_copied && fsp_json_get_int((const char *)resp.payload, "copied", &v) == 0 && v >= 0)
            *out_copied = (size_t)v;
        if (out_skipped && fsp_json_get_int((const char *)resp.payload, "skipped", &v) == 0 &&
            v >= 0)
            *out_skipped = (size_t)v;
        if (out_path && out_path_size > 0 &&
            fsp_json_get_str((const char *)resp.payload, "path", out_path, out_path_size) != 0) {
            snprintf(out_path, out_path_size, "%s", dest_path);
        }
    }
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_copy(fsp_client_t *cli, const char *src_path, const char *dest_path,
                    size_t *out_copied, size_t *out_skipped) {
    return fsp_client_copy_ex(cli, src_path, dest_path, FSP_CONFLICT_FAIL, out_copied, out_skipped,
                              NULL, 0);
}

/* ============================================================================
 * 4. Truyền Tệp 64 KB (Upload / Download + CRC32 + .part Hygiene)
 * ============================================================================ */

int fsp_client_upload_file(fsp_client_t *cli, const char *local_path, const char *remote_path,
                           fsp_progress_cb cb, void *userdata) {
    if (!cli || !cli->is_connected || !local_path || !remote_path)
        return -1;

    int result = -1;
    FILE *fp = NULL;
    uint8_t *frame_buf = NULL;

    struct stat st_local;
    if (stat(local_path, &st_local) != 0 || !S_ISREG(st_local.st_mode)) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Cannot open local file");
        goto cleanup;
    }
    uint64_t file_size = (uint64_t)st_local.st_size;

    char payload[768];
    char p_esc[512];
    if (json_escape_checked(cli, remote_path, p_esc, sizeof(p_esc), "Remote path too long") != 0)
        goto cleanup;
    int pn = snprintf(payload, sizeof(payload), "{\"token\":\"%s\",\"path\":\"%s\",\"size\":%llu}",
                      cli->token, p_esc, (unsigned long long)file_size);
    if (pn < 0 || (size_t)pn >= sizeof(payload)) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Upload payload too large");
        goto cleanup;
    }

    fp = fopen(local_path, "rb");
    if (!fp) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Cannot read local file");
        goto cleanup;
    }

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_FILE_UPLOAD_REQ, payload, &resp) != 0)
        goto cleanup;

    int status = parse_status_and_error(cli, &resp);
    if (status != 200 && status != 201) {
        fsp_frame_free(&resp);
        result = status;
        goto cleanup;
    }

    char transfer_id[FSP_UUID_MAX_LEN] = {0};
    long long srv_chunk_size = (long long)FSP_DEFAULT_CHUNK_SIZE;
    if (fsp_json_get_str((const char *)resp.payload, "transfer_id", transfer_id,
                         sizeof(transfer_id)) != 0) {
        fsp_frame_free(&resp);
        fsp_client_disconnect(cli);
        goto cleanup;
    }
    fsp_json_get_int((const char *)resp.payload, "chunk_size", &srv_chunk_size);
    fsp_frame_free(&resp);

    size_t chunk_cap = (srv_chunk_size > 0 && srv_chunk_size <= (long long)FSP_DEFAULT_CHUNK_SIZE)
                           ? (size_t)srv_chunk_size
                           : (size_t)FSP_DEFAULT_CHUNK_SIZE;

    frame_buf = malloc(FSP_CHUNK_HEADER_SIZE + chunk_cap);
    if (!frame_buf)
        goto cleanup;

    uint64_t total_chunks = (file_size == 0) ? 0u : ((file_size + chunk_cap - 1u) / chunk_cap);
    size_t sent_total = 0;

    for (uint64_t idx = 0; idx < total_chunks; ++idx) {
        size_t n = fread(frame_buf + FSP_CHUNK_HEADER_SIZE, 1, chunk_cap, fp);
        if (n == 0) {
            fsp_client_disconnect(cli);
            goto cleanup;
        }

        FileChunkHeader hdr;
        memset(&hdr, 0, sizeof(hdr));
        snprintf(hdr.transfer_id, sizeof(hdr.transfer_id), "%s", transfer_id);
        hdr.chunk_index = idx;
        hdr.total_chunks = total_chunks;
        hdr.chunk_size = (uint32_t)n;
        hdr.chunk_crc = fsp_crc32(frame_buf + FSP_CHUNK_HEADER_SIZE, n);

        if (fsp_chunk_header_pack(&hdr, frame_buf) != 0 ||
            fsp_send_frame(cli->fd, (uint8_t)FSP_MSG_FILE_CHUNK, "FILE_CHUNK", frame_buf,
                           (uint32_t)(FSP_CHUNK_HEADER_SIZE + n)) != 0) {
            fsp_client_disconnect(cli);
            goto cleanup;
        }

        sent_total += n;
        if (cb)
            cb(sent_total, (size_t)file_size, userdata);
    }

    char fin_payload[256];
    char tid_esc[128];
    fsp_json_escape(transfer_id, tid_esc, sizeof(tid_esc));
    snprintf(fin_payload, sizeof(fin_payload), "{\"token\":\"%s\",\"transfer_id\":\"%s\"}",
             cli->token, tid_esc);

    if (send_and_recv(cli, FSP_EV_FILE_UPLOAD_FINISH, fin_payload, &resp) != 0)
        goto cleanup;

    result = parse_status_and_error(cli, &resp);
    fsp_frame_free(&resp);
    if (result != 200 && result != 201)
        fsp_client_disconnect(cli);

cleanup:
    if (fp)
        fclose(fp);
    free(frame_buf);
    return result;
}

int fsp_client_download_file(fsp_client_t *cli, const char *remote_path, const char *local_path,
                             fsp_progress_cb cb, void *userdata) {
    if (!cli || !cli->is_connected || !remote_path || !local_path)
        return -1;

    int result = -1;
    FILE *fp = NULL;
    char part_path[1024];
    int part_created = 0;

    int part_n = snprintf(part_path, sizeof(part_path), "%s.part", local_path);
    if (part_n < 0 || (size_t)part_n >= sizeof(part_path))
        return -1;

    char payload[640];
    if (build_token_path_payload(cli, remote_path, payload, sizeof(payload)) != 0)
        goto cleanup;

    /* Open .part BEFORE sending FILE_DOWNLOAD_REQ so local fopen failure never desyncs TCP */
    fp = fopen(part_path, "wb");
    if (!fp) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Cannot create temporary .part file");
        goto cleanup;
    }
    part_created = 1;

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_FILE_DOWNLOAD_REQ, payload, &resp) != 0)
        goto cleanup;

    int status = parse_status_and_error(cli, &resp);
    if (status != 200) {
        fsp_frame_free(&resp);
        result = status;
        goto cleanup;
    }

    long long total_size = 0, total_chunks = 0;
    if (fsp_json_get_int((const char *)resp.payload, "size", &total_size) != 0 ||
        fsp_json_get_int((const char *)resp.payload, "total_chunks", &total_chunks) != 0 ||
        total_size < 0 || total_chunks < 0) {
        fsp_frame_free(&resp);
        fsp_client_disconnect(cli);
        goto cleanup;
    }
    fsp_frame_free(&resp);

    size_t received_total = 0;
    for (uint64_t idx = 0; idx < (uint64_t)total_chunks; ++idx) {
        fsp_frame_t cf;
        if (fsp_recv_frame(cli->fd, &cf) != 0) {
            fsp_client_disconnect(cli);
            goto cleanup;
        }

        if (cf.type != (uint8_t)FSP_MSG_FILE_CHUNK || cf.payload_len < FSP_CHUNK_HEADER_SIZE) {
            fsp_frame_free(&cf);
            fsp_client_disconnect(cli);
            goto cleanup;
        }

        FileChunkHeader hdr;
        if (fsp_chunk_header_unpack(cf.payload, &hdr) != 0 || hdr.chunk_index != idx ||
            cf.payload_len != FSP_CHUNK_HEADER_SIZE + hdr.chunk_size) {
            fsp_frame_free(&cf);
            fsp_client_disconnect(cli);
            goto cleanup;
        }

        const uint8_t *cdata = cf.payload + FSP_CHUNK_HEADER_SIZE;
        uint32_t actual_crc = fsp_crc32(cdata, hdr.chunk_size);
        if (actual_crc != hdr.chunk_crc) {
            snprintf(cli->last_error, sizeof(cli->last_error), "CRC32 mismatch at chunk %llu",
                     (unsigned long long)idx);
            fsp_frame_free(&cf);
            fsp_client_disconnect(cli);
            goto cleanup;
        }

        if (hdr.chunk_size > 0 && fwrite(cdata, 1, hdr.chunk_size, fp) != hdr.chunk_size) {
            fsp_frame_free(&cf);
            fsp_client_disconnect(cli);
            goto cleanup;
        }

        received_total += hdr.chunk_size;
        fsp_frame_free(&cf);

        if (cb)
            cb(received_total, (size_t)total_size, userdata);
    }

    if (received_total != (size_t)total_size) {
        fsp_client_disconnect(cli);
        goto cleanup;
    }

    if (fclose(fp) != 0) {
        fp = NULL;
        goto cleanup;
    }
    fp = NULL;

    if (rename(part_path, local_path) != 0) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Cannot finalize temporary .part file");
        goto cleanup;
    }
    part_created = 0;
    result = 200;

cleanup:
    if (fp)
        fclose(fp);
    if (part_created)
        unlink(part_path);
    return result;
}

/* ============================================================================
 * 5. Truyền Thư mục đệ quy (Manifest + bỏ symlink), Tìm kiếm & Phân Quyền
 * ============================================================================ */

typedef struct {
    fsp_manifest_entry_t *items;
    size_t count;
    size_t cap;
} manifest_vec_t;

static int manifest_vec_push(manifest_vec_t *v, bool is_dir, const char *rel_path, uint64_t size) {
    if (!rel_path || strlen(rel_path) >= sizeof(v->items[0].rel_path))
        return -1;
    if (v->count == v->cap) {
        size_t new_cap = (v->cap == 0) ? 16u : v->cap * 2u;
        fsp_manifest_entry_t *ni = realloc(v->items, new_cap * sizeof(*ni));
        if (!ni)
            return -1;
        v->items = ni;
        v->cap = new_cap;
    }
    fsp_manifest_entry_t *e = &v->items[v->count++];
    memset(e, 0, sizeof(*e));
    e->is_dir = is_dir;
    snprintf(e->rel_path, sizeof(e->rel_path), "%s", rel_path);
    e->size = size;
    return 0;
}

static int walk_local_dir(const char *base_dir, const char *rel_prefix, manifest_vec_t *vec) {
    char cur_dir[1024];
    int cn = (rel_prefix[0] == '\0')
                 ? snprintf(cur_dir, sizeof(cur_dir), "%s", base_dir)
                 : snprintf(cur_dir, sizeof(cur_dir), "%s/%s", base_dir, rel_prefix);
    if (cn < 0 || (size_t)cn >= sizeof(cur_dir))
        return -1;

    DIR *d = opendir(cur_dir);
    if (!d)
        return -1;

    struct dirent *ent;
    int rc = 0;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;

        char rel[512];
        int rn = (rel_prefix[0] == '\0')
                     ? snprintf(rel, sizeof(rel), "%s", ent->d_name)
                     : snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, ent->d_name);
        if (rn < 0 || (size_t)rn >= sizeof(rel)) {
            rc = -1;
            break;
        }

        char full[1024];
        int fn = snprintf(full, sizeof(full), "%s/%s", base_dir, rel);
        if (fn < 0 || (size_t)fn >= sizeof(full)) {
            rc = -1;
            break;
        }

        struct stat st;
        if (lstat(full, &st) != 0)
            continue;
        /* Bỏ qua symlink để chống thoát sandbox (SRS FR-4 / SDD) */
        if (S_ISLNK(st.st_mode))
            continue;

        if (S_ISDIR(st.st_mode)) {
            if (manifest_vec_push(vec, true, rel, 0) != 0 ||
                walk_local_dir(base_dir, rel, vec) != 0) {
                rc = -1;
                break;
            }
        } else if (S_ISREG(st.st_mode)) {
            if (manifest_vec_push(vec, false, rel, (uint64_t)st.st_size) != 0) {
                rc = -1;
                break;
            }
        }
    }
    closedir(d);
    return rc;
}

static int trim_trailing_slashes(const char *path, char *out, size_t out_size) {
    if (!path || !out || out_size == 0 || path[0] == '\0')
        return -1;
    size_t len = strlen(path);
    while (len > 1u && path[len - 1u] == '/')
        --len;
    if (len >= out_size)
        return -1;
    memcpy(out, path, len);
    out[len] = '\0';
    return 0;
}

static int join_clean_path(const char *base, const char *rel, char *out, size_t out_size) {
    if (!base || !rel || !out || out_size == 0 || base[0] == '\0')
        return -1;
    size_t blen = strlen(base);
    while (blen > 1u && base[blen - 1u] == '/')
        --blen;
    size_t sep = (blen == 1u && base[0] == '/') ? 0u : 1u;
    size_t rlen = strlen(rel);
    if (blen + sep + rlen >= out_size)
        return -1;
    memcpy(out, base, blen);
    if (sep)
        out[blen] = '/';
    memcpy(out + blen + sep, rel, rlen + 1u);
    return 0;
}

int fsp_client_upload_folder(fsp_client_t *cli, const char *local_dir, const char *remote_dir,
                             fsp_progress_cb cb, void *userdata) {
    if (!cli || !cli->is_connected || !local_dir || !remote_dir)
        return -1;

    int result = -1;
    manifest_vec_t vec = {NULL, 0, 0};
    char *payload = NULL;
    char clean_local[1024], clean_remote[FSP_PATH_MAX];

    if (trim_trailing_slashes(local_dir, clean_local, sizeof(clean_local)) != 0 ||
        trim_trailing_slashes(remote_dir, clean_remote, sizeof(clean_remote)) != 0)
        goto cleanup;

    if (walk_local_dir(clean_local, "", &vec) != 0) {
        snprintf(cli->last_error, sizeof(cli->last_error),
                 "Cannot read local folder or relative path exceeds limit");
        goto cleanup;
    }

    for (size_t i = 0; i < vec.count; ++i) {
        char chk_local[1024], chk_remote[FSP_PATH_MAX];
        if (join_clean_path(clean_local, vec.items[i].rel_path, chk_local, sizeof(chk_local)) !=
                0 ||
            join_clean_path(clean_remote, vec.items[i].rel_path, chk_remote, sizeof(chk_remote)) !=
                0) {
            snprintf(cli->last_error, sizeof(cli->last_error),
                     "Folder item path exceeds maximum length");
            goto cleanup;
        }
    }

    size_t buf_cap = 1536u + vec.count * 600u;
    if (buf_cap > FSP_BUFFER_SIZE)
        buf_cap = FSP_BUFFER_SIZE;
    payload = malloc(buf_cap);
    if (!payload)
        goto cleanup;

    char p_esc[1024];
    if (fsp_json_escape(clean_remote, p_esc, sizeof(p_esc)) >= sizeof(p_esc))
        goto cleanup;
    int n = snprintf(payload, buf_cap, "{\"token\":\"%s\",\"path\":\"%s\"}", cli->token, p_esc);
    if (n < 0 || (size_t)n >= buf_cap)
        goto cleanup;
    size_t used = (size_t)n;

    for (size_t i = 0; i < vec.count; ++i) {
        int wn;
        if (vec.items[i].is_dir) {
            wn = snprintf(payload + used, buf_cap - used, "\nd\t%s", vec.items[i].rel_path);
        } else {
            wn = snprintf(payload + used, buf_cap - used, "\nf\t%s\t%llu", vec.items[i].rel_path,
                          (unsigned long long)vec.items[i].size);
        }
        if (wn < 0 || used + (size_t)wn >= buf_cap)
            goto cleanup;
        used += (size_t)wn;
    }

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_FOLDER_UPLOAD_REQ, payload, &resp) != 0)
        goto cleanup;

    int status = parse_status_and_error(cli, &resp);
    fsp_frame_free(&resp);
    if (status != 200 && status != 201) {
        result = status;
        goto cleanup;
    }

    for (size_t i = 0; i < vec.count; ++i) {
        if (vec.items[i].is_dir)
            continue;
        char full_local[1024], full_remote[FSP_PATH_MAX];
        if (join_clean_path(clean_local, vec.items[i].rel_path, full_local, sizeof(full_local)) !=
                0 ||
            join_clean_path(clean_remote, vec.items[i].rel_path, full_remote,
                            sizeof(full_remote)) != 0)
            goto cleanup;
        int fst = fsp_client_upload_file(cli, full_local, full_remote, cb, userdata);
        if (fst != 200 && fst != 201) {
            result = fst;
            goto cleanup;
        }
    }

    result = status;

cleanup:
    free(payload);
    free(vec.items);
    return result;
}

int fsp_client_download_folder(fsp_client_t *cli, const char *remote_dir, const char *local_dir,
                               fsp_progress_cb cb, void *userdata, size_t *out_skipped) {
    if (!cli || !cli->is_connected || !remote_dir || !local_dir)
        return -1;
    if (out_skipped)
        *out_skipped = 0;

    int result = -1;
    fsp_manifest_entry_t *entries = NULL;
    fsp_frame_t resp;
    memset(&resp, 0, sizeof(resp));
    char clean_remote[FSP_PATH_MAX], clean_local[1024];

    if (trim_trailing_slashes(remote_dir, clean_remote, sizeof(clean_remote)) != 0 ||
        trim_trailing_slashes(local_dir, clean_local, sizeof(clean_local)) != 0)
        goto cleanup;

    char payload[1280];
    char p_esc[1024];
    if (fsp_json_escape(clean_remote, p_esc, sizeof(p_esc)) >= sizeof(p_esc))
        goto cleanup;
    int pn =
        snprintf(payload, sizeof(payload), "{\"token\":\"%s\",\"path\":\"%s\"}", cli->token, p_esc);
    if (pn < 0 || (size_t)pn >= sizeof(payload))
        goto cleanup;

    if (send_and_recv(cli, FSP_EV_FOLDER_DOWNLOAD_REQ, payload, &resp) != 0)
        goto cleanup;

    int status = parse_status_and_error(cli, &resp);
    if (status != 200) {
        result = status;
        goto cleanup;
    }

    long long skipped = 0;
    fsp_json_get_int((const char *)resp.payload, "skipped", &skipped);
    if (out_skipped && skipped >= 0)
        *out_skipped = (size_t)skipped;

    const char *tsv = find_tsv_body(&resp);
    size_t max_entries = 1024u;
    entries = malloc(max_entries * sizeof(*entries));
    if (!entries)
        goto cleanup;

    size_t count = 0;
    if (tsv && fsp_client_parse_manifest_tsv(tsv, entries, max_entries, &count) != 0)
        goto cleanup;

    fsp_frame_free(&resp);

    /* Validate entire manifest fail-closed BEFORE creating local dirs or requesting files */
    for (size_t i = 0; i < count; ++i) {
        char chk_local[1024], chk_remote[FSP_PATH_MAX];
        if (!is_safe_rel_path(entries[i].rel_path) ||
            join_clean_path(clean_local, entries[i].rel_path, chk_local, sizeof(chk_local)) != 0 ||
            (!entries[i].is_dir && join_clean_path(clean_remote, entries[i].rel_path, chk_remote,
                                                   sizeof(chk_remote)) != 0)) {
            snprintf(cli->last_error, sizeof(cli->last_error),
                     "Unsafe or oversized path in folder manifest");
            goto cleanup;
        }
    }

    if (mkdir_p(clean_local) != 0)
        goto cleanup;

    /* Tạo thư mục con trước */
    for (size_t i = 0; i < count; ++i) {
        if (!entries[i].is_dir)
            continue;
        if (!is_safe_rel_path(entries[i].rel_path))
            goto cleanup;
        char full_local[1024];
        if (join_clean_path(clean_local, entries[i].rel_path, full_local, sizeof(full_local)) !=
                0 ||
            mkdir_p(full_local) != 0)
            goto cleanup;
    }

    /* Tải từng tệp */
    for (size_t i = 0; i < count; ++i) {
        if (entries[i].is_dir)
            continue;
        if (!is_safe_rel_path(entries[i].rel_path))
            goto cleanup;
        char full_local[1024], full_remote[FSP_PATH_MAX];
        if (join_clean_path(clean_local, entries[i].rel_path, full_local, sizeof(full_local)) !=
                0 ||
            join_clean_path(clean_remote, entries[i].rel_path, full_remote, sizeof(full_remote)) !=
                0)
            goto cleanup;
        int fst = fsp_client_download_file(cli, full_remote, full_local, cb, userdata);
        if (fst != 200) {
            result = fst;
            goto cleanup;
        }
    }

    result = 200;

cleanup:
    fsp_frame_free(&resp);
    free(entries);
    return result;
}

int fsp_client_search(fsp_client_t *cli, const char *keyword, const char *ext,
                      fsp_search_entry_t *out_entries, size_t max_entries, size_t *out_count) {
    if (!cli || !cli->is_connected || !keyword || !out_count || (max_entries > 0 && !out_entries))
        return -1;
    *out_count = 0;

    char payload[512];
    char kw_esc[256];
    if (json_escape_checked(cli, keyword, kw_esc, sizeof(kw_esc), "Search keyword too long") != 0)
        return -1;
    int n;
    if (ext && ext[0] != '\0') {
        char ext_esc[64];
        if (json_escape_checked(cli, ext, ext_esc, sizeof(ext_esc), "Search extension too long") !=
            0)
            return -1;
        n = snprintf(payload, sizeof(payload),
                     "{\"token\":\"%s\",\"keyword\":\"%s\",\"ext\":\"%s\"}", cli->token, kw_esc,
                     ext_esc);
    } else {
        n = snprintf(payload, sizeof(payload), "{\"token\":\"%s\",\"keyword\":\"%s\"}", cli->token,
                     kw_esc);
    }
    if (n < 0 || (size_t)n >= sizeof(payload)) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Search payload too large");
        return -1;
    }

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_SEARCH_QUERY, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    if (status == 200) {
        const char *tsv = find_tsv_body(&resp);
        if (tsv && fsp_client_parse_search_tsv(tsv, out_entries, max_entries, out_count) != 0) {
            fsp_frame_free(&resp);
            return -1;
        }
    }
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_get_perm(fsp_client_t *cli, const char *path, fsp_perm_info_t *out_info) {
    if (!cli || !cli->is_connected || !path || !out_info)
        return -1;
    memset(out_info, 0, sizeof(*out_info));

    char payload[640];
    if (build_token_path_payload(cli, path, payload, sizeof(payload)) != 0)
        return -1;

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_PERM_GET, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    if (status == 200 && resp.payload) {
        long long owner_id = 0, group_id = 0, perm_bits = 0, level = 0;
        fsp_json_get_int((const char *)resp.payload, "owner_id", &owner_id);
        fsp_json_get_int((const char *)resp.payload, "group_id", &group_id);
        fsp_json_get_int((const char *)resp.payload, "perm_bits", &perm_bits);
        fsp_json_get_int((const char *)resp.payload, "sharing_level", &level);
        fsp_json_get_str((const char *)resp.payload, "owner", out_info->owner,
                         sizeof(out_info->owner));
        out_info->owner_id = (uint32_t)owner_id;
        out_info->group_id = (uint32_t)group_id;
        out_info->perm_bits = (uint16_t)perm_bits;
        out_info->sharing_level = (fsp_sharing_level_t)level;
        bool can_sh = false;
        if (fsp_json_get_bool((const char *)resp.payload, "can_share", &can_sh) == 0)
            out_info->can_share = can_sh;

        const char *tsv = find_tsv_body(&resp);
        if (tsv && fsp_client_parse_share_list_tsv(tsv, out_info->share_list, FSP_CLIENT_MAX_SHARES,
                                                   &out_info->share_count) != 0) {
            fsp_frame_free(&resp);
            return -1;
        }
    }
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_set_perm(fsp_client_t *cli, const char *path, const char *mode, const char *level,
                        bool recursive) {
    if (!cli || !cli->is_connected || !path)
        return -1;

    unsigned int perm_bits = FSP_DEFAULT_FILE_PERM;
    if (mode && mode[0] != '\0') {
        char *end = NULL;
        unsigned long parsed = strtoul(mode, &end, 8);
        if (mode[0] < '0' || mode[0] > '7' || end == mode || *end != '\0' || parsed > 0777u) {
            snprintf(cli->last_error, sizeof(cli->last_error), "Invalid octal permission mode");
            return -1;
        }
        perm_bits = (unsigned int)parsed;
    }

    char payload[768];
    char p_esc[512];
    if (json_escape_checked(cli, path, p_esc, sizeof(p_esc), "Path too long") != 0)
        return -1;
    int pn;
    if (level && level[0] != '\0') {
        char lvl_esc[32];
        if (json_escape_checked(cli, level, lvl_esc, sizeof(lvl_esc), "Sharing level too long") !=
            0)
            return -1;
        pn = snprintf(
            payload, sizeof(payload),
            "{\"token\":\"%s\",\"path\":\"%s\",\"perm_bits\":%u,\"level\":\"%s\",\"recursive\":%s}",
            cli->token, p_esc, perm_bits, lvl_esc, recursive ? "true" : "false");
    } else {
        pn = snprintf(payload, sizeof(payload),
                      "{\"token\":\"%s\",\"path\":\"%s\",\"perm_bits\":%u,\"recursive\":%s}",
                      cli->token, p_esc, perm_bits, recursive ? "true" : "false");
    }
    if (pn < 0 || (size_t)pn >= sizeof(payload)) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Permission payload too large");
        return -1;
    }

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_PERM_SET, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_parse_share_list_tsv(const char *tsv, fsp_share_entry_t *out, size_t max_out,
                                    size_t *out_count) {
    if (!out_count || (max_out > 0 && !out))
        return -1;
    *out_count = 0;
    if (!tsv || tsv[0] == '\0')
        return 0;

    const char *p = tsv;
    while (*p && *out_count < max_out) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 0) {
            char line[256];
            if (len >= sizeof(line))
                return -1;
            memcpy(line, p, len);
            if (len > 0 && line[len - 1] == '\r')
                line[len - 1] = '\0';
            else
                line[len] = '\0';

            char *cols[3];
            if (split_tabs(line, cols, 3) < 2)
                return -1;

            size_t ulen = strlen(cols[0]);
            if (ulen == 0 || ulen >= sizeof(out[*out_count].username))
                return -1;

            char *end = NULL;
            unsigned long mask = strtoul(cols[1], &end, 10);
            if (end == cols[1] || *end != '\0' || mask == 0 || mask > 7u)
                return -1;

            fsp_share_entry_t *e = &out[*out_count];
            memset(e, 0, sizeof(*e));
            memcpy(e->username, cols[0], ulen + 1u);
            e->mask = (uint8_t)mask;
            (*out_count)++;
        }
        if (!nl)
            break;
        p = nl + 1;
    }
    return 0;
}

int fsp_client_grant_perm_ex(fsp_client_t *cli, const char *path, const char *username,
                             uint8_t mask, const char *level, int perm_bits, bool recursive) {
    if (!cli || !cli->is_connected || !path || !username || username[0] == '\0' || mask == 0 ||
        mask > 7u || perm_bits > 0777)
        return -1;

    char payload[1024];
    char p_esc[512], u_esc[128], extra[96] = {0};
    if (json_escape_checked(cli, path, p_esc, sizeof(p_esc), "Path too long") != 0 ||
        json_escape_checked(cli, username, u_esc, sizeof(u_esc), "Username too long") != 0)
        return -1;

    size_t used = 0;
    if (level && level[0] != '\0') {
        char lvl_esc[32];
        if (json_escape_checked(cli, level, lvl_esc, sizeof(lvl_esc), "Sharing level too long") !=
            0)
            return -1;
        int n = snprintf(extra + used, sizeof(extra) - used, "\"level\":\"%s\",", lvl_esc);
        if (n < 0 || (size_t)n >= sizeof(extra) - used)
            return -1;
        used += (size_t)n;
    }
    if (perm_bits >= 0) {
        int n = snprintf(extra + used, sizeof(extra) - used, "\"perm_bits\":%u,",
                         (unsigned int)perm_bits);
        if (n < 0 || (size_t)n >= sizeof(extra) - used)
            return -1;
    }

    int pn =
        snprintf(payload, sizeof(payload),
                 "{\"token\":\"%s\",\"path\":\"%s\",%s\"grant_user\":\"%s\","
                 "\"grant_mask\":%u,\"recursive\":%s}",
                 cli->token, p_esc, extra, u_esc, (unsigned int)mask, recursive ? "true" : "false");
    if (pn < 0 || (size_t)pn >= sizeof(payload)) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Grant payload too large");
        return -1;
    }

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_PERM_SET, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    fsp_frame_free(&resp);
    return status;
}

int fsp_client_grant_perm_with_level(fsp_client_t *cli, const char *path, const char *username,
                                     uint8_t mask, const char *level, bool recursive) {
    return fsp_client_grant_perm_ex(cli, path, username, mask, level, -1, recursive);
}

int fsp_client_grant_perm(fsp_client_t *cli, const char *path, const char *username, uint8_t mask,
                          bool recursive) {
    return fsp_client_grant_perm_with_level(cli, path, username, mask, NULL, recursive);
}

int fsp_client_revoke_perm(fsp_client_t *cli, const char *path, const char *username,
                           bool recursive) {
    if (!cli || !cli->is_connected || !path || !username || username[0] == '\0')
        return -1;

    char payload[896];
    char p_esc[512], u_esc[128];
    if (json_escape_checked(cli, path, p_esc, sizeof(p_esc), "Path too long") != 0 ||
        json_escape_checked(cli, username, u_esc, sizeof(u_esc), "Username too long") != 0)
        return -1;
    int pn = snprintf(payload, sizeof(payload),
                      "{\"token\":\"%s\",\"path\":\"%s\",\"revoke_user\":\"%s\",\"recursive\":%s}",
                      cli->token, p_esc, u_esc, recursive ? "true" : "false");
    if (pn < 0 || (size_t)pn >= sizeof(payload)) {
        snprintf(cli->last_error, sizeof(cli->last_error), "Revoke payload too large");
        return -1;
    }

    fsp_frame_t resp;
    if (send_and_recv(cli, FSP_EV_PERM_SET, payload, &resp) != 0)
        return -1;

    int status = parse_status_and_error(cli, &resp);
    fsp_frame_free(&resp);
    return status;
}
