#include "client/client_net.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>

#include "common/FSPProtocol.h"

#define FSP_MAX_RETRIES_LIMIT 16u

typedef struct cmd_node {
    client_cmd_t cmd;
    struct cmd_node *next;
} cmd_node_t;

struct client_net {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    pthread_t worker;
    bool stopping;
    uint64_t next_req_id;
    cmd_node_t *head;
    cmd_node_t *tail;
    client_net_dispatch_fn dispatch_fn;
    void *ui_ctx;

    /* Cấu hình resilience & danh sách endpoint (bảo vệ bởi mu) */
    client_net_resilience_cfg_t resilience;
    client_net_endpoint_t endpoints[FSP_MAX_ENDPOINTS];
    size_t endpoint_count;

    /* Trạng thái phiên & thông tin đăng nhập Mode 2 (chỉ worker thread truy cập) */
    fsp_client_t cli;
    char connected_host[256];
    uint16_t connected_port;
    size_t active_ep_idx;
    bool has_session_creds;
    char saved_user[64];
    char saved_pass[129];
    char saved_cwd[512];
};

static void secure_zero(void *ptr, size_t len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len--) {
        *p++ = 0;
    }
}

static void clear_session_creds(client_net_t *net) {
    if (!net)
        return;
    secure_zero(net->saved_user, sizeof(net->saved_user));
    secure_zero(net->saved_pass, sizeof(net->saved_pass));
    secure_zero(net->saved_cwd, sizeof(net->saved_cwd));
    net->has_session_creds = false;
}

static void copy_str_trunc(char *dst, size_t dst_size, const char *src) {
    if (!dst || dst_size == 0u)
        return;
    if (!src || src[0] == '\0') {
        dst[0] = '\0';
        return;
    }
    size_t len = strnlen(src, dst_size - 1u);
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void save_session_creds(client_net_t *net, const char *user, const char *pass,
                               const char *cwd) {
    clear_session_creds(net);
    if (!user || !pass)
        return;
    size_t ulen = strnlen(user, sizeof(net->saved_user));
    size_t plen = strnlen(pass, sizeof(net->saved_pass));
    if (ulen == 0 || ulen >= sizeof(net->saved_user) || plen == 0 ||
        plen >= sizeof(net->saved_pass))
        return;
    memcpy(net->saved_user, user, ulen + 1u);
    memcpy(net->saved_pass, pass, plen + 1u);
    copy_str_trunc(net->saved_cwd, sizeof(net->saved_cwd), (cwd && cwd[0] != '\0') ? cwd : "/");
    net->has_session_creds = true;
}

static void update_saved_cwd(client_net_t *net, const char *cwd) {
    if (!net || !net->has_session_creds || !cwd || cwd[0] == '\0')
        return;
    copy_str_trunc(net->saved_cwd, sizeof(net->saved_cwd), cwd);
}

static bool is_valid_host(const char *host, size_t max_buf) {
    if (!host || host[0] == '\0')
        return false;
    size_t len = strnlen(host, max_buf);
    if (len == 0 || len >= max_buf)
        return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char ch = (unsigned char)host[i];
        if (isspace(ch) || ch < 0x20u || ch == 0x7fu || ch == ':')
            return false;
    }
    return true;
}

static void add_ms_monotonic(struct timespec *ts, uint32_t ms) {
    clock_gettime(CLOCK_MONOTONIC, ts);
    ts->tv_sec += (time_t)(ms / 1000u);
    ts->tv_nsec += (long)((ms % 1000u) * 1000000u);
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec += 1;
        ts->tv_nsec -= 1000000000L;
    }
}

