/*
 * ============================================================================
 * Probe 6: Multi-Client Concurrency & Fault Isolation Tests (WBS M4.7)
 * @covers: UC01, UC02, UC03, UC13,
 *          NFR-B2, NFR-C1, NFR-C2, NFR-C3, NFR-D1, NFR-E2, NFR-F1, NFR-G1
 * ============================================================================
 */

#include <arpa/inet.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "client/client_net.h"
#include "client/fsp_client_api.h"
#include "common/FSPProtocol.h"
#include "common/fsp_packet.h"
#include "common/fsp_socket.h"
#include "server/fsp_auth_handler.h"
#include "server/fsp_dispatcher.h"
#include "server/fsp_perm.h"
#include "server/fsp_server.h"
#include "server/fsp_session.h"
#include "server/fsp_user.h"
#include "test_util.h"

#define CONC_CLIENT_COUNT 6
#define NET_WORKER_COUNT 5

typedef struct {
    fsp_server_t *srv;
    pthread_t thread;
    uint16_t port;
    char tmp_dir[64];
    char users_path[256];
    char perm_path[256];
} m1_m2_server_ctx_t;

static void *run_server_thread(void *arg) {
    fsp_server_run((fsp_server_t *)arg);
    return NULL;
}

static int start_m1_m2_server(m1_m2_server_ctx_t *ctx) {
    memset(ctx, 0, sizeof(*ctx));
    snprintf(ctx->tmp_dir, sizeof(ctx->tmp_dir), "/tmp/fsp_conc_XXXXXX");
    if (!mkdtemp(ctx->tmp_dir))
        return -1;

    snprintf(ctx->users_path, sizeof(ctx->users_path), "%s/users.json", ctx->tmp_dir);
    snprintf(ctx->perm_path, sizeof(ctx->perm_path), "%s/permissions.json", ctx->tmp_dir);

    if (fsp_user_db_init(ctx->users_path) != 0 || fsp_session_init() != 0 ||
        fsp_perm_db_init(ctx->perm_path) != 0)
        return -1;

    /* Tạo trước admin_seed (id = 1) để mọi user test đồng thời có id >= 2 (non-Admin). */
    uint32_t admin_id = 0;
    if (fsp_user_register("admin_seed", "adminpass123", NULL, &admin_id) != (int)FSP_STATUS_CREATED)
        return -1;

    dispatcher_reset();
    fsp_auth_register_handlers();

    ctx->srv = fsp_server_create(0, 32);
    if (!ctx->srv)
        return -1;
    fsp_server_set_verbose(ctx->srv, 0);
    ctx->port = fsp_server_port(ctx->srv);
    if (ctx->port == 0)
        return -1;

    if (pthread_create(&ctx->thread, NULL, run_server_thread, ctx->srv) != 0) {
        fsp_server_destroy(ctx->srv);
        ctx->srv = NULL;
        return -1;
    }
    return 0;
}

static void stop_m1_m2_server(m1_m2_server_ctx_t *ctx) {
    if (ctx->srv) {
        fsp_server_request_stop(ctx->srv);
        pthread_join(ctx->thread, NULL);
        fsp_server_destroy(ctx->srv);
        ctx->srv = NULL;
    }
    if (ctx->users_path[0])
        unlink(ctx->users_path);
    if (ctx->perm_path[0])
        unlink(ctx->perm_path);
    if (ctx->tmp_dir[0])
        rmdir(ctx->tmp_dir);
}

/* ---------------------------------------------------------------------------
 * Test 1: 6 fsp_client_t đồng thời + barrier + kiểm tra quyền chéo 403 & 401
 * ------------------------------------------------------------------------- */
typedef struct {
    int index;
    uint16_t port;
    pthread_barrier_t *barrier;
    int err;
} fsp_worker_arg_t;

