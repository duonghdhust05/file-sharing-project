#include "client/client_net.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    fsp_client_t cli; /* Chỉ worker thread truy cập sau khi start */
};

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

static void exec_cmd_on_worker(client_net_t *net, const client_cmd_t *cmd, client_net_event_t *ev) {
    fsp_client_t *cli = &net->cli;
    cli->last_error[0] = '\0';

    net_progress_ctx_t pctx = {net, cmd->type, cmd->req_id, -1};

    switch (cmd->type) {
        case CMD_CONNECT:
            ev->status = fsp_client_connect(cli, cmd->arg1, cmd->port);
            break;
        case CMD_DISCONNECT:
            fsp_client_disconnect(cli);
            ev->status = 0;
            break;
        case CMD_PING:
            ev->status = fsp_client_ping(cli);
            break;
        case CMD_REGISTER:
            ev->status = fsp_client_register(cli, cmd->arg1, cmd->arg2);
            break;
        case CMD_LOGIN:
            ev->status = fsp_client_login(cli, cmd->arg1, cmd->arg2);
            if (ev->status == (int)FSP_STATUS_OK) {
                snprintf(ev->path, sizeof(ev->path), "%s", cli->current_dir);
            }
            break;
        case CMD_LOGOUT:
            ev->status = fsp_client_logout(cli);
            break;
        case CMD_PWD:
            ev->status = fsp_client_pwd(cli, ev->path, sizeof(ev->path));
            break;
        case CMD_LIST: {
            const size_t max_entries = 256u;
            fsp_dir_entry_t *entries = calloc(max_entries, sizeof(*entries));
            if (!entries) {
                ev->status = -1;
                snprintf(ev->message, sizeof(ev->message), "Khong du bo nho");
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
                snprintf(ev->message, sizeof(ev->message), "Khong du bo nho");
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
            break;
        case CMD_PERM_SET:
            ev->status = fsp_client_set_perm(cli, cmd->arg1, cmd->arg2,
                                             cmd->arg3[0] ? cmd->arg3 : "PRIVATE", cmd->recursive);
            break;
        case CMD_PERM_GRANT:
            ev->status =
                fsp_client_grant_perm(cli, cmd->arg1, cmd->arg2, cmd->perm_mask, cmd->recursive);
            break;
        case CMD_PERM_REVOKE:
            ev->status = fsp_client_revoke_perm(cli, cmd->arg1, cmd->arg2, cmd->recursive);
            break;
        default:
            ev->status = -1;
            snprintf(ev->message, sizeof(ev->message), "Lenh khong hop le");
            return;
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
            pthread_cond_wait(&net->cv, &net->mu);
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
            net->dispatch_fn(ev, net->ui_ctx);
        }
        free(node);
    }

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

    if (pthread_mutex_init(&net->mu, NULL) != 0) {
        free(net);
        return NULL;
    }
    if (pthread_cond_init(&net->cv, NULL) != 0) {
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