static void apply_client_io_timeout(int fd, uint32_t timeout_ms) {
    if (fd < 0 || timeout_ms == 0u)
        return;
    struct timeval tv;
    tv.tv_sec = (time_t)(timeout_ms / 1000u);
    tv.tv_usec = (suseconds_t)((timeout_ms % 1000u) * 1000u);
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

static void record_connected_endpoint(client_net_t *net, const char *host, uint16_t port) {
    if (!net || port == 0 || !is_valid_host(host, sizeof(net->endpoints[0].host)))
        return;

    pthread_mutex_lock(&net->mu);
    for (size_t i = 0; i < net->endpoint_count; ++i) {
        if (net->endpoints[i].port == port && strcmp(net->endpoints[i].host, host) == 0) {
            net->active_ep_idx = i;
            pthread_mutex_unlock(&net->mu);
            return;
        }
    }

    if (net->endpoint_count > 0u && net->endpoint_count < FSP_MAX_ENDPOINTS) {
        memmove(&net->endpoints[1], &net->endpoints[0],
                net->endpoint_count * sizeof(net->endpoints[0]));
        net->endpoint_count++;
    } else if (net->endpoint_count == 0u) {
        net->endpoint_count = 1u;
    }

    memset(&net->endpoints[0], 0, sizeof(net->endpoints[0]));
    copy_str_trunc(net->endpoints[0].host, sizeof(net->endpoints[0].host), host);
    net->endpoints[0].port = port;
    net->active_ep_idx = 0u;
    pthread_mutex_unlock(&net->mu);
}

static void emit_conn_state(client_net_t *net, client_conn_state_t state, uint32_t attempt,
                            uint32_t max_retries, const char *host, uint16_t port, const char *cwd,
                            const char *msg) {
    if (!net || !net->dispatch_fn)
        return;
    client_net_event_t *ev = calloc(1, sizeof(*ev));
    if (!ev)
        return;
    ev->ev_type = CLIENT_EV_CONN_STATE;
    ev->conn_state = state;
    ev->retry_attempt = attempt;
    ev->retry_max = max_retries;
    copy_str_trunc(ev->endpoint_host, sizeof(ev->endpoint_host), host);
    ev->endpoint_port = port;
    copy_str_trunc(ev->path, sizeof(ev->path), cwd);
    copy_str_trunc(ev->message, sizeof(ev->message), msg);
    net->dispatch_fn(ev, net->ui_ctx);
}

static bool should_cancel_reconnect_locked(const client_net_t *net) {
    if (net->stopping)
        return true;
    for (const cmd_node_t *cur = net->head; cur; cur = cur->next) {
        if (cur->cmd.type == CMD_DISCONNECT || cur->cmd.type == CMD_LOGOUT ||
            cur->cmd.type == CMD_CONNECT || cur->cmd.type == CMD_LOGIN) {
            return true;
        }
    }
    return false;
}

static uint32_t compute_backoff_ms(const client_net_resilience_cfg_t *cfg, uint32_t step_num) {
    uint64_t delay = (cfg->base_backoff_ms > 0u) ? cfg->base_backoff_ms : 50u;
    for (uint32_t i = 1u; i < step_num; ++i) {
        if (cfg->max_backoff_ms > 0u && delay >= cfg->max_backoff_ms) {
            delay = cfg->max_backoff_ms;
            break;
        }
        delay *= 2u;
    }
    if (cfg->max_backoff_ms > 0u && delay > cfg->max_backoff_ms)
        delay = cfg->max_backoff_ms;

    if (delay >= 10u) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint32_t spread = (uint32_t)((delay * 3u) / 20u); /* Jitter +/- 15% */
        if (spread > 0u) {
            uint64_t mix = (uint64_t)ts.tv_nsec ^ ((uint64_t)step_num * 2654435761ull);
            uint32_t r = (uint32_t)(mix % (uint64_t)(spread * 2u + 1u));
            int64_t adjusted = (int64_t)delay - (int64_t)spread + (int64_t)r;
            if (adjusted < 1)
                adjusted = 1;
            if (cfg->max_backoff_ms > 0u && (uint64_t)adjusted > cfg->max_backoff_ms)
                adjusted = (int64_t)cfg->max_backoff_ms;
            delay = (uint64_t)adjusted;
        }
    }
    return (uint32_t)delay;
}

