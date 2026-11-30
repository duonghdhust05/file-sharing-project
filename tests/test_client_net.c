/*
 * ============================================================================
 * Adversarial 3-Layer Tests for Client Multi-threaded Network Layer (M4.2)
 * Covers: UC01-UC13, NFR-B1, NFR-C3, NFR-D1, NFR-F1, NFR-F4, NFR-G1
 * ============================================================================
 */

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "client/client_net.h"
#include "common/FSPProtocol.h"
#include "common/fsp_crc32.h"
#include "common/fsp_json.h"
#include "common/fsp_packet.h"
#include "server/fsp_auth_handler.h"
#include "server/fsp_dispatcher.h"
#include "server/fsp_perm.h"
#include "server/fsp_server.h"
#include "server/fsp_session.h"
#include "server/fsp_user.h"
#include "test_util.h"

/* ---------------------------------------------------------------------------
 * Thread-safe event collector (thay cho GTK g_idle_add trong test headless)
 * ------------------------------------------------------------------------- */
#define MAX_COLLECTED_EVENTS 256

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    client_net_event_t *events[MAX_COLLECTED_EVENTS];
    size_t count;
} ev_collector_t;

static void collector_init(ev_collector_t *c) {
    pthread_mutex_init(&c->mu, NULL);
    pthread_cond_init(&c->cv, NULL);
    c->count = 0;
}

static void collector_destroy(ev_collector_t *c) {
    pthread_mutex_lock(&c->mu);
    for (size_t i = 0; i < c->count; ++i) {
        client_net_event_free(c->events[i]);
        c->events[i] = NULL;
    }
    c->count = 0;
    pthread_mutex_unlock(&c->mu);
    pthread_cond_destroy(&c->cv);
    pthread_mutex_destroy(&c->mu);
}

static void collect_cb(client_net_event_t *ev, void *ui_ctx) {
    ev_collector_t *c = (ev_collector_t *)ui_ctx;
    pthread_mutex_lock(&c->mu);
    if (c->count < MAX_COLLECTED_EVENTS) {
        c->events[c->count++] = ev;
        pthread_cond_broadcast(&c->cv);
    } else {
        client_net_event_free(ev);
    }
    pthread_mutex_unlock(&c->mu);
}

static int collector_wait_result(ev_collector_t *c, uint64_t req_id, client_net_event_t *out_copy) {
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
        int rc = pthread_cond_timedwait(&c->cv, &c->mu, &ts);
        if (rc != 0) {
            pthread_mutex_unlock(&c->mu);
            return -1;
        }
    }
}

static void be64_write(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)(v >> 56);
    p[1] = (uint8_t)(v >> 48);
    p[2] = (uint8_t)(v >> 40);
    p[3] = (uint8_t)(v >> 32);
    p[4] = (uint8_t)(v >> 24);
    p[5] = (uint8_t)(v >> 16);
    p[6] = (uint8_t)(v >> 8);
    p[7] = (uint8_t)v;
}