static void *six_client_worker(void *arg) {
    fsp_worker_arg_t *w = (fsp_worker_arg_t *)arg;
    w->err = 0;

    char user[32];
    char other_home[64];
    char my_home[64];
    snprintf(user, sizeof(user), "user_%d", w->index);
    snprintf(my_home, sizeof(my_home), "/home/%s", user);
    snprintf(other_home, sizeof(other_home), "/home/user_%d", (w->index + 1) % CONC_CLIENT_COUNT);

    fsp_client_t cli;
    fsp_client_init(&cli);

    if (fsp_client_connect(&cli, "127.0.0.1", w->port) != 0) {
        w->err = 1;
        return NULL;
    }
    if (fsp_client_register(&cli, user, "pass12345") != (int)FSP_STATUS_CREATED) {
        w->err = 2;
        goto cleanup;
    }
    if (fsp_client_login(&cli, user, "pass12345") != (int)FSP_STATUS_OK) {
        w->err = 3;
        goto cleanup;
    }

    char saved_token[64];
    snprintf(saved_token, sizeof(saved_token), "%s", cli.token);

    /* Đồng bộ sau register để cả 6 /home/user_i cùng tồn tại trước bước kiểm tra chéo 403 */
    pthread_barrier_wait(w->barrier);

    for (int i = 0; i < 3; ++i) {
        if (fsp_client_ping(&cli) != 0) {
            w->err = 4;
            goto cleanup;
        }
    }

    if (fsp_client_set_perm(&cli, my_home, "0750", "PRIVATE", false) != (int)FSP_STATUS_OK) {
        w->err = 5;
        goto cleanup;
    }

    fsp_perm_info_t info;
    memset(&info, 0, sizeof(info));
    if (fsp_client_get_perm(&cli, my_home, &info) != (int)FSP_STATUS_OK ||
        info.perm_bits != 0750u) {
        w->err = 6;
        goto cleanup;
    }

    /* Cô lập quyền chéo (NFR-E2): sửa quyền nhà của user khác phải bị 403 */
    if (fsp_client_set_perm(&cli, other_home, "0777", "PUBLIC", false) !=
        (int)FSP_STATUS_FORBIDDEN) {
        w->err = 7;
        goto cleanup;
    }

    if (fsp_client_logout(&cli) != 0) {
        w->err = 8;
        goto cleanup;
    }

    /* Dùng lại token sau logout phải bị từ chối 401 */
    snprintf(cli.token, sizeof(cli.token), "%s", saved_token);
    if (fsp_client_set_perm(&cli, my_home, "0755", "PRIVATE", false) !=
        (int)FSP_STATUS_UNAUTHORIZED) {
        w->err = 9;
        goto cleanup;
    }

cleanup:
    fsp_client_disconnect(&cli);
    return NULL;
}

/* @covers: UC01, UC02, UC03, UC13, NFR-C1, NFR-C2, NFR-C3, NFR-E2, NFR-G1 */
static int test_probe6_six_concurrent_fsp_clients(void) {
    int fds_before = fsp_test_count_open_fds();

    m1_m2_server_ctx_t srv;
    CHECK(start_m1_m2_server(&srv) == 0, "start server for 6 concurrent clients");

    pthread_barrier_t barrier;
    CHECK(pthread_barrier_init(&barrier, NULL, CONC_CLIENT_COUNT) == 0, "init barrier");

    pthread_t th[CONC_CLIENT_COUNT];
    fsp_worker_arg_t args[CONC_CLIENT_COUNT];
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        args[i].index = i;
        args[i].port = srv.port;
        args[i].barrier = &barrier;
        args[i].err = 0;
        CHECK(pthread_create(&th[i], NULL, six_client_worker, &args[i]) == 0,
              "spawn client thread");
    }

    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        pthread_join(th[i], NULL);
    }
    pthread_barrier_destroy(&barrier);
    stop_m1_m2_server(&srv);

    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        CHECK(args[i].err == 0, "concurrent fsp_client worker failed");
    }

    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Test 2: 5 luồng client_net_t đồng thời (worker pthread + callback seam)
 * ------------------------------------------------------------------------- */
#define MAX_COL_EVENTS 32

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    client_net_event_t *events[MAX_COL_EVENTS];
    size_t count;
} conc_ev_collector_t;

static void col_init(conc_ev_collector_t *c) {
    pthread_mutex_init(&c->mu, NULL);
    pthread_cond_init(&c->cv, NULL);
    c->count = 0;
    memset(c->events, 0, sizeof(c->events));
}

static void col_destroy(conc_ev_collector_t *c) {
    for (size_t i = 0; i < c->count; ++i) {
        client_net_event_free(c->events[i]);
    }
    pthread_cond_destroy(&c->cv);
    pthread_mutex_destroy(&c->mu);
}