static bool wait_backoff_wakeable(client_net_t *net, uint32_t delay_ms) {
    if (delay_ms == 0u)
        return true;
    struct timespec deadline;
    add_ms_monotonic(&deadline, delay_ms);

    pthread_mutex_lock(&net->mu);
    while (!should_cancel_reconnect_locked(net)) {
        int rc = pthread_cond_timedwait(&net->cv, &net->mu, &deadline);
        if (rc == ETIMEDOUT) {
            pthread_mutex_unlock(&net->mu);
            return true;
        }
    }
    pthread_mutex_unlock(&net->mu);
    return false;
}

static bool is_idempotent_readonly_cmd(client_cmd_type_t type) {
    return type == CMD_PING || type == CMD_PWD || type == CMD_LIST || type == CMD_CD ||
           type == CMD_SEARCH || type == CMD_PERM_GET;
}

static bool is_reconnect_eligible_cmd(client_cmd_type_t type) {
    return type != CMD_CONNECT && type != CMD_DISCONNECT && type != CMD_REGISTER &&
           type != CMD_LOGIN && type != CMD_LOGOUT;
}

/*
 * Động cơ NFR-D4 (Option A + Chế độ 2):
 * Backoff mũ có chặn trên + Active-Standby failover + Seamless Re-Auth + CWD Restore.
 * Bất biến: 401/403/400 dừng ngay lập tức (không gây lockout 5 lần NFR-E4);
 * hết retry xóa trắng mật khẩu (secure_zero) và báo CLIENT_CONN_DISCONNECTED.
 */
static bool attempt_reconnect_mode2(client_net_t *net) {
    if (!net || !net->has_session_creds)
        return false;

    pthread_mutex_lock(&net->mu);
    client_net_resilience_cfg_t cfg = net->resilience;
    client_net_endpoint_t eps[FSP_MAX_ENDPOINTS];
    size_t ep_count = net->endpoint_count;
    for (size_t i = 0; i < ep_count; ++i)
        eps[i] = net->endpoints[i];
    bool canceled = should_cancel_reconnect_locked(net);
    pthread_mutex_unlock(&net->mu);

    if (canceled || !cfg.enabled || cfg.max_retries == 0u || ep_count == 0u)
        return false;

    fsp_client_disconnect(&net->cli);

    size_t cur_idx = net->active_ep_idx % ep_count;
    size_t start_offset = (ep_count > 1u) ? ((cur_idx + 1u) % ep_count) : 0u;
    const char *last_host = eps[start_offset].host;
    uint16_t last_port = eps[start_offset].port;

    for (uint32_t attempt = 1u; attempt <= cfg.max_retries; ++attempt) {
        if (attempt > 1u) {
            uint32_t delay_ms = compute_backoff_ms(&cfg, attempt - 1u);
            if (!wait_backoff_wakeable(net, delay_ms))
                return false;
        } else {
            pthread_mutex_lock(&net->mu);
            canceled = should_cancel_reconnect_locked(net);
            pthread_mutex_unlock(&net->mu);
            if (canceled)
                return false;
        }

        last_host = eps[start_offset].host;
        last_port = eps[start_offset].port;
        emit_conn_state(net, CLIENT_CONN_RECONNECTING, attempt, cfg.max_retries, last_host,
                        last_port, net->saved_cwd, NULL);

        for (size_t step = 0; step < ep_count; ++step) {
            size_t idx = (start_offset + step) % ep_count;
            const char *host = eps[idx].host;
            uint16_t port = eps[idx].port;
            last_host = host;
            last_port = port;

            if (fsp_client_connect(&net->cli, host, port) != 0)
                continue;

            apply_client_io_timeout(net->cli.fd, cfg.io_timeout_ms);

            int auth_st = fsp_client_login(&net->cli, net->saved_user, net->saved_pass);
            if (auth_st == (int)FSP_STATUS_OK) {
                if (net->saved_cwd[0] != '\0' &&
                    strcmp(net->saved_cwd, net->cli.current_dir) != 0) {
                    int cd_st = fsp_client_cd(&net->cli, net->saved_cwd);
                    if (cd_st < 0 && !net->cli.is_connected) {
                        fsp_client_disconnect(&net->cli);
                        continue;
                    }
                    /* Nếu thư mục cũ đã bị xóa/thu hồi (404/403) -> fallback an toàn về home */
                }
                update_saved_cwd(net, net->cli.current_dir);
                net->active_ep_idx = idx;
                emit_conn_state(net, CLIENT_CONN_RECONNECTED, attempt, cfg.max_retries, host, port,
                                net->cli.current_dir, NULL);
                return true;
            }

            if (auth_st == (int)FSP_STATUS_UNAUTHORIZED || auth_st == (int)FSP_STATUS_FORBIDDEN ||
                auth_st == (int)FSP_STATUS_BAD_REQUEST) {
                char err_copy[256];
                snprintf(err_copy, sizeof(err_copy), "%s", net->cli.last_error);
                clear_session_creds(net);
                fsp_client_disconnect(&net->cli);
                emit_conn_state(net, CLIENT_CONN_AUTH_FAILED, attempt, cfg.max_retries, host, port,
                                NULL, err_copy);
                return false;
            }

            fsp_client_disconnect(&net->cli);
        }
    }

    clear_session_creds(net);
    fsp_client_disconnect(&net->cli);
    emit_conn_state(net, CLIENT_CONN_DISCONNECTED, cfg.max_retries, cfg.max_retries, last_host,
                    last_port, NULL, "Reconnect attempts exhausted");
    return false;
}

