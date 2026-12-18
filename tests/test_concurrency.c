/*
 * ============================================================================
 * Probe 6: Multi-Client Concurrency & Fault Isolation Tests (WBS M4.7)
 * @covers: UC01, UC02, UC03, UC13,
 *          NFR-B2, NFR-C1, NFR-C2, NFR-C3, NFR-D1, NFR-E2, NFR-F1, NFR-G1
 * ============================================================================
 */

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "client/client_net.h"
#include "client/fsp_client_api.h"
#include "common/FSPProtocol.h"
#include "common/fsp_crc32.h"
#include "common/fsp_json.h"
#include "common/fsp_packet.h"
#include "common/fsp_socket.h"
#include "server/fsp_auth_handler.h"
#include "server/fsp_dispatcher.h"
#include "server/fsp_perm.h"
#include "server/fsp_search.h"
#include "server/fsp_server.h"
#include "server/fsp_session.h"
#include "server/fsp_transfer.h"
#include "server/fsp_user.h"
#include "server/fsp_vfs.h"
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

    char saved_token[65];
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

/* ===========================================================================
 * Wave 3 — NFR-G5 Multi-Client Concurrency Stress Races (Isolated M1+M2+M3)
 * ========================================================================= */

static void g5_rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0)
        return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
                    continue;
                char child[PATH_MAX];
                int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
                if (n > 0 && (size_t)n < sizeof(child))
                    g5_rm_rf(child);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

static void g5_sleep_ms(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

static void g5_write_be64(uint8_t *dst, uint64_t v) {
    for (int i = 7; i >= 0; --i) {
        dst[i] = (uint8_t)(v & 0xFFu);
        v >>= 8;
    }
}

static void g5_write_be32(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)((v >> 24) & 0xFFu);
    dst[1] = (uint8_t)((v >> 16) & 0xFFu);
    dst[2] = (uint8_t)((v >> 8) & 0xFFu);
    dst[3] = (uint8_t)(v & 0xFFu);
}

typedef struct {
    fsp_server_t *srv;
    pthread_t thread;
    int srv_started;
    uint16_t port;
    char orig_cwd[PATH_MAX];
    char tmp_dir[64];
    int changed_dir;
    uint32_t admin_id;
    uint32_t owner_id;
    uint32_t racer_ids[CONC_CLIENT_COUNT];
} full_server_ctx_t;

static int start_full_server(full_server_ctx_t *ctx) {
    memset(ctx, 0, sizeof(*ctx));
    if (!getcwd(ctx->orig_cwd, sizeof(ctx->orig_cwd)))
        return -1;
    snprintf(ctx->tmp_dir, sizeof(ctx->tmp_dir), "/tmp/fsp_g5_XXXXXX");
    if (!mkdtemp(ctx->tmp_dir) || chdir(ctx->tmp_dir) != 0)
        return -1;
    ctx->changed_dir = 1;

    if (mkdir("storage", 0700) != 0 || mkdir("storage/server_root", 0755) != 0)
        return -1;
    if (fsp_user_db_init("storage/users.json") != 0 || fsp_session_init() != 0 ||
        fsp_perm_db_init("storage/permissions.json") != 0)
        return -1;

    char home[FSP_PATH_MAX];
    if (fsp_user_register("admin_seed", "adminpass123", NULL, &ctx->admin_id) !=
            (int)FSP_STATUS_CREATED ||
        fsp_vfs_prepare_home(ctx->admin_id, home) != FSP_STATUS_OK)
        return -1;
    if (fsp_user_register("shared_owner", "ownerpass123", NULL, &ctx->owner_id) !=
            (int)FSP_STATUS_CREATED ||
        fsp_vfs_prepare_home(ctx->owner_id, home) != FSP_STATUS_OK)
        return -1;

    /* Tạo thư mục /home/shared_owner/drop chia sẻ READ|WRITE cho 6 racer */
    if (mkdir("storage/server_root/home/shared_owner/drop", 0755) != 0 ||
        fsp_perm_register("/home/shared_owner/drop", ctx->owner_id, 0777, FSP_LEVEL_SHARED) !=
            (int)FSP_STATUS_CREATED)
        return -1;
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        char uname[32];
        snprintf(uname, sizeof(uname), "racer_%d", i);
        if (fsp_user_register(uname, "racerpass123", NULL, &ctx->racer_ids[i]) !=
                (int)FSP_STATUS_CREATED ||
            fsp_vfs_prepare_home(ctx->racer_ids[i], home) != FSP_STATUS_OK ||
            fsp_perm_grant(ctx->owner_id, "/home/shared_owner/drop", ctx->racer_ids[i],
                           (uint8_t)(FSP_ACCESS_READ | FSP_ACCESS_WRITE)) != (int)FSP_STATUS_OK)
            return -1;
    }

    dispatcher_reset();
    fsp_auth_register_handlers();
    if (fsp_vfs_register_handlers() != 0 || fsp_transfer_register_handlers() != 0 ||
        fsp_search_register_handlers() != 0)
        return -1;

    ctx->srv = fsp_server_create(0, 32);
    if (!ctx->srv)
        return -1;
    fsp_server_set_verbose(ctx->srv, 0);
    ctx->port = fsp_server_port(ctx->srv);
    if (ctx->port == 0 || pthread_create(&ctx->thread, NULL, run_server_thread, ctx->srv) != 0)
        return -1;
    ctx->srv_started = 1;
    return 0;
}

