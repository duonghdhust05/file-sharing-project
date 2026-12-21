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
    snprintf(st->remote_home, sizeof(st->remote_home), "%s", st->remote_cwd);
    st->remote_group[0] = '\0';
}

void gui_main_state_set_workspaces(gui_main_state_t *st, const char *home_dir,
                                   const char *group_dir) {
    if (!st)
        return;
    if (home_dir && home_dir[0] != '\0')
        snprintf(st->remote_home, sizeof(st->remote_home), "%s", home_dir);
    if (group_dir && group_dir[0] != '\0')
        snprintf(st->remote_group, sizeof(st->remote_group), "%s", group_dir);
    else
        st->remote_group[0] = '\0';
}

bool gui_main_has_group_workspace(const gui_main_state_t *st) {
    return st != NULL && st->remote_group[0] != '\0';
}

void gui_main_state_reset_pending(gui_main_state_t *st) {
    if (!st)
        return;
    st->nav_busy = false;
    st->op_busy = false;
    st->list_req_id = 0;
    st->cd_req_id = 0;
    st->op_req_id = 0;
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

gui_main_outcome_t gui_main_handle_event_lang(gui_main_state_t *st, const client_net_event_t *ev,
                                              char *out_err, size_t out_err_size, fsp_lang_t lang) {
    if (out_err && out_err_size > 0)
        out_err[0] = '\0';
    if (!st || !ev)
        return GUI_MAIN_EV_NONE;

    if (ev->ev_type == CLIENT_EV_CONN_STATE) {
        switch (ev->conn_state) {
            case CLIENT_CONN_RECONNECTING:
                if (out_err && out_err_size > 0) {
                    snprintf(out_err, out_err_size,
                             fsp_i18n_tr(lang, FSP_MSG_CONN_RECONNECTING_HEADER_FMT),
                             ev->retry_attempt, ev->retry_max,
                             ev->endpoint_host[0] ? ev->endpoint_host : "?",
                             (unsigned)ev->endpoint_port);
                }
                return GUI_MAIN_EV_RECONNECTING;

            case CLIENT_CONN_RECONNECTED:
                if (ev->path[0] != '\0') {
                    snprintf(st->remote_cwd, sizeof(st->remote_cwd), "%s", ev->path);
                }
                return GUI_MAIN_EV_RECONNECTED;

            case CLIENT_CONN_AUTH_FAILED:
                gui_main_state_reset_pending(st);
                if (out_err && out_err_size > 0) {
                    snprintf(out_err, out_err_size, "%s",
                             fsp_i18n_tr(lang, FSP_MSG_CONN_AUTH_FAILED_ERR));
                }
                return GUI_MAIN_EV_CONN_LOST;

            case CLIENT_CONN_DISCONNECTED:
                gui_main_state_reset_pending(st);
                if (out_err && out_err_size > 0) {
                    snprintf(out_err, out_err_size, "%s",
                             fsp_i18n_tr(lang, FSP_MSG_CONN_DISCONNECTED_ERR));
                }
                return GUI_MAIN_EV_CONN_LOST;

            case CLIENT_CONN_NONE:
            default:
                return GUI_MAIN_EV_NONE;
        }
    }

    if (ev->ev_type != CLIENT_EV_RESULT)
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
        gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, out_err, out_err_size,
                                   lang);
        return GUI_MAIN_EV_SESSION_EXPIRED;
    }

    bool ok = (ev->status == (int)FSP_STATUS_OK || ev->status == (int)FSP_STATUS_CREATED ||
               ev->status == 0);
    if (!ok) {
        gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, out_err, out_err_size,
                                   lang);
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