typedef struct {
    client_net_t *net;
    client_cmd_type_t cmd_type;
    uint64_t req_id;
    int last_pct;
} net_progress_ctx_t;

static void on_net_progress(size_t done, size_t total, void *userdata) {
    net_progress_ctx_t *pctx = (net_progress_ctx_t *)userdata;
    if (!pctx || !pctx->net || !pctx->net->dispatch_fn)
        return;

    int pct = (total == 0) ? 100 : (int)((done * 100u) / total);
    if (pct > 100)
        pct = 100;
    if (pct == pctx->last_pct)
        return;
    pctx->last_pct = pct;

    client_net_event_t *ev = calloc(1, sizeof(*ev));
    if (!ev)
        return;
    ev->ev_type = CLIENT_EV_PROGRESS;
    ev->cmd_type = pctx->cmd_type;
    ev->req_id = pctx->req_id;
    ev->bytes_done = done;
    ev->bytes_total = total;
    ev->percent = pct;

    pctx->net->dispatch_fn(ev, pctx->net->ui_ctx);
}

static bool socket_is_alive(int fd) {
    if (fd < 0)
        return false;
    char probe;
    ssize_t r = recv(fd, &probe, 1, MSG_PEEK | MSG_DONTWAIT);
    if (r == 0)
        return false;
    if (r < 0)
        return errno == EAGAIN || errno == EWOULDBLOCK;
    return true;
}