static void stop_full_server(full_server_ctx_t *ctx) {
    if (ctx->srv) {
        fsp_server_request_stop(ctx->srv);
        if (ctx->srv_started)
            pthread_join(ctx->thread, NULL);
        fsp_server_destroy(ctx->srv);
        ctx->srv = NULL;
    }
    dispatcher_reset();
    fsp_session_destroy_all();
    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    if (ctx->changed_dir) {
        if (chdir(ctx->orig_cwd) != 0)
            fprintf(stderr, "[warn] failed to restore orig_cwd\n");
        ctx->changed_dir = 0;
    }
    if (ctx->tmp_dir[0]) {
        g5_rm_rf(ctx->tmp_dir);
        ctx->tmp_dir[0] = '\0';
    }
}

/* --- Race 1: 6 threads racing AUTH_REGISTER on exact same username --- */
typedef struct {
    uint16_t port;
    pthread_barrier_t *barrier;
    int status;
} dup_reg_arg_t;

static void *dup_reg_worker(void *arg) {
    dup_reg_arg_t *w = (dup_reg_arg_t *)arg;
    fsp_client_t cli;
    fsp_client_init(&cli);
    if (fsp_client_connect(&cli, "127.0.0.1", w->port) != 0) {
        w->status = -1;
        pthread_barrier_wait(w->barrier);
        return NULL;
    }
    pthread_barrier_wait(w->barrier);
    w->status = fsp_client_register(&cli, "race_dup_user", "secret123");
    fsp_client_disconnect(&cli);
    return NULL;
}

/* @covers: UC01, FR-1.1, NFR-C1, NFR-C2, NFR-C3, NFR-G5 */
static int test_nfr_g5_race_duplicate_register(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    full_server_ctx_t srv;
    pthread_barrier_t barrier;
    int barrier_ready = 0;

    if (start_full_server(&srv) != 0 ||
        pthread_barrier_init(&barrier, NULL, CONC_CLIENT_COUNT) != 0) {
        rc = 1;
        goto cleanup;
    }
    barrier_ready = 1;

    pthread_t th[CONC_CLIENT_COUNT];
    dup_reg_arg_t args[CONC_CLIENT_COUNT];
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        args[i].port = srv.port;
        args[i].barrier = &barrier;
        args[i].status = -1;
        if (pthread_create(&th[i], NULL, dup_reg_worker, &args[i]) != 0) {
            rc = 1;
            goto cleanup;
        }
    }
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i)
        pthread_join(th[i], NULL);

    int created = 0, conflicts = 0;
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        if (args[i].status == (int)FSP_STATUS_CREATED)
            ++created;
        else if (args[i].status == (int)FSP_STATUS_CONFLICT)
            ++conflicts;
    }
    if (created != 1 || conflicts != CONC_CLIENT_COUNT - 1) {
        fprintf(stderr, "[FAIL] dup register race expected 1x201 5x409 (got %d/%d)\n", created,
                conflicts);
        rc = 1;
        goto cleanup;
    }

    /* Đọc lại users.json và đăng nhập bằng tài khoản thắng cuộc */
    if (fsp_user_db_init("storage/users.json") != 0 ||
        fsp_user_find_by_name("race_dup_user", NULL) != 0) {
        fprintf(stderr, "[FAIL] race_dup_user missing after DB reload\n");
        rc = 1;
        goto cleanup;
    }

cleanup:
    if (barrier_ready)
        pthread_barrier_destroy(&barrier);
    stop_full_server(&srv);
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

/* --- Race 2: 6 threads racing FILE_UPLOAD_REQ to same file target --- */
#define G5_FILE_SIZE (130u * 1024u)

typedef struct {
    int idx;
    uint16_t port;
    pthread_barrier_t *barrier;
    char local_path[512];
    int status;
} upload_race_arg_t;

static void *upload_file_race_worker(void *arg) {
    upload_race_arg_t *w = (upload_race_arg_t *)arg;
    char uname[32];
    snprintf(uname, sizeof(uname), "racer_%d", w->idx);
    fsp_client_t cli;
    fsp_client_init(&cli);
    if (fsp_client_connect(&cli, "127.0.0.1", w->port) != 0 ||
        fsp_client_login(&cli, uname, "racerpass123") != (int)FSP_STATUS_OK) {
        w->status = -1;
        pthread_barrier_wait(w->barrier);
        fsp_client_disconnect(&cli);
        return NULL;
    }
    pthread_barrier_wait(w->barrier);
    w->status = fsp_client_upload_file(&cli, w->local_path, "/home/shared_owner/drop/contested.bin",
                                       NULL, NULL);
    (void)fsp_client_logout(&cli);
    fsp_client_disconnect(&cli);
    return NULL;
}

