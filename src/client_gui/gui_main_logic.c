#include "client/gui_main_logic.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int ci_strcmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb)
            return ca - cb;
        ++a;
        ++b;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int cmp_local_entry(const void *pa, const void *pb) {
    const gui_local_entry_t *a = (const gui_local_entry_t *)pa;
    const gui_local_entry_t *b = (const gui_local_entry_t *)pb;
    if (a->is_dir != b->is_dir)
        return a->is_dir ? -1 : 1;
    int c = ci_strcmp(a->name, b->name);
    if (c != 0)
        return c;
    return strcmp(a->name, b->name);
}

void gui_main_state_init(gui_main_state_t *st, const char *local_cwd, const char *remote_cwd) {
    if (!st)
        return;
    memset(st, 0, sizeof(*st));
    snprintf(st->local_cwd, sizeof(st->local_cwd), "%s",
             (local_cwd && local_cwd[0] != '\0') ? local_cwd : "/");
    snprintf(st->remote_cwd, sizeof(st->remote_cwd), "%s",
             (remote_cwd && remote_cwd[0] != '\0') ? remote_cwd : "/");
}

bool gui_main_begin_nav(gui_main_state_t *st, client_cmd_type_t cmd_type, uint64_t req_id) {
    if (!st || st->nav_busy || req_id == 0)
        return false;
    if (cmd_type == CMD_LIST) {
        st->nav_busy = true;
        st->list_req_id = req_id;
        return true;
    }
    if (cmd_type == CMD_CD || cmd_type == CMD_PWD) {
        st->nav_busy = true;
        st->cd_req_id = req_id;
        return true;
    }
    return false;
}

bool gui_main_begin_op(gui_main_state_t *st, uint64_t req_id) {
    if (!st || st->op_busy || req_id == 0)
        return false;
    st->op_busy = true;
    st->op_req_id = req_id;
    return true;
}

gui_main_outcome_t gui_main_handle_event(gui_main_state_t *st, const client_net_event_t *ev,
                                         char *out_err, size_t out_err_size) {
    if (out_err && out_err_size > 0)
        out_err[0] = '\0';
    if (!st || !ev || ev->ev_type != CLIENT_EV_RESULT)
        return GUI_MAIN_EV_NONE;

    bool matched_list = (st->list_req_id != 0 && ev->req_id == st->list_req_id);
    bool matched_cd = (st->cd_req_id != 0 && ev->req_id == st->cd_req_id);
    bool matched_op = (st->op_req_id != 0 && ev->req_id == st->op_req_id);

    if (!matched_list && !matched_cd && !matched_op)
        return GUI_MAIN_EV_NONE;

    if (matched_list) {
        st->list_req_id = 0;
        st->nav_busy = false;
    }
    if (matched_cd) {
        st->cd_req_id = 0;
        st->nav_busy = false;
    }
    if (matched_op) {
        st->op_req_id = 0;
        st->op_busy = false;
    }

    if (ev->status == (int)FSP_STATUS_UNAUTHORIZED) {
        gui_main_format_error(ev->cmd_type, ev->status, ev->message, out_err, out_err_size);
        return GUI_MAIN_EV_SESSION_EXPIRED;
    }

    bool ok = (ev->status == (int)FSP_STATUS_OK || ev->status == (int)FSP_STATUS_CREATED ||
               ev->status == 0);
    if (!ok) {
        gui_main_format_error(ev->cmd_type, ev->status, ev->message, out_err, out_err_size);
        return GUI_MAIN_EV_ERROR;
    }

    if (matched_list) {
        if (ev->path[0] != '\0') {
            snprintf(st->remote_cwd, sizeof(st->remote_cwd), "%s", ev->path);
        }
        return GUI_MAIN_EV_REMOTE_LIST_OK;
    }

    if (matched_cd) {
        if (ev->path[0] != '\0') {
            snprintf(st->remote_cwd, sizeof(st->remote_cwd), "%s", ev->path);
        }
        return GUI_MAIN_EV_REMOTE_CD_OK;
    }

    if (ev->cmd_type == CMD_DOWNLOAD || ev->cmd_type == CMD_DOWNLOAD_DIR) {
        return GUI_MAIN_EV_OP_OK_REFRESH_LOCAL;
    }
    return GUI_MAIN_EV_OP_OK_REFRESH_REMOTE;
}