static void exec_cmd_on_worker(client_net_t *net, const client_cmd_t *cmd, client_net_event_t *ev) {
    fsp_client_t *cli = &net->cli;
    cli->last_error[0] = '\0';

    net_progress_ctx_t pctx = {net, cmd->type, cmd->req_id, -1};

    switch (cmd->type) {
        case CMD_CONNECT: {
            clear_session_creds(net);
            if (cli->is_connected && !cli->is_logged_in && net->connected_port == cmd->port &&
                strcmp(net->connected_host, cmd->arg1) == 0 && socket_is_alive(cli->fd)) {
                ev->status = 0;
                record_connected_endpoint(net, cmd->arg1, cmd->port);
                break;
            }
            ev->status = fsp_client_connect(cli, cmd->arg1, cmd->port);
            if (ev->status == 0) {
                copy_str_trunc(net->connected_host, sizeof(net->connected_host), cmd->arg1);
                net->connected_port = cmd->port;
                pthread_mutex_lock(&net->mu);
                uint32_t io_to = net->resilience.io_timeout_ms;
                pthread_mutex_unlock(&net->mu);
                apply_client_io_timeout(cli->fd, io_to);
                record_connected_endpoint(net, cmd->arg1, cmd->port);
            } else {
                net->connected_host[0] = '\0';
                net->connected_port = 0;
            }
            break;
        }
        case CMD_DISCONNECT:
            clear_session_creds(net);
            fsp_client_disconnect(cli);
            net->connected_host[0] = '\0';
            net->connected_port = 0;
            ev->status = 0;
            break;
        case CMD_PING:
            ev->status = fsp_client_ping(cli);
            break;
        case CMD_REGISTER:
            ev->status = fsp_client_register(cli, cmd->arg1, cmd->arg2);
            break;
        case CMD_LOGIN:
            clear_session_creds(net);
            ev->status = fsp_client_login(cli, cmd->arg1, cmd->arg2);
            if (ev->status == (int)FSP_STATUS_OK) {
                ev->user_id = cli->user_id;
                snprintf(ev->path, sizeof(ev->path), "%s", cli->current_dir);
                snprintf(ev->group_workspace, sizeof(ev->group_workspace), "%s", cli->group_dir);
                save_session_creds(net, cmd->arg1, cmd->arg2, cli->current_dir);
            }
            break;
        case CMD_LOGOUT:
            clear_session_creds(net);
            ev->status = fsp_client_logout(cli);
            break;
        case CMD_PWD:
            ev->status = fsp_client_pwd(cli, ev->path, sizeof(ev->path));
            if (ev->status == (int)FSP_STATUS_OK) {
                update_saved_cwd(net, ev->path);
            }
            break;
        case CMD_LIST: {
            const size_t max_entries = 256u;
            fsp_dir_entry_t *entries = calloc(max_entries, sizeof(*entries));
            if (!entries) {
                ev->status = -1;
                snprintf(ev->message, sizeof(ev->message), "Out of memory");
                return;
            }
            size_t count = 0;
            ev->status =
                fsp_client_list(cli, cmd->arg1[0] ? cmd->arg1 : NULL, entries, max_entries, &count);
            if (ev->status == (int)FSP_STATUS_OK && count > 0) {
                ev->dir_entries = entries;
                ev->dir_count = count;
            } else {
                free(entries);
            }
            snprintf(ev->path, sizeof(ev->path), "%s", cmd->arg1[0] ? cmd->arg1 : cli->current_dir);
            break;
        }
        case CMD_CD:
            ev->status = fsp_client_cd(cli, cmd->arg1);
            if (ev->status == (int)FSP_STATUS_OK) {
                snprintf(ev->path, sizeof(ev->path), "%s", cli->current_dir);
                update_saved_cwd(net, cli->current_dir);
            }
            break;
        case CMD_MKDIR:
            ev->status = fsp_client_mkdir(cli, cmd->arg1);
            break;
        case CMD_DELETE:
            ev->status = fsp_client_delete(cli, cmd->arg1);
            break;
        case CMD_RENAME:
            ev->status = fsp_client_rename(cli, cmd->arg1, cmd->arg2);
            break;
        case CMD_COPY: {
            size_t copied = 0;
            ev->status = fsp_client_copy_ex(cli, cmd->arg1, cmd->arg2, cmd->conflict_mode, &copied,
                                            &ev->skipped, ev->path, sizeof(ev->path));
            break;
        }
        case CMD_MOVE:
            ev->status = fsp_client_move_ex(cli, cmd->arg1, cmd->arg2, cmd->conflict_mode, ev->path,
                                            sizeof(ev->path));
            break;
        case CMD_UPLOAD:
            ev->status = fsp_client_upload_file(cli, cmd->arg1, cmd->arg2, on_net_progress, &pctx);
            break;
        case CMD_DOWNLOAD:
            ev->status =
                fsp_client_download_file(cli, cmd->arg1, cmd->arg2, on_net_progress, &pctx);
            break;
        case CMD_UPLOAD_DIR:
            ev->status =
                fsp_client_upload_folder(cli, cmd->arg1, cmd->arg2, on_net_progress, &pctx);
            break;
        case CMD_DOWNLOAD_DIR:
            ev->status = fsp_client_download_folder(cli, cmd->arg1, cmd->arg2, on_net_progress,
                                                    &pctx, &ev->skipped);
            break;
        case CMD_SEARCH: {
            const size_t max_entries = 100u;
            fsp_search_entry_t *entries = calloc(max_entries, sizeof(*entries));
            if (!entries) {
                ev->status = -1;
                snprintf(ev->message, sizeof(ev->message), "Out of memory");
                return;
            }
            size_t count = 0;
            ev->status = fsp_client_search(cli, cmd->arg1, cmd->arg2[0] ? cmd->arg2 : NULL, entries,
                                           max_entries, &count);
            if (ev->status == (int)FSP_STATUS_OK && count > 0) {
                ev->search_entries = entries;
                ev->search_count = count;
            } else {
                free(entries);
            }
            break;
        }
        case CMD_PERM_GET:
            ev->status = fsp_client_get_perm(cli, cmd->arg1, &ev->perm_info);
            copy_str_trunc(ev->path, sizeof(ev->path), cmd->arg1);
            break;
        case CMD_PERM_SET:
            ev->status = fsp_client_set_perm(cli, cmd->arg1, cmd->arg2,
                                             cmd->arg3[0] ? cmd->arg3 : "PRIVATE", cmd->recursive);
            break;
        case CMD_PERM_GRANT:
            ev->status = fsp_client_grant_perm_ex(
                cli, cmd->arg1, cmd->arg2, cmd->perm_mask, cmd->arg3[0] ? cmd->arg3 : NULL,
                cmd->set_perm_bits ? (int)cmd->perm_bits : -1, cmd->recursive);
            break;
        case CMD_PERM_REVOKE:
            ev->status = fsp_client_revoke_perm(cli, cmd->arg1, cmd->arg2, cmd->recursive);
            break;
        default:
            ev->status = -1;
            snprintf(ev->message, sizeof(ev->message), "Invalid command");
            return;
    }

    if (ev->status == (int)FSP_STATUS_UNAUTHORIZED) {
        clear_session_creds(net);
    }

    if (cli->last_error[0] != '\0' && ev->status != 0 && ev->status != (int)FSP_STATUS_OK &&
        ev->status != (int)FSP_STATUS_CREATED) {
        snprintf(ev->message, sizeof(ev->message), "%s", cli->last_error);
    }
}