/* @covers: UC08, FR-3.1, NFR-A3, NFR-C1, NFR-C2, NFR-C3, NFR-G5 */
static int test_nfr_g5_race_same_file_upload(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    full_server_ctx_t srv;
    pthread_barrier_t barrier;
    int barrier_ready = 0;
    uint8_t *buf = (uint8_t *)malloc(G5_FILE_SIZE);

    if (!buf || start_full_server(&srv) != 0 ||
        pthread_barrier_init(&barrier, NULL, CONC_CLIENT_COUNT) != 0) {
        rc = 1;
        goto cleanup;
    }
    barrier_ready = 1;

    if (mkdir("local_src", 0755) != 0) {
        rc = 1;
        goto cleanup;
    }
    pthread_t th[CONC_CLIENT_COUNT];
    upload_race_arg_t args[CONC_CLIENT_COUNT];
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        args[i].idx = i;
        args[i].port = srv.port;
        args[i].barrier = &barrier;
        args[i].status = -1;
        snprintf(args[i].local_path, sizeof(args[i].local_path), "local_src/f_%d.bin", i);
        memset(buf, (int)(0x30 + i), G5_FILE_SIZE);
        FILE *fp = fopen(args[i].local_path, "wb");
        if (!fp || fwrite(buf, 1, G5_FILE_SIZE, fp) != G5_FILE_SIZE || fclose(fp) != 0) {
            rc = 1;
            goto cleanup;
        }
    }
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        if (pthread_create(&th[i], NULL, upload_file_race_worker, &args[i]) != 0) {
            rc = 1;
            goto cleanup;
        }
    }
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i)
        pthread_join(th[i], NULL);

    int winner = -1, winners = 0, conflicts = 0;
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        if (args[i].status == (int)FSP_STATUS_OK || args[i].status == (int)FSP_STATUS_CREATED) {
            winner = i;
            ++winners;
        } else if (args[i].status == (int)FSP_STATUS_CONFLICT) {
            ++conflicts;
        }
    }
    if (winners != 1 || conflicts != CONC_CLIENT_COUNT - 1) {
        fprintf(stderr, "[FAIL] file upload race expected 1 winner & 5x409 (got %d/%d)\n", winners,
                conflicts);
        rc = 1;
        goto cleanup;
    }
    if (fsp_test_has_part_files("storage/server_root/home/shared_owner/drop") != 0) {
        fprintf(stderr, "[FAIL] leftover .part file after upload race\n");
        rc = 1;
        goto cleanup;
    }

    /* Xác minh tệp đích nguyên vẹn 100% theo byte của luồng thắng cuộc */
    FILE *fp = fopen("storage/server_root/home/shared_owner/drop/contested.bin", "rb");
    if (!fp || fread(buf, 1, G5_FILE_SIZE, fp) != G5_FILE_SIZE || fclose(fp) != 0) {
        fprintf(stderr, "[FAIL] could not read winning uploaded file\n");
        rc = 1;
        goto cleanup;
    }
    uint8_t expect = (uint8_t)(0x30 + winner);
    for (size_t i = 0; i < G5_FILE_SIZE; ++i) {
        if (buf[i] != expect) {
            fprintf(stderr, "[FAIL] winning file corrupted at byte %zu\n", i);
            rc = 1;
            goto cleanup;
        }
    }

cleanup:
    free(buf);
    if (barrier_ready)
        pthread_barrier_destroy(&barrier);
    stop_full_server(&srv);
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

/* --- Race 3: 6 threads racing FOLDER_UPLOAD_REQ to same target dir --- */
static void *upload_folder_race_worker(void *arg) {
    upload_race_arg_t *w = (upload_race_arg_t *)arg;
    char uname[32];
    snprintf(uname, sizeof(uname), "racer_%d", w->idx);
    fsp_client_t cli;
    fsp_client_init(&cli);
    if (fsp_client_connect(&cli, "127.0.0.1", w->port) != 0 ||
        fsp_client_login(&cli, uname, "racerpass123") != (int)FSP_STATUS_OK) {
        w->status = -1;
        pthread_barrier_wait(w->barrier);
        fsp_client_disconnect(&cli);
        return NULL;
    }
    pthread_barrier_wait(w->barrier);
    w->status = fsp_client_upload_folder(&cli, w->local_path,
                                         "/home/shared_owner/drop/contested_dir", NULL, NULL);
    (void)fsp_client_logout(&cli);
    fsp_client_disconnect(&cli);
    return NULL;
}