static void be32_write(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t be32_read(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* ---------------------------------------------------------------------------
 * Layer 1: Lifecycle, Fail-Closed Start & Clean Stop
 * @covers: NFR-F1, NFR-C3, NFR-G1
 * ------------------------------------------------------------------------- */
static int test_tier1_net_lifecycle_and_safe_stop(void) {
    int fds_before = fsp_test_count_open_fds();

    CHECK(client_net_start(NULL, NULL) == NULL, "client_net_start(NULL) phai fail-closed");
    client_net_event_free(NULL);
    client_net_stop(NULL);

    ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "client_net_start hop le phai tra khac NULL");

    client_cmd_t bad_cmd;
    memset(&bad_cmd, 0, sizeof(bad_cmd));
    CHECK(client_net_post(NULL, &bad_cmd) == 0, "post toi NULL phai tra 0");
    CHECK(client_net_post(net, NULL) == 0, "post cmd NULL phai tra 0");

    client_net_stop(net);
    collector_destroy(&col);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Layer 2: Async Transfer (200 KB = 4 chunks) + Progress Throttling + DIR_LIST
 * @covers: UC04, UC08, UC09, NFR-B1, NFR-D1, NFR-F1, NFR-F4
 * ------------------------------------------------------------------------- */
typedef struct {
    int listen_fd;
    const uint8_t *expected_buf;
    size_t expected_len;
    int upload_ok;
} net_wire_peer_t;

static void *peer_tcp_wire_server(void *arg) {
    net_wire_peer_t *p = (net_wire_peer_t *)arg;
    int fd = accept(p->listen_fd, NULL, NULL);
    if (fd < 0)
        return NULL;

    fsp_frame_t req;
    /* 1. FILE_UPLOAD_REQ + 4 chunks + FINISH */
    if (fsp_recv_frame(fd, &req) == 0 && strcmp(req.event, FSP_EV_FILE_UPLOAD_REQ) == 0) {
        fsp_frame_free(&req);
        fsp_send_response(fd, FSP_EV_FILE_UPLOAD_REQ, FSP_STATUS_OK,
                          "\"transfer_id\":\"tx-net-up\",\"chunk_size\":65536,\"total_chunks\":4",
                          NULL);
        uint8_t *rebuilt = malloc(p->expected_len);
        size_t off = 0;
        int ok = (rebuilt != NULL);
        for (int i = 0; i < 4; ++i) {
            fsp_frame_t cf;
            if (fsp_recv_frame(fd, &cf) != 0) {
                ok = 0;
                break;
            }
            if (cf.type == FSP_MSG_FILE_CHUNK && cf.payload_len > FSP_CHUNK_HEADER_SIZE) {
                uint32_t csz = be32_read(cf.payload + 80);
                uint32_t crc = be32_read(cf.payload + 84);
                const uint8_t *data = cf.payload + FSP_CHUNK_HEADER_SIZE;
                if (ok && fsp_crc32(data, csz) == crc && off + csz <= p->expected_len) {
                    memcpy(rebuilt + off, data, csz);
                    off += csz;
                } else {
                    ok = 0;
                }
            } else {
                ok = 0;
            }
            fsp_frame_free(&cf);
        }
        if (ok && off == p->expected_len && memcmp(rebuilt, p->expected_buf, p->expected_len) == 0)
            p->upload_ok = 1;
        free(rebuilt);

        fsp_frame_t fin;
        if (fsp_recv_frame(fd, &fin) == 0) {
            fsp_send_response(fd, fin.event,
                              p->upload_ok ? FSP_STATUS_CREATED : FSP_STATUS_BAD_REQUEST, NULL,
                              NULL);
            fsp_frame_free(&fin);
        }
    }

    /* 2. FILE_DOWNLOAD_REQ + 4 chunks */
    if (fsp_recv_frame(fd, &req) == 0 && strcmp(req.event, FSP_EV_FILE_DOWNLOAD_REQ) == 0) {
        fsp_frame_free(&req);
        char fields[160];
        snprintf(fields, sizeof(fields),
                 "\"transfer_id\":\"tx-net-dl\",\"size\":%zu,\"total_chunks\":4", p->expected_len);
        fsp_send_response(fd, FSP_EV_FILE_DOWNLOAD_REQ, FSP_STATUS_OK, fields, NULL);

        uint8_t *buf = malloc(FSP_CHUNK_HEADER_SIZE + FSP_DEFAULT_CHUNK_SIZE);
        if (buf) {
            for (size_t i = 0; i < 4; ++i) {
                size_t off = i * FSP_DEFAULT_CHUNK_SIZE;
                size_t csz = p->expected_len - off;
                if (csz > FSP_DEFAULT_CHUNK_SIZE)
                    csz = FSP_DEFAULT_CHUNK_SIZE;
                memset(buf, 0, FSP_CHUNK_HEADER_SIZE);
                snprintf((char *)buf, FSP_UUID_MAX_LEN, "tx-net-dl");
                be64_write(buf + 64, (uint64_t)i);
                be64_write(buf + 72, 4u);
                be32_write(buf + 80, (uint32_t)csz);
                be32_write(buf + 84, fsp_crc32(p->expected_buf + off, csz));
                memcpy(buf + FSP_CHUNK_HEADER_SIZE, p->expected_buf + off, csz);
                fsp_send_frame(fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", buf,
                               (uint32_t)(FSP_CHUNK_HEADER_SIZE + csz));
            }
            free(buf);
        }
    }

    /* 3. DIR_LIST */
    if (fsp_recv_frame(fd, &req) == 0 && strcmp(req.event, FSP_EV_DIR_LIST) == 0) {
        fsp_send_response(
            fd, req.event, FSP_STATUS_OK, "\"path\":\"/home/an\",\"count\":2",
            "docs\td\t0\t1700\tan\t0755\t0\ndata.bin\tf\t204800\t1701\tan\t0644\t1\n");
        fsp_frame_free(&req);
    }

    close(fd);
    return NULL;
}

static int test_tier2_net_async_transfer_progress_throttling(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_net_t2_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam T2");

    const size_t data_len = 204800u; /* 200 KB -> 4 chunks (64K, 64K, 64K, 8K) */
    uint8_t *orig = malloc(data_len);
    CHECK(orig != NULL, "malloc 200KB");
    for (size_t i = 0; i < data_len; ++i)
        orig[i] = (uint8_t)((i * 19u + 3u) & 0xFFu);

    char src_path[256], dst_path[256];
    snprintf(src_path, sizeof(src_path), "%s/src.bin", tmp_dir);
    snprintf(dst_path, sizeof(dst_path), "%s/dst.bin", tmp_dir);
    FILE *fp = fopen(src_path, "wb");
    CHECK(fp != NULL && fwrite(orig, 1, data_len, fp) == data_len, "ghi src.bin 200KB");
    fclose(fp);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(lfd >= 0, "tao listen socket");
    int opt = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) == 0, "bind port 0");
    CHECK(listen(lfd, 4) == 0, "listen");
    socklen_t alen = sizeof(addr);
    CHECK(getsockname(lfd, (struct sockaddr *)&addr, &alen) == 0, "getsockname");
    uint16_t port = ntohs(addr.sin_port);

    net_wire_peer_t peer_arg = {lfd, orig, data_len, 0};
    pthread_t peer_th;
    CHECK(pthread_create(&peer_th, NULL, peer_tcp_wire_server, &peer_arg) == 0, "tao peer thread");

    ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "start client_net");

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = port;
    uint64_t id_conn = client_net_post(net, &cmd);
    CHECK(id_conn > 0, "post CMD_CONNECT");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_UPLOAD;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", src_path);
    snprintf(cmd.arg2, sizeof(cmd.arg2), "/home/an/data.bin");
    uint64_t id_up = client_net_post(net, &cmd);
    CHECK(id_up > 0, "post CMD_UPLOAD");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_DOWNLOAD;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/an/data.bin");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "%s", dst_path);
    uint64_t id_dl = client_net_post(net, &cmd);
    CHECK(id_dl > 0, "post CMD_DOWNLOAD");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LIST;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/an");
    uint64_t id_ls = client_net_post(net, &cmd);
    CHECK(id_ls > 0, "post CMD_LIST");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_DISCONNECT;
    uint64_t id_disc = client_net_post(net, &cmd);
    CHECK(id_disc > 0, "post CMD_DISCONNECT");

    client_net_event_t ev;
    CHECK(collector_wait_result(&col, id_conn, &ev) == 0 && ev.status == 0, "CMD_CONNECT -> 0");
    CHECK(collector_wait_result(&col, id_up, &ev) == 0 && (ev.status == 200 || ev.status == 201),
          "CMD_UPLOAD -> 200/201");
    CHECK(collector_wait_result(&col, id_dl, &ev) == 0 && ev.status == 200, "CMD_DOWNLOAD -> 200");
    CHECK(collector_wait_result(&col, id_ls, &ev) == 0 && ev.status == 200 && ev.dir_count == 2,
          "CMD_LIST -> 200 va 2 muc");
    CHECK(collector_wait_result(&col, id_disc, &ev) == 0 && ev.status == 0, "CMD_DISCONNECT -> 0");

    /* Check progress throttling: strictly increasing percent and ends at 100 */
    pthread_mutex_lock(&col.mu);
    int prev_pct = -1;
    int prog_cnt = 0;
    for (size_t i = 0; i < col.count; ++i) {
        if (col.events[i]->ev_type == CLIENT_EV_PROGRESS && col.events[i]->req_id == id_up) {
            CHECK(col.events[i]->percent > prev_pct,
                  "progress percent phai tang chat che (khong trung %)");
            prev_pct = col.events[i]->percent;
            prog_cnt++;
        }
    }
    pthread_mutex_unlock(&col.mu);
    CHECK(prog_cnt == 4 && prev_pct == 100, "4 chunks khac % phai phat dung 4 progress den 100%");

    CHECK_NO_PART_FILES(tmp_dir);
    uint8_t *got = malloc(data_len);
    CHECK(got != NULL, "malloc got");
    fp = fopen(dst_path, "rb");
    CHECK(fp != NULL && fread(got, 1, data_len, fp) == data_len && memcmp(orig, got, data_len) == 0,
          "file download khop 200KB tung byte");
    fclose(fp);
    free(got);

    client_net_stop(net);
    pthread_join(peer_th, NULL);
    close(lfd);
    CHECK(peer_arg.upload_ok == 1, "peer xac nhan upload 200KB dung CRC32");

    collector_destroy(&col);
    unlink(src_path);
    unlink(dst_path);
    rmdir(tmp_dir);
    free(orig);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Layer 3: Real Loopback Server (M1 + M2) — Async Auth & Perm Flow
 * @covers: UC01, UC02, UC03, UC13, NFR-C3, NFR-F1, NFR-G1
 * ------------------------------------------------------------------------- */