static void *worker_main(void *arg) {
    client_net_t *net = (client_net_t *)arg;

    for (;;) {
        pthread_mutex_lock(&net->mu);
        while (!net->head && !net->stopping) {
            client_net_resilience_cfg_t cfg = net->resilience;
            if (cfg.enabled && cfg.heartbeat_ms > 0u && net->cli.is_connected &&
                net->has_session_creds) {
                struct timespec deadline;
                add_ms_monotonic(&deadline, cfg.heartbeat_ms);
                int wrc = pthread_cond_timedwait(&net->cv, &net->mu, &deadline);
                if (wrc == ETIMEDOUT && !net->head && !net->stopping) {
                    pthread_mutex_unlock(&net->mu);
                    if (fsp_client_ping(&net->cli) != 0) {
                        fsp_client_disconnect(&net->cli);
                        if (net->has_session_creds) {
                            (void)attempt_reconnect_mode2(net);
                        }
                    }
                    pthread_mutex_lock(&net->mu);
                }
            } else {
                pthread_cond_wait(&net->cv, &net->mu);
            }
        }
        if (net->stopping) {
            pthread_mutex_unlock(&net->mu);
            break;
        }
        cmd_node_t *node = net->head;
        net->head = node->next;
        if (!net->head)
            net->tail = NULL;
        pthread_mutex_unlock(&net->mu);

        client_net_event_t *ev = calloc(1, sizeof(*ev));
        if (ev) {
            ev->ev_type = CLIENT_EV_RESULT;
            ev->cmd_type = node->cmd.type;
            ev->req_id = node->cmd.req_id;
            exec_cmd_on_worker(net, &node->cmd, ev);

            bool transport_dropped =
                (ev->status < 0 && !net->cli.is_connected && net->has_session_creds &&
                 is_reconnect_eligible_cmd(node->cmd.type));

            if (transport_dropped && is_idempotent_readonly_cmd(node->cmd.type)) {
                /* Lệnh chỉ đọc thuần: thử nối lại + Mode 2 và chạy lại tối đa 1 lần */
                if (attempt_reconnect_mode2(net)) {
                    free(ev->dir_entries);
                    free(ev->search_entries);
                    memset(ev, 0, sizeof(*ev));
                    ev->ev_type = CLIENT_EV_RESULT;
                    ev->cmd_type = node->cmd.type;
                    ev->req_id = node->cmd.req_id;
                    exec_cmd_on_worker(net, &node->cmd, ev);
                }
                net->dispatch_fn(ev, net->ui_ctx);
            } else {
                /* Lệnh ghi / truyền tải: báo lỗi Fail-Closed ngay (0 retry mù), sau đó heal phiên
                 */
                net->dispatch_fn(ev, net->ui_ctx);
                if (transport_dropped) {
                    (void)attempt_reconnect_mode2(net);
                }
            }
        }
        secure_zero(&node->cmd, sizeof(node->cmd));
        free(node);
    }

    clear_session_creds(net);
    fsp_client_disconnect(&net->cli);
    return NULL;
}