/* @covers: UC10, FR-3.5, NFR-A3, NFR-C1, NFR-C2, NFR-C3, NFR-G5 */
static int test_nfr_g5_race_same_folder_upload(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    full_server_ctx_t srv;
    pthread_barrier_t barrier;
    int barrier_ready = 0;
    const size_t fsz = 70u * 1024u;
    uint8_t *buf = (uint8_t *)malloc(fsz);

    if (!buf || start_full_server(&srv) != 0 ||
        pthread_barrier_init(&barrier, NULL, CONC_CLIENT_COUNT) != 0) {
        rc = 1;
        goto cleanup;
    }
    barrier_ready = 1;

    if (mkdir("local_dirs", 0755) != 0) {
        rc = 1;
        goto cleanup;
    }
    pthread_t th[CONC_CLIENT_COUNT];
    upload_race_arg_t args[CONC_CLIENT_COUNT];
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        args[i].idx = i;
        args[i].port = srv.port;
        args[i].barrier = &barrier;
        args[i].status = -1;
        snprintf(args[i].local_path, sizeof(args[i].local_path), "local_dirs/d_%d", i);
        char sub[600], fpath[640];
        snprintf(sub, sizeof(sub), "%s/sub", args[i].local_path);
        snprintf(fpath, sizeof(fpath), "%s/data.bin", sub);
        if (mkdir(args[i].local_path, 0755) != 0 || mkdir(sub, 0755) != 0) {
            rc = 1;
            goto cleanup;
        }
        memset(buf, (int)(0x61 + i), fsz);
        FILE *fp = fopen(fpath, "wb");
        if (!fp || fwrite(buf, 1, fsz, fp) != fsz || fclose(fp) != 0) {
            rc = 1;
            goto cleanup;
        }
    }
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        if (pthread_create(&th[i], NULL, upload_folder_race_worker, &args[i]) != 0) {
            rc = 1;
            goto cleanup;
        }
    }
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i)
        pthread_join(th[i], NULL);

    int winner = -1, winners = 0, conflicts = 0;
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        if (args[i].status == (int)FSP_STATUS_OK || args[i].status == (int)FSP_STATUS_CREATED) {
            winner = i;
            ++winners;
        } else if (args[i].status == (int)FSP_STATUS_CONFLICT) {
            ++conflicts;
        }
    }
    if (winners != 1 || conflicts != CONC_CLIENT_COUNT - 1) {
        fprintf(stderr, "[FAIL] folder upload race expected 1 winner & 5x409 (got %d/%d)\n",
                winners, conflicts);
        rc = 1;
        goto cleanup;
    }
    if (fsp_test_has_part_files("storage/server_root/home/shared_owner/drop/contested_dir/sub") !=
        0) {
        fprintf(stderr, "[FAIL] leftover .part after folder upload race\n");
        rc = 1;
        goto cleanup;
    }

    FILE *fp = fopen("storage/server_root/home/shared_owner/drop/contested_dir/sub/data.bin", "rb");
    if (!fp || fread(buf, 1, fsz, fp) != fsz || fclose(fp) != 0) {
        fprintf(stderr, "[FAIL] winning folder file missing\n");
        rc = 1;
        goto cleanup;
    }
    uint8_t expect = (uint8_t)(0x61 + winner);
    for (size_t i = 0; i < fsz; ++i) {
        if (buf[i] != expect) {
            fprintf(stderr, "[FAIL] winning folder file corrupted at %zu\n", i);
            rc = 1;
            goto cleanup;
        }
    }

cleanup:
    free(buf);
    if (barrier_ready)
        pthread_barrier_destroy(&barrier);
    stop_full_server(&srv);
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

/* --- Race 4: FS_RENAME & FS_DELETE racing against an active upload (409 busy) --- */
typedef struct {
    int mode; /* 0 = rename dir, 1 = rename existing -> active.bin, 2 = delete dir */
    uint16_t port;
    pthread_barrier_t *barrier;
    int all_409;
} busy_racer_arg_t;

static void *busy_upload_racer(void *arg) {
    busy_racer_arg_t *w = (busy_racer_arg_t *)arg;
    w->all_409 = 1;
    fsp_client_t cli;
    fsp_client_init(&cli);
    if (fsp_client_connect(&cli, "127.0.0.1", w->port) != 0 ||
        fsp_client_login(&cli, "shared_owner", "ownerpass123") != (int)FSP_STATUS_OK) {
        w->all_409 = 0;
        pthread_barrier_wait(w->barrier);
        fsp_client_disconnect(&cli);
        return NULL;
    }
    pthread_barrier_wait(w->barrier);
    for (int k = 0; k < 5; ++k) {
        int st = -1;
        if (w->mode == 0) {
            st = fsp_client_rename(&cli, "/home/shared_owner/drop/busy_dir", "renamed_dir");
        } else if (w->mode == 1) {
            st = fsp_client_rename(&cli, "/home/shared_owner/drop/busy_dir/existing.bin",
                                   "active.bin");
        } else {
            st = fsp_client_delete(&cli, "/home/shared_owner/drop/busy_dir");
        }
        if (st != (int)FSP_STATUS_CONFLICT) {
            w->all_409 = 0;
            break;
        }
    }
    (void)fsp_client_logout(&cli);
    fsp_client_disconnect(&cli);
    return NULL;
}