static void *run_real_server(void *arg) {
    fsp_server_run((fsp_server_t *)arg);
    return NULL;
}

static int test_tier3_net_loopback_real_server_m1_m2(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_net_t3_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam T3");

    char users_path[256], perm_path[256];
    snprintf(users_path, sizeof(users_path), "%s/users.json", tmp_dir);
    snprintf(perm_path, sizeof(perm_path), "%s/permissions.json", tmp_dir);

    CHECK(fsp_user_db_init(users_path) == 0, "init user db");
    CHECK(fsp_session_init() == 0, "init session");
    CHECK(fsp_perm_db_init(perm_path) == 0, "init perm db");

    dispatcher_reset();
    fsp_auth_register_handlers();

    fsp_server_t *srv = fsp_server_create(0, 16);
    CHECK(srv != NULL, "tao server port 0");
    fsp_server_set_verbose(srv, 0);
    uint16_t port = fsp_server_port(srv);

    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv) == 0, "chay server thread");

    ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "start client_net");

    client_cmd_t cmd;
    client_net_event_t ev;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = port;
    uint64_t id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == 0,
          "async CMD_CONNECT -> 0");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PING;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == 0,
          "async CMD_PING -> 0");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_REGISTER;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "netuser");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_CREATED,
          "async CMD_REGISTER -> 201");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "netuser");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "async CMD_LOGIN -> 200");

    fsp_user_t u;
    CHECK(fsp_user_find_by_name("netuser", &u) == 0, "tim netuser");
    CHECK(fsp_perm_register("/home/netuser/f.txt", u.id, FSP_DEFAULT_FILE_PERM,
                            FSP_LEVEL_PRIVATE) == FSP_STATUS_CREATED,
          "dang ky metadata file test");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_SET;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/netuser/f.txt");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "0640");
    snprintf(cmd.arg3, sizeof(cmd.arg3), "SHARED");
    cmd.recursive = false;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "async CMD_PERM_SET -> 200");

    /* Tao them user binh de test CMD_PERM_GRANT / CMD_PERM_REVOKE */
    uint32_t binh_id = 0;
    CHECK(fsp_user_register("netbinh", "pass1234", NULL, &binh_id) == FSP_STATUS_CREATED,
          "tao netbinh");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_GRANT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/netuser/f.txt");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "netbinh");
    cmd.perm_mask = FSP_ACCESS_READ | FSP_ACCESS_WRITE;
    cmd.recursive = false;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "async CMD_PERM_GRANT -> 200");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_GET;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/netuser/f.txt");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "async CMD_PERM_GET -> 200");
    CHECK(ev.perm_info.perm_bits == 0640u && ev.perm_info.sharing_level == FSP_LEVEL_SHARED,
          "perm_info khop 0640 SHARED");
    CHECK(ev.perm_info.share_count == 1 &&
              strcmp(ev.perm_info.share_list[0].username, "netbinh") == 0 &&
              ev.perm_info.share_list[0].mask == (FSP_ACCESS_READ | FSP_ACCESS_WRITE),
          "perm_info co share_list netbinh");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_REVOKE;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/netuser/f.txt");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "netbinh");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "async CMD_PERM_REVOKE -> 200");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_GET;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/netuser/f.txt");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "async CMD_PERM_GET sau revoke -> 200");
    CHECK(ev.perm_info.share_count == 0, "share_list rong sau revoke");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGOUT;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == 0,
          "async CMD_LOGOUT -> 0");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_DISCONNECT;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == 0,
          "async CMD_DISCONNECT -> 0");

    client_net_stop(net);
    collector_destroy(&col);

    fsp_server_request_stop(srv);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv);
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();

    unlink(users_path);
    unlink(perm_path);
    rmdir(tmp_dir);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    int passed = 0;

    RUN_TEST(test_tier1_net_lifecycle_and_safe_stop, passed);
    RUN_TEST(test_tier2_net_async_transfer_progress_throttling, passed);
    RUN_TEST(test_tier3_net_loopback_real_server_m1_m2, passed);

    printf("\n=== ALL %d CLIENT NET TESTS PASSED ===\n", passed);
    return 0;
}