client_net_t *client_net_start(client_net_dispatch_fn dispatch_fn, void *ui_ctx) {
    if (!dispatch_fn)
        return NULL;

    client_net_t *net = calloc(1, sizeof(*net));
    if (!net)
        return NULL;

    fsp_client_init(&net->cli);
    net->dispatch_fn = dispatch_fn;
    net->ui_ctx = ui_ctx;
    net->next_req_id = 1u;
    net->resilience = client_net_default_resilience();

    if (pthread_mutex_init(&net->mu, NULL) != 0) {
        free(net);
        return NULL;
    }

    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) != 0) {
        pthread_mutex_destroy(&net->mu);
        free(net);
        return NULL;
    }
    int cv_rc = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (cv_rc == 0)
        cv_rc = pthread_cond_init(&net->cv, &attr);
    pthread_condattr_destroy(&attr);
    if (cv_rc != 0) {
        pthread_mutex_destroy(&net->mu);
        free(net);
        return NULL;
    }

    if (pthread_create(&net->worker, NULL, worker_main, net) != 0) {
        pthread_cond_destroy(&net->cv);
        pthread_mutex_destroy(&net->mu);
        free(net);
        return NULL;
    }
    return net;
}

uint64_t client_net_post(client_net_t *net, const client_cmd_t *cmd) {
    if (!net || !cmd)
        return 0;

    cmd_node_t *node = malloc(sizeof(*node));
    if (!node)
        return 0;
    node->cmd = *cmd;
    node->next = NULL;

    pthread_mutex_lock(&net->mu);
    if (net->stopping) {
        pthread_mutex_unlock(&net->mu);
        secure_zero(&node->cmd, sizeof(node->cmd));
        free(node);
        return 0;
    }

    uint64_t req_id = (cmd->req_id != 0) ? cmd->req_id : net->next_req_id++;
    if (net->next_req_id <= req_id)
        net->next_req_id = req_id + 1u;
    node->cmd.req_id = req_id;

    if (net->tail) {
        net->tail->next = node;
    } else {
        net->head = node;
    }
    net->tail = node;
    pthread_cond_signal(&net->cv);
    pthread_mutex_unlock(&net->mu);

    return req_id;
}