/* @covers: UC07, UC08, FR-2.5, FR-2.6, FR-3.1, NFR-C2, NFR-C3, NFR-G5 */
static int test_nfr_g5_race_rename_delete_vs_active_upload(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    full_server_ctx_t srv;
    pthread_barrier_t barrier;
    int barrier_ready = 0;
    fsp_client_t up;
    fsp_client_init(&up);
    uint8_t *chunk_frame = (uint8_t *)malloc(FSP_CHUNK_HEADER_SIZE + FSP_DEFAULT_CHUNK_SIZE);

    if (!chunk_frame || start_full_server(&srv) != 0 ||
        pthread_barrier_init(&barrier, NULL, CONC_CLIENT_COUNT) != 0) {
        rc = 1;
        goto cleanup;
    }
    barrier_ready = 1;

    if (mkdir("storage/server_root/home/shared_owner/drop/busy_dir", 0755) != 0 ||
        fsp_perm_register("/home/shared_owner/drop/busy_dir", srv.owner_id, 0755,
                          FSP_LEVEL_PRIVATE) != (int)FSP_STATUS_CREATED) {
        rc = 1;
        goto cleanup;
    }
    FILE *efp = fopen("storage/server_root/home/shared_owner/drop/busy_dir/existing.bin", "wb");
    if (!efp || fwrite("OLD", 1, 3, efp) != 3 || fclose(efp) != 0 ||
        fsp_perm_register("/home/shared_owner/drop/busy_dir/existing.bin", srv.owner_id, 0644,
                          FSP_LEVEL_PRIVATE) != (int)FSP_STATUS_CREATED) {
        rc = 1;
        goto cleanup;
    }

    /* Bắt đầu upload 2 chunk (128 KB) và dừng giữa chunk 0 và chunk 1 */
    if (fsp_client_connect(&up, "127.0.0.1", srv.port) != 0 ||
        fsp_client_login(&up, "shared_owner", "ownerpass123") != (int)FSP_STATUS_OK) {
        rc = 1;
        goto cleanup;
    }
    char req_json[256];
    snprintf(req_json, sizeof(req_json),
             "{\"token\":\"%s\",\"path\":\"/home/shared_owner/drop/busy_dir/active.bin\",\"size\":"
             "131072}",
             up.token);
    if (fsp_send_frame(up.fd, FSP_MSG_EVENT_REQ, FSP_EV_FILE_UPLOAD_REQ, req_json,
                       (uint32_t)strlen(req_json)) != 0) {
        rc = 1;
        goto cleanup;
    }
    fsp_frame_t resp;
    char tx_id[FSP_UUID_MAX_LEN] = {0};
    if (fsp_recv_frame(up.fd, &resp) != 0) {
        rc = 1;
        goto cleanup;
    }
    long long st = 0;
    int got_tx =
        (resp.payload && fsp_json_get_int((const char *)resp.payload, "status", &st) == 0 &&
         st == 200 &&
         fsp_json_get_str((const char *)resp.payload, "transfer_id", tx_id, sizeof(tx_id)) == 0);
    fsp_frame_free(&resp);
    if (!got_tx) {
        rc = 1;
        goto cleanup;
    }

    /* Gửi chunk 0 (64 KB) */
    memset(chunk_frame, 0, FSP_CHUNK_HEADER_SIZE);
    snprintf((char *)chunk_frame, FSP_UUID_MAX_LEN, "%s", tx_id);
    g5_write_be64(chunk_frame + 64, 0u);
    g5_write_be64(chunk_frame + 72, 2u);
    g5_write_be32(chunk_frame + 80, FSP_DEFAULT_CHUNK_SIZE);
    memset(chunk_frame + FSP_CHUNK_HEADER_SIZE, 0xAB, FSP_DEFAULT_CHUNK_SIZE);
    g5_write_be32(chunk_frame + 84,
                  fsp_crc32(chunk_frame + FSP_CHUNK_HEADER_SIZE, FSP_DEFAULT_CHUNK_SIZE));
    if (fsp_send_frame(up.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", chunk_frame,
                       FSP_CHUNK_HEADER_SIZE + FSP_DEFAULT_CHUNK_SIZE) != 0) {
        rc = 1;
        goto cleanup;
    }

    /* 6 luồng đồng thời cố rename/delete thư mục & đích đang upload -> 100% nhận 409 busy */
    pthread_t th[CONC_CLIENT_COUNT];
    busy_racer_arg_t args[CONC_CLIENT_COUNT];
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        args[i].mode = i % 3;
        args[i].port = srv.port;
        args[i].barrier = &barrier;
        args[i].all_409 = 0;
        if (pthread_create(&th[i], NULL, busy_upload_racer, &args[i]) != 0) {
            rc = 1;
            goto cleanup;
        }
    }
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i)
        pthread_join(th[i], NULL);

    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        if (!args[i].all_409) {
            fprintf(stderr, "[FAIL] racer #%d (mode=%d) did not receive 409 busy\n", i,
                    args[i].mode);
            rc = 1;
            goto cleanup;
        }
    }

    /* Hoàn tất chunk 1 + FILE_UPLOAD_FINISH -> commit thành công 201 */
    g5_write_be64(chunk_frame + 64, 1u);
    memset(chunk_frame + FSP_CHUNK_HEADER_SIZE, 0xCD, FSP_DEFAULT_CHUNK_SIZE);
    g5_write_be32(chunk_frame + 84,
                  fsp_crc32(chunk_frame + FSP_CHUNK_HEADER_SIZE, FSP_DEFAULT_CHUNK_SIZE));
    if (fsp_send_frame(up.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", chunk_frame,
                       FSP_CHUNK_HEADER_SIZE + FSP_DEFAULT_CHUNK_SIZE) != 0) {
        rc = 1;
        goto cleanup;
    }
    snprintf(req_json, sizeof(req_json), "{\"token\":\"%s\",\"transfer_id\":\"%s\"}", up.token,
             tx_id);
    if (fsp_send_frame(up.fd, FSP_MSG_EVENT_REQ, FSP_EV_FILE_UPLOAD_FINISH, req_json,
                       (uint32_t)strlen(req_json)) != 0 ||
        fsp_recv_frame(up.fd, &resp) != 0) {
        rc = 1;
        goto cleanup;
    }
    st = 0;
    int fin_ok =
        (resp.payload && fsp_json_get_int((const char *)resp.payload, "status", &st) == 0 &&
         st == (long long)FSP_STATUS_CREATED);
    fsp_frame_free(&resp);
    if (!fin_ok ||
        fsp_test_has_part_files("storage/server_root/home/shared_owner/drop/busy_dir") != 0) {
        fprintf(stderr, "[FAIL] active upload finish failed or left .part\n");
        rc = 1;
        goto cleanup;
    }
    (void)fsp_client_logout(&up);