static void col_dispatch_cb(client_net_event_t *ev, void *ui_ctx) {
    conc_ev_collector_t *c = (conc_ev_collector_t *)ui_ctx;
    pthread_mutex_lock(&c->mu);
    if (c->count < MAX_COL_EVENTS) {
        c->events[c->count++] = ev;
        pthread_cond_broadcast(&c->cv);
    } else {
        client_net_event_free(ev);
    }
    pthread_mutex_unlock(&c->mu);
}

static int col_wait_result(conc_ev_collector_t *c, uint64_t req_id, client_net_event_t *out_copy) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 10;

    pthread_mutex_lock(&c->mu);
    for (;;) {
        for (size_t i = 0; i < c->count; ++i) {
            client_net_event_t *e = c->events[i];
            if (e && e->ev_type == CLIENT_EV_RESULT && e->req_id == req_id) {
                if (out_copy)
                    *out_copy = *e;
                pthread_mutex_unlock(&c->mu);
                return 0;
            }
        }
        if (pthread_cond_timedwait(&c->cv, &c->mu, &ts) != 0) {
            pthread_mutex_unlock(&c->mu);
            return -1;
        }
    }
}

typedef struct {
    int index;
    uint16_t port;
    int err;
} net_worker_arg_t;

static int post_and_expect(client_net_t *net, conc_ev_collector_t *col, const client_cmd_t *cmd,
                           int expected_status) {
    uint64_t id = client_net_post(net, cmd);
    if (id == 0)
        return -1;
    client_net_event_t ev;
    if (col_wait_result(col, id, &ev) != 0)
        return -1;
    return (ev.status == expected_status) ? 0 : -1;
}