int gui_local_list_dir(const char *dir_path, gui_local_entry_t *out, size_t max_out,
                       size_t *out_count) {
    if (out_count)
        *out_count = 0;
    if (!dir_path || dir_path[0] == '\0' || !out || max_out == 0)
        return -1;

    DIR *dir = opendir(dir_path);
    if (!dir)
        return -1;

    size_t count = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        if (count >= max_out)
            break;

        char full[GUI_PATH_MAX * 2];
        size_t dlen = strlen(dir_path);
        if (dlen > 0 && dir_path[dlen - 1] == '/') {
            snprintf(full, sizeof(full), "%s%s", dir_path, ent->d_name);
        } else {
            snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        }

        struct stat st;
        if (stat(full, &st) != 0)
            continue;

        gui_local_entry_t *dst = &out[count];
        memset(dst, 0, sizeof(*dst));
        snprintf(dst->name, sizeof(dst->name), "%s", ent->d_name);
        dst->is_dir = S_ISDIR(st.st_mode);
        dst->size = dst->is_dir ? 0u : (uint64_t)st.st_size;
        ++count;
    }

    closedir(dir);

    if (count > 1) {
        qsort(out, count, sizeof(*out), cmp_local_entry);
    }
    if (out_count)
        *out_count = count;
    return 0;
}

void gui_path_parent(const char *path, char *out, size_t out_size) {
    if (!out || out_size == 0)
        return;
    if (!path || path[0] == '\0') {
        snprintf(out, out_size, "/");
        return;
    }

    char tmp[GUI_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') {
        tmp[--len] = '\0';
    }

    if (strcmp(tmp, "/") == 0) {
        snprintf(out, out_size, "/");
        return;
    }

    char *slash = strrchr(tmp, '/');
    if (!slash || slash == tmp) {
        snprintf(out, out_size, "/");
    } else {
        *slash = '\0';
        snprintf(out, out_size, "%s", tmp);
    }
}

void gui_path_join(const char *base, const char *name, char *out, size_t out_size) {
    if (!out || out_size == 0)
        return;
    if (!base || base[0] == '\0')
        base = "/";
    if (!name || name[0] == '\0') {
        snprintf(out, out_size, "%s", base);
        return;
    }

    while (*name == '/')
        ++name;

    size_t blen = strlen(base);
    if (blen > 0 && base[blen - 1] == '/') {
        snprintf(out, out_size, "%s%s", base, name);
    } else {
        snprintf(out, out_size, "%s/%s", base, name);
    }
}

void gui_path_basename(const char *path, char *out, size_t out_size) {
    if (!out || out_size == 0)
        return;
    if (!path || path[0] == '\0') {
        out[0] = '\0';
        return;
    }

    char tmp[GUI_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') {
        tmp[--len] = '\0';
    }
    if (strcmp(tmp, "/") == 0) {
        snprintf(out, out_size, "/");
        return;
    }
    const char *slash = strrchr(tmp, '/');
    snprintf(out, out_size, "%s", slash ? (slash + 1) : tmp);
}

void gui_format_size(bool is_dir, uint64_t size, char *out, size_t out_size) {
    if (!out || out_size == 0)
        return;
    if (is_dir) {
        snprintf(out, out_size, "--");
        return;
    }
    if (size < 1024u) {
        snprintf(out, out_size, "%llu B", (unsigned long long)size);
    } else if (size < 1024u * 1024u) {
        snprintf(out, out_size, "%.1f KB", (double)size / 1024.0);
    } else if (size < 1024ull * 1024ull * 1024ull) {
        snprintf(out, out_size, "%.1f MB", (double)size / (1024.0 * 1024.0));
    } else {
        snprintf(out, out_size, "%.2f GB", (double)size / (1024.0 * 1024.0 * 1024.0));
    }
}

void gui_format_perm_str(uint16_t perm_bits, char out[10]) {
    if (!out)
        return;
    out[0] = (perm_bits & 0400u) ? 'r' : '-';
    out[1] = (perm_bits & 0200u) ? 'w' : '-';
    out[2] = (perm_bits & 0100u) ? 's' : '-';
    out[3] = (perm_bits & 0040u) ? 'r' : '-';
    out[4] = (perm_bits & 0020u) ? 'w' : '-';
    out[5] = (perm_bits & 0010u) ? 's' : '-';
    out[6] = (perm_bits & 0004u) ? 'r' : '-';
    out[7] = (perm_bits & 0002u) ? 'w' : '-';
    out[8] = (perm_bits & 0001u) ? 's' : '-';
    out[9] = '\0';
}

const char *gui_format_sharing_level(int level) {
    switch (level) {
        case FSP_LEVEL_SHARED:
            return "SHR";
        case FSP_LEVEL_PUBLIC:
            return "PUB";
        case FSP_LEVEL_PRIVATE:
        default:
            return "PRV";
    }
}