cleanup:
    free(chunk_frame);
    fsp_client_disconnect(&up);
    if (barrier_ready)
        pthread_barrier_destroy(&barrier);
    stop_full_server(&srv);
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

/* --- Race 5: Burst of 6 abrupt client disconnects mid-chunk --- */
typedef struct {
    int idx;
    uint16_t port;
    pthread_barrier_t *barrier;
    char leaked_token[65];
    int ok;
} abort_burst_arg_t;

static void *abrupt_disconnect_worker(void *arg) {
    abort_burst_arg_t *w = (abort_burst_arg_t *)arg;
    w->ok = 0;
    w->leaked_token[0] = '\0';
    char uname[32];
    snprintf(uname, sizeof(uname), "racer_%d", w->idx);
    fsp_client_t cli;
    fsp_client_init(&cli);
    uint8_t *cf = (uint8_t *)malloc(FSP_CHUNK_HEADER_SIZE + FSP_DEFAULT_CHUNK_SIZE);
    if (!cf || fsp_client_connect(&cli, "127.0.0.1", w->port) != 0 ||
        fsp_client_login(&cli, uname, "racerpass123") != (int)FSP_STATUS_OK) {
        pthread_barrier_wait(w->barrier);
        free(cf);
        fsp_client_disconnect(&cli);
        return NULL;
    }
    snprintf(w->leaked_token, sizeof(w->leaked_token), "%s", cli.token);

    char req[256];
    snprintf(req, sizeof(req),
             "{\"token\":\"%s\",\"path\":\"/home/shared_owner/drop/abort_%d.bin\",\"size\":131072}",
             cli.token, w->idx);
    if (fsp_send_frame(cli.fd, FSP_MSG_EVENT_REQ, FSP_EV_FILE_UPLOAD_REQ, req,
                       (uint32_t)strlen(req)) != 0) {
        pthread_barrier_wait(w->barrier);
        free(cf);
        fsp_client_disconnect(&cli);
        return NULL;
    }
    fsp_frame_t resp;
    char tx_id[FSP_UUID_MAX_LEN] = {0};
    long long st = 0;
    if (fsp_recv_frame(cli.fd, &resp) == 0) {
        if (resp.payload && fsp_json_get_int((const char *)resp.payload, "status", &st) == 0 &&
            st == 200) {
            fsp_json_get_str((const char *)resp.payload, "transfer_id", tx_id, sizeof(tx_id));
        }
        fsp_frame_free(&resp);
    }

    pthread_barrier_wait(w->barrier);
    if (tx_id[0] != '\0') {
        memset(cf, 0, FSP_CHUNK_HEADER_SIZE);
        snprintf((char *)cf, FSP_UUID_MAX_LEN, "%s", tx_id);
        g5_write_be64(cf + 64, 0u);
        g5_write_be64(cf + 72, 2u);
        g5_write_be32(cf + 80, FSP_DEFAULT_CHUNK_SIZE);
        memset(cf + FSP_CHUNK_HEADER_SIZE, 0x55, FSP_DEFAULT_CHUNK_SIZE);
        g5_write_be32(cf + 84, fsp_crc32(cf + FSP_CHUNK_HEADER_SIZE, FSP_DEFAULT_CHUNK_SIZE));
        /* Gửi 1 chunk rồi ngắt TCP đột ngột KHÔNG gửi chunk 1 / FINISH / LOGOUT */
        if (fsp_send_frame(cli.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", cf,
                           FSP_CHUNK_HEADER_SIZE + FSP_DEFAULT_CHUNK_SIZE) == 0) {
            w->ok = 1;
        }
    }
    free(cf);
    fsp_client_disconnect(&cli);
    return NULL;
}