static void *client_net_worker(void *arg) {
    net_worker_arg_t *w = (net_worker_arg_t *)arg;
    w->err = 0;

    conc_ev_collector_t col;
    col_init(&col);
    client_net_t *net = client_net_start(col_dispatch_cb, &col);
    if (!net) {
        col_destroy(&col);
        w->err = 1;
        return NULL;
    }

    char user[32];
    char home[64];
    snprintf(user, sizeof(user), "net_user_%d", w->index);
    snprintf(home, sizeof(home), "/home/%s", user);

    client_cmd_t cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = w->port;
    if (post_and_expect(net, &col, &cmd, 0) != 0) {
        w->err = 2;
        goto done;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_REGISTER;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", user);
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass12345");
    if (post_and_expect(net, &col, &cmd, (int)FSP_STATUS_CREATED) != 0) {
        w->err = 3;
        goto done;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", user);
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass12345");
    if (post_and_expect(net, &col, &cmd, (int)FSP_STATUS_OK) != 0) {
        w->err = 4;
        goto done;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_GET;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", home);
    if (post_and_expect(net, &col, &cmd, (int)FSP_STATUS_OK) != 0) {
        w->err = 5;
        goto done;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGOUT;
    if (post_and_expect(net, &col, &cmd, 0) != 0) {
        w->err = 6;
        goto done;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_DISCONNECT;
    if (post_and_expect(net, &col, &cmd, 0) != 0) {
        w->err = 7;
        goto done;
    }

done:
    client_net_stop(net);
    col_destroy(&col);
    return NULL;
}

/* @covers: UC01, UC02, UC03, UC13, NFR-C1, NFR-C3, NFR-F1, NFR-G1 */
static int test_probe6_five_concurrent_client_net_workers(void) {
    int fds_before = fsp_test_count_open_fds();

    m1_m2_server_ctx_t srv;
    CHECK(start_m1_m2_server(&srv) == 0, "start server for 5 client_net workers");

    pthread_t th[NET_WORKER_COUNT];
    net_worker_arg_t args[NET_WORKER_COUNT];
    for (int i = 0; i < NET_WORKER_COUNT; ++i) {
        args[i].index = i;
        args[i].port = srv.port;
        args[i].err = 0;
        CHECK(pthread_create(&th[i], NULL, client_net_worker, &args[i]) == 0,
              "spawn client_net worker");
    }

    for (int i = 0; i < NET_WORKER_COUNT; ++i) {
        pthread_join(th[i], NULL);
    }
    stop_m1_m2_server(&srv);

    for (int i = 0; i < NET_WORKER_COUNT; ++i) {
        CHECK(args[i].err == 0, "client_net concurrent worker failed");
    }

    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Test 3: Cô lập lỗi khi 1 client gửi header dị dạng (NFR-B2, NFR-D1)
 * ------------------------------------------------------------------------- */
typedef struct {
    int index;
    uint16_t port;
    int err;
} fault_worker_arg_t;

static void *healthy_load_worker(void *arg) {
    fault_worker_arg_t *w = (fault_worker_arg_t *)arg;
    w->err = 0;

    char user[32];
    char home[64];
    snprintf(user, sizeof(user), "safe_%d", w->index);
    snprintf(home, sizeof(home), "/home/%s", user);

    fsp_client_t cli;
    fsp_client_init(&cli);
    if (fsp_client_connect(&cli, "127.0.0.1", w->port) != 0) {
        w->err = 1;
        return NULL;
    }
    if (fsp_client_register(&cli, user, "pass12345") != (int)FSP_STATUS_CREATED ||
        fsp_client_login(&cli, user, "pass12345") != (int)FSP_STATUS_OK) {
        w->err = 2;
        goto cleanup;
    }

    for (int i = 0; i < 10; ++i) {
        fsp_perm_info_t info;
        if (fsp_client_ping(&cli) != 0 ||
            fsp_client_get_perm(&cli, home, &info) != (int)FSP_STATUS_OK) {
            w->err = 3;
            goto cleanup;
        }
    }

    if (fsp_client_logout(&cli) != 0) {
        w->err = 4;
    }

cleanup:
    fsp_client_disconnect(&cli);
    return NULL;
}

static void *rogue_malformed_worker(void *arg) {
    uint16_t port = *(uint16_t *)arg;
    int fd = fsp_connect("127.0.0.1", port);
    if (fd >= 0) {
        FSPHeader bad;
        memset(&bad, 0, sizeof(bad));
        bad.magic = FSP_MAGIC_BYTE;
        bad.type = (uint8_t)FSP_MSG_EVENT_REQ;
        bad.payload_len = htonl((uint32_t)(FSP_BUFFER_SIZE + 1024u));
        snprintf(bad.event, sizeof(bad.event), "%s", FSP_EV_AUTH_LOGIN);
        (void)send_exact(fd, &bad, sizeof(bad));
        fsp_close(fd);
    }
    return NULL;
}

/* @covers: NFR-C1, NFR-D1, NFR-B2, NFR-C3, NFR-G1 */
static int test_probe6_fault_isolation_under_load(void) {
    int fds_before = fsp_test_count_open_fds();

    m1_m2_server_ctx_t srv;
    CHECK(start_m1_m2_server(&srv) == 0, "start server for fault isolation");

    pthread_t th[NET_WORKER_COUNT];
    fault_worker_arg_t args[NET_WORKER_COUNT];
    for (int i = 0; i < NET_WORKER_COUNT; ++i) {
        args[i].index = i;
        args[i].port = srv.port;
        args[i].err = 0;
        CHECK(pthread_create(&th[i], NULL, healthy_load_worker, &args[i]) == 0,
              "spawn healthy worker");
    }

    pthread_t rogue_th;
    uint16_t port_copy = srv.port;
    CHECK(pthread_create(&rogue_th, NULL, rogue_malformed_worker, &port_copy) == 0,
          "spawn rogue worker");

    pthread_join(rogue_th, NULL);
    for (int i = 0; i < NET_WORKER_COUNT; ++i) {
        pthread_join(th[i], NULL);
    }
    stop_m1_m2_server(&srv);

    for (int i = 0; i < NET_WORKER_COUNT; ++i) {
        CHECK(args[i].err == 0, "healthy worker affected by rogue client");
    }

    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    int passed = 0;
    RUN_TEST(test_probe6_six_concurrent_fsp_clients, passed);
    RUN_TEST(test_probe6_five_concurrent_client_net_workers, passed);
    RUN_TEST(test_probe6_fault_isolation_under_load, passed);
    printf("All %d Probe 6 concurrency tests passed!\n", passed);
    return 0;
}