void gui_main_format_error(client_cmd_type_t cmd_type, int status, const char *server_msg,
                           char *out_msg, size_t out_size) {
    if (!out_msg || out_size == 0)
        return;

    const char *detail = (server_msg && server_msg[0] != '\0') ? server_msg : NULL;
    switch (status) {
        case -1:
            if (detail) {
                snprintf(out_msg, out_size, "Lỗi kết nối hoặc I/O: %s", detail);
            } else {
                snprintf(out_msg, out_size, "Mất kết nối máy chủ hoặc lỗi đọc/ghi tệp.");
            }
            break;
        case FSP_STATUS_BAD_REQUEST:
            snprintf(out_msg, out_size, "Yêu cầu không hợp lệ (400)%s%s.", detail ? ": " : "",
                     detail ? detail : "");
            break;
        case FSP_STATUS_UNAUTHORIZED:
            snprintf(out_msg, out_size,
                     "Phiên đăng nhập đã hết hạn (401). Vui lòng đăng nhập lại.");
            break;
        case FSP_STATUS_FORBIDDEN:
            if (cmd_type == CMD_PERM_SET || cmd_type == CMD_PERM_GET) {
                snprintf(out_msg, out_size,
                         "Không có quyền thay đổi/xem phân quyền mục này (403).");
            } else {
                snprintf(out_msg, out_size, "Bạn không có quyền thực hiện thao tác này (403)%s%s.",
                         detail ? ": " : "", detail ? detail : "");
            }
            break;
        case FSP_STATUS_NOT_FOUND:
            snprintf(out_msg, out_size, "Không tìm thấy tệp hoặc thư mục (404).");
            break;
        case FSP_STATUS_CONFLICT:
            snprintf(out_msg, out_size, "Tệp hoặc thư mục đã tồn tại (409).");
            break;
        case FSP_STATUS_PAYLOAD_TOO_LARGE:
            snprintf(out_msg, out_size, "Kích thước dữ liệu vượt quá giới hạn cho phép (413).");
            break;
        case FSP_STATUS_INTERNAL_SERVER_ERROR:
            snprintf(out_msg, out_size, "Lỗi nội bộ máy chủ (500)%s%s.", detail ? ": " : "",
                     detail ? detail : "");
            break;
        default:
            snprintf(out_msg, out_size, "Thao tác thất bại (mã %d)%s%s.", status,
                     detail ? ": " : "", detail ? detail : "");
            break;
    }
}

static const char *cmd_label(client_cmd_type_t t) {
    switch (t) {
        case CMD_LIST:
            return "DIR_LIST";
        case CMD_CD:
            return "CD";
        case CMD_PWD:
            return "PWD";
        case CMD_MKDIR:
            return "MKDIR";
        case CMD_DELETE:
            return "DELETE";
        case CMD_RENAME:
            return "RENAME";
        case CMD_UPLOAD:
            return "UPLOAD";
        case CMD_DOWNLOAD:
            return "DOWNLOAD";
        case CMD_UPLOAD_DIR:
            return "UPLOAD_DIR";
        case CMD_DOWNLOAD_DIR:
            return "DOWNLOAD_DIR";
        case CMD_SEARCH:
            return "SEARCH";
        case CMD_PERM_GET:
            return "PERM_GET";
        case CMD_PERM_SET:
            return "PERM_SET";
        case CMD_LOGOUT:
            return "LOGOUT";
        default:
            return "CMD";
    }
}

void gui_format_log_line(const client_net_event_t *ev, char *out, size_t out_size) {
    if (!out || out_size == 0)
        return;
    if (!ev) {
        out[0] = '\0';
        return;
    }

    const char *label = cmd_label(ev->cmd_type);
    bool ok = (ev->status == (int)FSP_STATUS_OK || ev->status == (int)FSP_STATUS_CREATED ||
               ev->status == 0);
    if (ok) {
        if (ev->cmd_type == CMD_LIST) {
            snprintf(out, out_size, "> %s %s ... %d OK (%zu mục)", label,
                     ev->path[0] ? ev->path : "", ev->status, ev->dir_count);
        } else if (ev->cmd_type == CMD_SEARCH) {
            snprintf(out, out_size, "> %s ... %d OK (%zu kết quả)", label, ev->status,
                     ev->search_count);
        } else if (ev->cmd_type == CMD_DOWNLOAD_DIR && ev->skipped > 0) {
            snprintf(out, out_size, "> %s ... %d OK (bỏ qua %zu mục thiếu quyền)", label,
                     ev->status, ev->skipped);
        } else {
            snprintf(out, out_size, "> %s ... %d OK", label, ev->status);
        }
    } else {
        char err[200];
        gui_main_format_error(ev->cmd_type, ev->status, ev->message, err, sizeof(err));
        snprintf(out, out_size, "> %s ... Lỗi (%d): %s", label, ev->status, err);
    }
}