/* @covers: UC08, FR-3.1, NFR-A3, NFR-C3, NFR-D1, NFR-G5 */
static int test_nfr_g5_abrupt_disconnect_burst_mid_chunk(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    full_server_ctx_t srv;
    pthread_barrier_t barrier;
    int barrier_ready = 0;
    fsp_client_t verify;
    fsp_client_init(&verify);

    if (start_full_server(&srv) != 0 ||
        pthread_barrier_init(&barrier, NULL, CONC_CLIENT_COUNT) != 0) {
        rc = 1;
        goto cleanup;
    }
    barrier_ready = 1;

    pthread_t th[CONC_CLIENT_COUNT];
    abort_burst_arg_t args[CONC_CLIENT_COUNT];
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        args[i].idx = i;
        args[i].port = srv.port;
        args[i].barrier = &barrier;
        args[i].ok = 0;
        if (pthread_create(&th[i], NULL, abrupt_disconnect_worker, &args[i]) != 0) {
            rc = 1;
            goto cleanup;
        }
    }
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i)
        pthread_join(th[i], NULL);

    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        if (!args[i].ok) {
            fprintf(stderr, "[FAIL] abrupt burst worker #%d failed setup\n", i);
            rc = 1;
            goto cleanup;
        }
    }

    /* Chờ toàn bộ 6 thread server dọn cleanup xong trong < 2s */
    for (int waited = 0; waited < 2000 && fsp_server_active_clients(srv.srv) > 0; waited += 10)
        g5_sleep_ms(10);
    if (fsp_server_active_clients(srv.srv) != 0) {
        fprintf(stderr, "[FAIL] server threads did not finish cleanup after abrupt burst\n");
        rc = 1;
        goto cleanup;
    }
    if (fsp_test_has_part_files("storage/server_root/home/shared_owner/drop") != 0) {
        fprintf(stderr, "[FAIL] leftover .part after abrupt disconnect burst\n");
        rc = 1;
        goto cleanup;
    }
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        if (fsp_session_validate(args[i].leaked_token, NULL) == 0) {
            fprintf(stderr, "[FAIL] session #%d survived abrupt TCP disconnect\n", i);
            rc = 1;
            goto cleanup;
        }
    }

    /* Xác minh toàn bộ 6 đường dẫn đã được nhả hoàn toàn -> upload lại thành công 201 */
    FILE *src = fopen("retry_ok.bin", "wb");
    if (!src || fwrite("RETRY_OK", 1, 8, src) != 8 || fclose(src) != 0) {
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_connect(&verify, "127.0.0.1", srv.port) != 0 ||
        fsp_client_login(&verify, "shared_owner", "ownerpass123") != (int)FSP_STATUS_OK) {
        rc = 1;
        goto cleanup;
    }
    for (int i = 0; i < CONC_CLIENT_COUNT; ++i) {
        char rpath[128];
        snprintf(rpath, sizeof(rpath), "/home/shared_owner/drop/abort_%d.bin", i);
        int st = fsp_client_upload_file(&verify, "retry_ok.bin", rpath, NULL, NULL);
        if (st != (int)FSP_STATUS_OK && st != (int)FSP_STATUS_CREATED) {
            fprintf(stderr, "[FAIL] re-upload after abrupt disconnect #%d failed (%d)\n", i, st);
            rc = 1;
            goto cleanup;
        }
    }
    (void)fsp_client_logout(&verify);

cleanup:
    fsp_client_disconnect(&verify);
    if (barrier_ready)
        pthread_barrier_destroy(&barrier);
    stop_full_server(&srv);
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

/* --- Race 6: Concurrent auth lockout + PERM_SET/GRANT/GET storm under TSan --- */
typedef struct {
    int role; /* 0 = bad login storm, 1 = perm storm */
    int idx;
    uint16_t port;
    pthread_barrier_t *barrier;
    int err;
} storm_arg_t;