void client_net_stop(client_net_t *net) {
    if (!net)
        return;

    pthread_mutex_lock(&net->mu);
    net->stopping = true;
    pthread_cond_broadcast(&net->cv);
    pthread_mutex_unlock(&net->mu);

    pthread_join(net->worker, NULL);

    cmd_node_t *cur = net->head;
    while (cur) {
        cmd_node_t *next = cur->next;
        secure_zero(&cur->cmd, sizeof(cur->cmd));
        free(cur);
        cur = next;
    }
    net->head = NULL;
    net->tail = NULL;

    pthread_cond_destroy(&net->cv);
    pthread_mutex_destroy(&net->mu);
    free(net);
}

void client_net_event_free(client_net_event_t *ev) {
    if (!ev)
        return;
    free(ev->dir_entries);
    free(ev->search_entries);
    free(ev);
}

client_net_resilience_cfg_t client_net_default_resilience(void) {
    client_net_resilience_cfg_t cfg;
    cfg.enabled = true;
    cfg.heartbeat_ms = 10000u;
    cfg.base_backoff_ms = 500u;
    cfg.max_backoff_ms = 4000u;
    cfg.max_retries = 4u;
    cfg.io_timeout_ms = (uint32_t)FSP_SOCKET_TIMEOUT_S * 1000u;
    return cfg;
}

int client_net_set_resilience(client_net_t *net, const client_net_resilience_cfg_t *cfg) {
    if (!net || !cfg)
        return -1;
    if (cfg->max_retries > FSP_MAX_RETRIES_LIMIT)
        return -1;
    if (cfg->max_backoff_ms > 0u && cfg->base_backoff_ms > cfg->max_backoff_ms)
        return -1;

    pthread_mutex_lock(&net->mu);
    net->resilience = *cfg;
    pthread_cond_signal(&net->cv);
    pthread_mutex_unlock(&net->mu);
    return 0;
}

int client_net_set_endpoints(client_net_t *net, const client_net_endpoint_t *endpoints,
                             size_t count) {
    if (!net || !endpoints || count == 0 || count > FSP_MAX_ENDPOINTS)
        return -1;

    for (size_t i = 0; i < count; ++i) {
        if (endpoints[i].port == 0 ||
            !is_valid_host(endpoints[i].host, sizeof(endpoints[i].host))) {
            return -1;
        }
    }

    pthread_mutex_lock(&net->mu);
    for (size_t i = 0; i < count; ++i) {
        net->endpoints[i] = endpoints[i];
    }
    net->endpoint_count = count;
    pthread_mutex_unlock(&net->mu);
    return 0;
}

int client_net_parse_endpoint(const char *spec, client_net_endpoint_t *out) {
    if (!spec || !out || spec[0] == '\0')
        return -1;

    const char *colon = strchr(spec, ':');
    if (!colon || strchr(colon + 1, ':') != NULL)
        return -1;

    size_t hlen = (size_t)(colon - spec);
    if (hlen == 0 || hlen >= sizeof(out->host))
        return -1;

    char host_buf[sizeof(out->host)];
    memcpy(host_buf, spec, hlen);
    host_buf[hlen] = '\0';
    if (!is_valid_host(host_buf, sizeof(host_buf)))
        return -1;

    const char *pstr = colon + 1;
    if (pstr[0] == '\0')
        return -1;
    for (size_t i = 0; pstr[i] != '\0'; ++i) {
        if (!isdigit((unsigned char)pstr[i]))
            return -1;
    }

    errno = 0;
    char *end = NULL;
    unsigned long port_val = strtoul(pstr, &end, 10);
    if (errno != 0 || !end || *end != '\0' || port_val < 1ul || port_val > 65535ul)
        return -1;

    memset(out, 0, sizeof(*out));
    memcpy(out->host, host_buf, hlen + 1u);
    out->port = (uint16_t)port_val;
    return 0;
}