gui_main_outcome_t gui_main_handle_event(gui_main_state_t *st, const client_net_event_t *ev,
                                         char *out_err, size_t out_err_size) {
    return gui_main_handle_event_lang(st, ev, out_err, out_err_size, FSP_LANG_VI);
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

static void trim_trailing_slashes(const char *in, char *out, size_t out_size) {
    snprintf(out, out_size, "%s", (in && in[0]) ? in : "/");
    size_t len = strlen(out);
    while (len > 1 && out[len - 1] == '/') {
        out[--len] = '\0';
    }
}

bool gui_path_is_same_or_descendant(const char *parent, const char *candidate) {
    if (!parent || !candidate || parent[0] == '\0' || candidate[0] == '\0')
        return false;
    char p[GUI_PATH_MAX], c[GUI_PATH_MAX];
    trim_trailing_slashes(parent, p, sizeof(p));
    trim_trailing_slashes(candidate, c, sizeof(c));
    if (strcmp(p, "/") == 0)
        return c[0] == '/';
    size_t plen = strlen(p);
    return strncmp(c, p, plen) == 0 && (c[plen] == '\0' || c[plen] == '/');
}

gui_picker_check_t gui_picker_validate_dest(const char *src_path, bool src_is_dir,
                                            const char *dest_dir, const char *dest_name,
                                            bool is_move, char *out_full_dest, size_t out_size,
                                            bool *out_same_path) {
    if (out_full_dest && out_size > 0)
        out_full_dest[0] = '\0';
    if (out_same_path)
        *out_same_path = false;
    if (!src_path || !dest_dir || !dest_name || dest_name[0] == '\0')
        return GUI_PICKER_ERR_INVALID_NAME;

    size_t nlen = strlen(dest_name);
    if (strcmp(dest_name, ".") == 0 || strcmp(dest_name, "..") == 0 ||
        strchr(dest_name, '/') != NULL || strchr(dest_name, '\\') != NULL) {
        return GUI_PICKER_ERR_INVALID_NAME;
    }
    if (nlen >= 5 && strcmp(dest_name + nlen - 5, ".part") == 0) {
        return GUI_PICKER_ERR_INVALID_NAME;
    }

    char clean_src[GUI_PATH_MAX], clean_dir[GUI_PATH_MAX], joined[GUI_PATH_MAX * 2];
    trim_trailing_slashes(src_path, clean_src, sizeof(clean_src));
    trim_trailing_slashes(dest_dir, clean_dir, sizeof(clean_dir));
    gui_path_join(clean_dir, dest_name, joined, sizeof(joined));
    if (strlen(joined) >= GUI_PATH_MAX)
        return GUI_PICKER_ERR_INVALID_NAME;
    if (out_full_dest && out_size > 0)
        snprintf(out_full_dest, out_size, "%s", joined);

    bool same = (strcmp(clean_src, joined) == 0);
    if (out_same_path)
        *out_same_path = same;

    if (src_is_dir && !same && gui_path_is_same_or_descendant(clean_src, joined))
        return GUI_PICKER_ERR_SELF_SUBTREE;
    if (is_move && same)
        return GUI_PICKER_ERR_SAME_LOCATION;
    return GUI_PICKER_OK;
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

void gui_main_format_error_lang(client_cmd_type_t cmd_type, int status, const char *server_msg,
                                char *out_msg, size_t out_size, fsp_lang_t lang) {
    if (!out_msg || out_size == 0)
        return;

    fsp_err_ctx_t ctx = FSP_ERR_CTX_GENERAL;
    if (cmd_type == CMD_PERM_GET || cmd_type == CMD_PERM_SET || cmd_type == CMD_PERM_GRANT ||
        cmd_type == CMD_PERM_REVOKE) {
        ctx = FSP_ERR_CTX_PERM;
    } else if (cmd_type == CMD_UPLOAD || cmd_type == CMD_DOWNLOAD || cmd_type == CMD_UPLOAD_DIR ||
               cmd_type == CMD_DOWNLOAD_DIR) {
        ctx = FSP_ERR_CTX_TRANSFER;
    }
    fsp_i18n_format_error(lang, ctx, status, server_msg, out_msg, out_size);
}

void gui_main_format_error(client_cmd_type_t cmd_type, int status, const char *server_msg,
                           char *out_msg, size_t out_size) {
    gui_main_format_error_lang(cmd_type, status, server_msg, out_msg, out_size, FSP_LANG_VI);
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
        case CMD_COPY:
            return "COPY";
        case CMD_MOVE:
            return "MOVE";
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
        case CMD_PERM_GRANT:
            return "PERM_GRANT";
        case CMD_PERM_REVOKE:
            return "PERM_REVOKE";
        case CMD_LOGOUT:
            return "LOGOUT";
        default:
            return "CMD";
    }
}

void gui_format_log_line_lang(const client_net_event_t *ev, char *out, size_t out_size,
                              fsp_lang_t lang) {
    if (!out || out_size == 0)
        return;
    if (!ev) {
        out[0] = '\0';
        return;
    }

    if (ev->ev_type == CLIENT_EV_CONN_STATE) {
        const char *host = ev->endpoint_host[0] ? ev->endpoint_host : "?";
        switch (ev->conn_state) {
            case CLIENT_CONN_RECONNECTING:
                snprintf(out, out_size, fsp_i18n_tr(lang, FSP_MSG_CONN_RECONNECTING_LOG_FMT),
                         ev->retry_attempt, ev->retry_max, host, (unsigned)ev->endpoint_port);
                return;
            case CLIENT_CONN_RECONNECTED:
                snprintf(out, out_size, fsp_i18n_tr(lang, FSP_MSG_CONN_RECONNECTED_LOG_FMT), host,
                         (unsigned)ev->endpoint_port, ev->path[0] ? ev->path : "/");
                return;
            case CLIENT_CONN_AUTH_FAILED:
                snprintf(out, out_size, "> RECONNECT ... %s",
                         fsp_i18n_tr(lang, FSP_MSG_CONN_AUTH_FAILED_ERR));
                return;
            case CLIENT_CONN_DISCONNECTED:
                snprintf(out, out_size, "> RECONNECT ... %s",
                         fsp_i18n_tr(lang, FSP_MSG_CONN_DISCONNECTED_ERR));
                return;
            case CLIENT_CONN_NONE:
            default:
                out[0] = '\0';
                return;
        }
    }

    const char *label = cmd_label(ev->cmd_type);
    bool ok = (ev->status == (int)FSP_STATUS_OK || ev->status == (int)FSP_STATUS_CREATED ||
               ev->status == 0);
    if (ok) {
        if (ev->cmd_type == CMD_LIST) {
            snprintf(out, out_size, fsp_i18n_tr(lang, FSP_MSG_LOG_LIST_OK_FMT), label,
                     ev->path[0] ? ev->path : "", ev->status, ev->dir_count);
        } else if (ev->cmd_type == CMD_SEARCH) {
            snprintf(out, out_size, fsp_i18n_tr(lang, FSP_MSG_LOG_SEARCH_OK_FMT), label, ev->status,
                     ev->search_count);
        } else if ((ev->cmd_type == CMD_DOWNLOAD_DIR || ev->cmd_type == CMD_COPY) &&
                   ev->skipped > 0) {
            snprintf(out, out_size, fsp_i18n_tr(lang, FSP_MSG_LOG_DL_DIR_SKIP_FMT), label,
                     ev->status, ev->skipped);
        } else if ((ev->cmd_type == CMD_COPY || ev->cmd_type == CMD_MOVE) && ev->path[0] != '\0') {
            char tagged[GUI_PATH_MAX + 16];
            snprintf(tagged, sizeof(tagged), "%s %s", label, ev->path);
            snprintf(out, out_size, fsp_i18n_tr(lang, FSP_MSG_LOG_OK_FMT), tagged, ev->status);
        } else {
            snprintf(out, out_size, fsp_i18n_tr(lang, FSP_MSG_LOG_OK_FMT), label, ev->status);
        }
    } else {
        char err[200];
        gui_main_format_error_lang(ev->cmd_type, ev->status, ev->message, err, sizeof(err), lang);
        snprintf(out, out_size, fsp_i18n_tr(lang, FSP_MSG_LOG_ERR_FMT), label, ev->status, err);
    }
}

void gui_format_log_line(const client_net_event_t *ev, char *out, size_t out_size) {
    gui_format_log_line_lang(ev, out, out_size, FSP_LANG_VI);
}

/* ---- Hàng đợi truyền tải (M4.5 - NFR-F4) ---- */

static void format_queue_item_status(gui_transfer_item_t *it, fsp_lang_t lang) {
    if (!it)
        return;
    if (!it->done) {
        if (it->percent == 0 && it->bytes_done == 0 && it->bytes_total == 0) {
            snprintf(it->status_text, sizeof(it->status_text), "%s",
                     fsp_i18n_tr(lang, FSP_MSG_Q_WAITING));
        } else if (it->bytes_total > 0) {
            char done_str[32], total_str[32];
            gui_format_size(false, it->bytes_done, done_str, sizeof(done_str));
            gui_format_size(false, it->bytes_total, total_str, sizeof(total_str));
            snprintf(it->status_text, sizeof(it->status_text),
                     fsp_i18n_tr(lang, FSP_MSG_Q_TRANSFERRING_BYTES_FMT), done_str, total_str);
        } else {
            snprintf(it->status_text, sizeof(it->status_text),
                     fsp_i18n_tr(lang, FSP_MSG_Q_TRANSFERRING_PCT_FMT), it->percent);
        }
        return;
    }
    if (!it->failed) {
        if (it->skipped > 0) {
            snprintf(it->status_text, sizeof(it->status_text),
                     fsp_i18n_tr(lang, FSP_MSG_Q_DONE_SKIPPED_FMT), it->skipped);
        } else {
            snprintf(it->status_text, sizeof(it->status_text), "%s",
                     fsp_i18n_tr(lang, FSP_MSG_Q_DONE));
        }
    } else {
        char err[96];
        gui_main_format_error_lang(it->is_upload ? CMD_UPLOAD : CMD_DOWNLOAD, it->result_status,
                                   it->raw_error, err, sizeof(err), lang);
        snprintf(it->status_text, sizeof(it->status_text), fsp_i18n_tr(lang, FSP_MSG_Q_FAILED_FMT),
                 err);
    }
}

void gui_transfer_queue_init(gui_transfer_queue_t *q) {
    if (q)
        memset(q, 0, sizeof(*q));
}

static int find_transfer_idx(const gui_transfer_queue_t *q, uint64_t req_id) {
    if (!q || req_id == 0)
        return -1;
    for (size_t i = 0; i < q->count; ++i) {
        if (q->items[i].req_id == req_id)
            return (int)i;
    }
    return -1;
}

int gui_transfer_queue_add_lang(gui_transfer_queue_t *q, uint64_t req_id, bool is_upload,
                                bool is_dir, const char *name, fsp_lang_t lang) {
    if (!q || req_id == 0 || !name || name[0] == '\0')
        return -1;

    if (q->count >= GUI_QUEUE_MAX) {
        size_t evict_idx = GUI_QUEUE_MAX;
        for (size_t i = 0; i < q->count; ++i) {
            if (q->items[i].done) {
                evict_idx = i;
                break;
            }
        }
        if (evict_idx == GUI_QUEUE_MAX)
            return -1;
        for (size_t i = evict_idx; i + 1 < q->count; ++i) {
            q->items[i] = q->items[i + 1];
        }
        --q->count;
    }

    size_t idx = q->count++;
    gui_transfer_item_t *it = &q->items[idx];
    memset(it, 0, sizeof(*it));
    it->req_id = req_id;
    it->active = true;
    it->is_upload = is_upload;
    it->is_dir = is_dir;
    it->percent = 0;
    snprintf(it->name, sizeof(it->name), "%s", name);
    format_queue_item_status(it, lang);
    return (int)idx;
}

int gui_transfer_queue_add(gui_transfer_queue_t *q, uint64_t req_id, bool is_upload, bool is_dir,
                           const char *name) {
    return gui_transfer_queue_add_lang(q, req_id, is_upload, is_dir, name, FSP_LANG_VI);
}

int gui_transfer_queue_on_progress_lang(gui_transfer_queue_t *q, uint64_t req_id, int percent,
                                        size_t bytes_done, size_t bytes_total, fsp_lang_t lang) {
    int idx = find_transfer_idx(q, req_id);
    if (idx < 0)
        return -1;

    gui_transfer_item_t *it = &q->items[idx];
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    it->percent = percent;
    it->bytes_done = bytes_done;
    it->bytes_total = bytes_total;
    format_queue_item_status(it, lang);
    return idx;
}

int gui_transfer_queue_on_progress(gui_transfer_queue_t *q, uint64_t req_id, int percent,
                                   size_t bytes_done, size_t bytes_total) {
    return gui_transfer_queue_on_progress_lang(q, req_id, percent, bytes_done, bytes_total,
                                               FSP_LANG_VI);
}

int gui_transfer_queue_on_result_lang(gui_transfer_queue_t *q, uint64_t req_id, int status,
                                      const char *server_msg, size_t skipped, fsp_lang_t lang) {
    int idx = find_transfer_idx(q, req_id);
    if (idx < 0)
        return -1;

    gui_transfer_item_t *it = &q->items[idx];
    it->active = false;
    it->done = true;
    it->result_status = status;
    it->skipped = skipped;
    if (server_msg && server_msg[0] != '\0') {
        snprintf(it->raw_error, sizeof(it->raw_error), "%s", server_msg);
    } else {
        it->raw_error[0] = '\0';
    }

    bool ok = (status == (int)FSP_STATUS_OK || status == (int)FSP_STATUS_CREATED || status == 0);
    if (ok) {
        it->failed = false;
        it->percent = 100;
    } else {
        it->failed = true;
    }
    format_queue_item_status(it, lang);
    return idx;
}

int gui_transfer_queue_on_result(gui_transfer_queue_t *q, uint64_t req_id, int status,
                                 const char *server_msg, size_t skipped) {
    return gui_transfer_queue_on_result_lang(q, req_id, status, server_msg, skipped, FSP_LANG_VI);
}

void gui_transfer_queue_retranslate(gui_transfer_queue_t *q, fsp_lang_t lang) {
    if (!q)
        return;
    for (size_t i = 0; i < q->count; ++i) {
        format_queue_item_status(&q->items[i], lang);
    }
}

/* ---- Phân quyền & Tìm kiếm Sans-IO (M4.6 - UC12, UC13) ---- */

uint16_t gui_perm_bits_from_flags(bool ow_r, bool ow_w, bool ow_s, bool gr_r, bool gr_w, bool gr_s,
                                  bool ot_r, bool ot_w, bool ot_s) {
    uint16_t bits = 0;
    if (ow_r)
        bits |= 0400u;
    if (ow_w)
        bits |= 0200u;
    if (ow_s)
        bits |= 0100u;
    if (gr_r)
        bits |= 0040u;
    if (gr_w)
        bits |= 0020u;
    if (gr_s)
        bits |= 0010u;
    if (ot_r)
        bits |= 0004u;
    if (ot_w)
        bits |= 0002u;
    if (ot_s)
        bits |= 0001u;
    return bits;
}

void gui_perm_flags_from_bits(uint16_t perm_bits, bool *ow_r, bool *ow_w, bool *ow_s, bool *gr_r,
                              bool *gr_w, bool *gr_s, bool *ot_r, bool *ot_w, bool *ot_s) {
    if (ow_r)
        *ow_r = (perm_bits & 0400u) != 0;
    if (ow_w)
        *ow_w = (perm_bits & 0200u) != 0;
    if (ow_s)
        *ow_s = (perm_bits & 0100u) != 0;
    if (gr_r)
        *gr_r = (perm_bits & 0040u) != 0;
    if (gr_w)
        *gr_w = (perm_bits & 0020u) != 0;
    if (gr_s)
        *gr_s = (perm_bits & 0010u) != 0;
    if (ot_r)
        *ot_r = (perm_bits & 0004u) != 0;
    if (ot_w)
        *ot_w = (perm_bits & 0002u) != 0;
    if (ot_s)
        *ot_s = (perm_bits & 0001u) != 0;
}

void gui_perm_format_octal(uint16_t perm_bits, char out[8]) {
    if (!out)
        return;
    snprintf(out, 8, "%04o", (unsigned int)(perm_bits & 0777u));
}

const char *gui_perm_level_to_str(int level) {
    switch (level) {
        case FSP_LEVEL_SHARED:
            return "SHARED";
        case FSP_LEVEL_PUBLIC:
            return "PUBLIC";
        case FSP_LEVEL_PRIVATE:
        default:
            return "PRIVATE";
    }
}

static void trim_ascii_copy(const char *src, char *dst, size_t dst_size) {
    if (!dst || dst_size == 0)
        return;
    dst[0] = '\0';
    if (!src)
        return;

    while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') {
        ++src;
    }
    size_t len = strlen(src);
    while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t' || src[len - 1] == '\r' ||
                       src[len - 1] == '\n')) {
        --len;
    }
    if (len >= dst_size)
        len = dst_size - 1;
    if (len > 0)
        memcpy(dst, src, len);
    dst[len] = '\0';
}

bool gui_search_normalize_input(const char *raw_kw, const char *raw_ext, char *out_kw,
                                size_t out_kw_size, char *out_ext, size_t out_ext_size) {
    if (!out_kw || out_kw_size == 0 || !out_ext || out_ext_size == 0)
        return false;

    trim_ascii_copy(raw_kw, out_kw, out_kw_size);

    char tmp_ext[128];
    trim_ascii_copy(raw_ext, tmp_ext, sizeof(tmp_ext));
    const char *p = tmp_ext;
    while (*p == '.') {
        ++p;
    }
    if (*p != '\0') {
        snprintf(out_ext, out_ext_size, ".%s", p);
    } else {
        out_ext[0] = '\0';
    }

    return (out_kw[0] != '\0' || out_ext[0] != '\0');
}