static void *lockout_and_perm_storm_worker(void *arg) {
    storm_arg_t *w = (storm_arg_t *)arg;
    w->err = 0;
    fsp_client_t cli;
    fsp_client_init(&cli);
    if (fsp_client_connect(&cli, "127.0.0.1", w->port) != 0) {
        w->err = 1;
        pthread_barrier_wait(w->barrier);
        return NULL;
    }
    if (w->role == 1) {
        if (fsp_client_login(&cli, "shared_owner", "ownerpass123") != (int)FSP_STATUS_OK) {
            w->err = 2;
            pthread_barrier_wait(w->barrier);
            fsp_client_disconnect(&cli);
            return NULL;
        }
    }
    pthread_barrier_wait(w->barrier);

    if (w->role == 0) {
        for (int k = 0; k < 3; ++k) {
            if (fsp_client_login(&cli, "racer_0", "wrong_pass_storm") !=
                (int)FSP_STATUS_UNAUTHORIZED) {
                w->err = 3;
                break;
            }
        }
    } else {
        for (int k = 0; k < 6; ++k) {
            const char *lvl = (k % 2 == 0) ? "SHARED" : "PUBLIC";
            fsp_perm_info_t info;
            if (fsp_client_set_perm(&cli, "/home/shared_owner/drop/storm.txt", "0644", lvl,
                                    false) != (int)FSP_STATUS_OK ||
                fsp_client_grant_perm(&cli, "/home/shared_owner/drop/storm.txt", "racer_1",
                                      FSP_ACCESS_READ, false) != (int)FSP_STATUS_OK ||
                fsp_client_get_perm(&cli, "/home/shared_owner/drop/storm.txt", &info) !=
                    (int)FSP_STATUS_OK) {
                w->err = 4;
                break;
            }
        }
        (void)fsp_client_logout(&cli);
    }

    fsp_client_disconnect(&cli);
    return NULL;
}

/* @covers: UC02, UC13, FR-1.2, FR-6.4, NFR-C2, NFR-C3, NFR-E4, NFR-G5 */
static int test_nfr_g5_concurrent_lockout_and_perm_storm(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    full_server_ctx_t srv;
    pthread_barrier_t barrier;
    int barrier_ready = 0;
    enum { TOTAL_STORM = 8 }; /* 4 auth lockout attackers + 4 perm updaters */

    if (start_full_server(&srv) != 0 || pthread_barrier_init(&barrier, NULL, TOTAL_STORM) != 0) {
        rc = 1;
        goto cleanup;
    }
    barrier_ready = 1;

    FILE *sfp = fopen("storage/server_root/home/shared_owner/drop/storm.txt", "wb");
    if (!sfp || fwrite("STORM", 1, 5, sfp) != 5 || fclose(sfp) != 0 ||
        fsp_perm_register("/home/shared_owner/drop/storm.txt", srv.owner_id, 0644,
                          FSP_LEVEL_SHARED) != (int)FSP_STATUS_CREATED) {
        rc = 1;
        goto cleanup;
    }

    pthread_t th[TOTAL_STORM];
    storm_arg_t args[TOTAL_STORM];
    for (int i = 0; i < TOTAL_STORM; ++i) {
        args[i].role = (i < 4) ? 0 : 1;
        args[i].idx = i;
        args[i].port = srv.port;
        args[i].barrier = &barrier;
        args[i].err = 0;
        if (pthread_create(&th[i], NULL, lockout_and_perm_storm_worker, &args[i]) != 0) {
            rc = 1;
            goto cleanup;
        }
    }
    for (int i = 0; i < TOTAL_STORM; ++i)
        pthread_join(th[i], NULL);

    for (int i = 0; i < TOTAL_STORM; ++i) {
        if (args[i].err != 0) {
            fprintf(stderr, "[FAIL] storm worker #%d (role=%d) err=%d\n", i, args[i].role,
                    args[i].err);
            rc = 1;
            goto cleanup;
        }
    }
    if (!fsp_user_is_locked_out("racer_0")) {
        fprintf(stderr, "[FAIL] racer_0 must be locked out after 12 concurrent failed logins\n");
        rc = 1;
        goto cleanup;
    }

cleanup:
    if (barrier_ready)
        pthread_barrier_destroy(&barrier);
    stop_full_server(&srv);
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    int passed = 0;
    RUN_TEST(test_probe6_six_concurrent_fsp_clients, passed);
    RUN_TEST(test_probe6_five_concurrent_client_net_workers, passed);
    RUN_TEST(test_probe6_fault_isolation_under_load, passed);
    RUN_TEST(test_nfr_g5_race_duplicate_register, passed);
    RUN_TEST(test_nfr_g5_race_same_file_upload, passed);
    RUN_TEST(test_nfr_g5_race_same_folder_upload, passed);
    RUN_TEST(test_nfr_g5_race_rename_delete_vs_active_upload, passed);
    RUN_TEST(test_nfr_g5_abrupt_disconnect_burst_mid_chunk, passed);
    RUN_TEST(test_nfr_g5_concurrent_lockout_and_perm_storm, passed);
    printf("All %d Probe 6 + NFR-G5 concurrency tests passed!\n", passed);
    return 0;
}
