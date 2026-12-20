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

static size_t collector_count_conn_state(ev_collector_t *c, client_conn_state_t state) {
    size_t n = 0;
    pthread_mutex_lock(&c->mu);
    for (size_t i = 0; i < c->count; ++i) {
        if (c->events[i] && c->events[i]->ev_type == CLIENT_EV_CONN_STATE &&
            c->events[i]->conn_state == state) {
            ++n;
        }
    }
    pthread_mutex_unlock(&c->mu);
    return n;
}

static int collector_wait_conn_state_after(ev_collector_t *c, size_t start_idx,
                                           client_conn_state_t state, uint32_t timeout_sec,
                                           client_net_event_t *out_copy, size_t *out_next_idx) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += (time_t)timeout_sec;

    pthread_mutex_lock(&c->mu);
    for (;;) {
        for (size_t i = start_idx; i < c->count; ++i) {
            client_net_event_t *e = c->events[i];
            if (e && e->ev_type == CLIENT_EV_CONN_STATE && e->conn_state == state) {
                if (out_copy)
                    *out_copy = *e;
                if (out_next_idx)
                    *out_next_idx = i + 1u;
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

static size_t collector_current_count(ev_collector_t *c) {
    pthread_mutex_lock(&c->mu);
    size_t n = c->count;
    pthread_mutex_unlock(&c->mu);
    return n;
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
    CHECK(strcmp(ev.path, "/home/netuser/f.txt") == 0,
          "CMD_PERM_GET phai giu nguyen ev.path de GUI mo dialog khong bi rong");
    CHECK(ev.perm_info.perm_bits == 0640u && ev.perm_info.sharing_level == FSP_LEVEL_SHARED,
          "perm_info khop 0640 SHARED");
    CHECK(ev.perm_info.share_count == 1 &&
              strcmp(ev.perm_info.share_list[0].username, "netbinh") == 0 &&
              ev.perm_info.share_list[0].mask == (FSP_ACCESS_READ | FSP_ACCESS_WRITE),
          "perm_info co share_list netbinh");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_REVOKE;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", ev.path);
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

/* ---------------------------------------------------------------------------
 * Slice 1 (NFR-D4): Resilience Config, Endpoint Parser & Heartbeat Keepalive
 * @covers: UC02, UC03, NFR-D3, NFR-D4, NFR-C3, NFR-G1
 * ------------------------------------------------------------------------- */
static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000l);
}

static void sleep_ms(uint32_t ms) {
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000u);
    req.tv_nsec = (long)((ms % 1000u) * 1000000u);
    nanosleep(&req, NULL);
}

static int test_nfr_d4_resilience_config_and_endpoints(void) {
    int fds_before = fsp_test_count_open_fds();

    client_net_resilience_cfg_t def = client_net_default_resilience();
    CHECK(def.enabled == true, "mac dinh resilience phai bat");
    CHECK(def.heartbeat_ms == 10000u, "mac dinh heartbeat_ms == 10000");
    CHECK(def.base_backoff_ms == 500u, "mac dinh base_backoff_ms == 500");
    CHECK(def.max_backoff_ms == 4000u, "mac dinh max_backoff_ms == 4000");
    CHECK(def.max_retries == 4u, "mac dinh max_retries == 4");
    CHECK(def.io_timeout_ms == 30000u, "mac dinh io_timeout_ms == 30000");

    /* Parser endpoint hop le & loi bien */
    client_net_endpoint_t ep;
    CHECK(client_net_parse_endpoint("127.0.0.1:8089", &ep) == 0 &&
              strcmp(ep.host, "127.0.0.1") == 0 && ep.port == 8089u,
          "parse 127.0.0.1:8089 hop le");
    CHECK(client_net_parse_endpoint("backup.lan:1", &ep) == 0 &&
              strcmp(ep.host, "backup.lan") == 0 && ep.port == 1u,
          "parse port 1 hop le");
    CHECK(client_net_parse_endpoint("srv2:65535", &ep) == 0 && strcmp(ep.host, "srv2") == 0 &&
              ep.port == 65535u,
          "parse port 65535 hop le");

    CHECK(client_net_parse_endpoint(NULL, &ep) == -1, "parse NULL spec -> -1");
    CHECK(client_net_parse_endpoint("127.0.0.1:8089", NULL) == -1, "parse NULL out -> -1");
    CHECK(client_net_parse_endpoint("", &ep) == -1, "parse rong -> -1");
    CHECK(client_net_parse_endpoint("127.0.0.1", &ep) == -1, "parse thieu port -> -1");
    CHECK(client_net_parse_endpoint(":8089", &ep) == -1, "parse thieu host -> -1");
    CHECK(client_net_parse_endpoint("127.0.0.1:", &ep) == -1, "parse port rong -> -1");
    CHECK(client_net_parse_endpoint("127.0.0.1:0", &ep) == -1, "parse port 0 -> -1");
    CHECK(client_net_parse_endpoint("127.0.0.1:65536", &ep) == -1, "parse port > 65535 -> -1");
    CHECK(client_net_parse_endpoint("127.0.0.1:-5", &ep) == -1, "parse port am -> -1");
    CHECK(client_net_parse_endpoint("127.0.0.1:80ab", &ep) == -1, "parse port rac -> -1");
    CHECK(client_net_parse_endpoint("bad host:8089", &ep) == -1, "parse host co space -> -1");
    CHECK(client_net_parse_endpoint("a:b:8089", &ep) == -1, "parse nhieu dau hai cham -> -1");

    char long_spec[320];
    memset(long_spec, 'a', 260);
    memcpy(long_spec + 260, ":8089", 6);
    CHECK(client_net_parse_endpoint(long_spec, &ep) == -1, "parse host >= 256 byte -> -1");

    ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "start client_net");

    CHECK(client_net_set_resilience(NULL, &def) == -1, "set_resilience NULL net -> -1");
    CHECK(client_net_set_resilience(net, NULL) == -1, "set_resilience NULL cfg -> -1");

    client_net_resilience_cfg_t bad = def;
    bad.base_backoff_ms = 5000u;
    bad.max_backoff_ms = 1000u;
    CHECK(client_net_set_resilience(net, &bad) == -1, "base_backoff > max_backoff -> -1");

    bad = def;
    bad.max_retries = 32u;
    CHECK(client_net_set_resilience(net, &bad) == -1, "max_retries > 16 -> -1");

    CHECK(client_net_set_resilience(net, &def) == 0, "set_resilience hop le -> 0");

    client_net_endpoint_t eps[5];
    memset(eps, 0, sizeof(eps));
    snprintf(eps[0].host, sizeof(eps[0].host), "127.0.0.1");
    eps[0].port = 8088u;
    snprintf(eps[1].host, sizeof(eps[1].host), "127.0.0.1");
    eps[1].port = 8089u;

    CHECK(client_net_set_endpoints(NULL, eps, 2) == -1, "set_endpoints NULL net -> -1");
    CHECK(client_net_set_endpoints(net, NULL, 2) == -1, "set_endpoints NULL list -> -1");
    CHECK(client_net_set_endpoints(net, eps, 0) == -1, "set_endpoints count 0 -> -1");
    CHECK(client_net_set_endpoints(net, eps, 5) == -1, "set_endpoints > MAX -> -1");

    client_net_endpoint_t bad_ep = eps[0];
    bad_ep.port = 0;
    CHECK(client_net_set_endpoints(net, &bad_ep, 1) == -1, "set_endpoints port 0 -> -1");

    bad_ep = eps[0];
    bad_ep.host[0] = '\0';
    CHECK(client_net_set_endpoints(net, &bad_ep, 1) == -1, "set_endpoints host rong -> -1");

    CHECK(client_net_set_endpoints(net, eps, 2) == 0, "set_endpoints 2 endpoint hop le -> 0");

    /* client_net_stop phai danh thuc timedwait ngay lap tuc (< 500 ms du heartbeat = 10s) */
    uint64_t t0 = monotonic_ms();
    client_net_stop(net);
    uint64_t elapsed = monotonic_ms() - t0;
    CHECK(elapsed < 500u, "client_net_stop phai thoat tuc thi khi dang cho timedwait");

    collector_destroy(&col);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

static int test_nfr_d4_heartbeat_keeps_idle_session_alive(void) {
    int fds_before = fsp_test_count_open_fds();

    char tmp_dir[] = "/tmp/fsp_d4_hb_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam heartbeat test");
    char users_path[256], perm_path[256];
    snprintf(users_path, sizeof(users_path), "%s/users.json", tmp_dir);
    snprintf(perm_path, sizeof(perm_path), "%s/permissions.json", tmp_dir);

    dispatcher_reset();
    CHECK(fsp_user_db_init(users_path) == 0, "init user db");
    CHECK(fsp_session_init() == 0, "init session");
    CHECK(fsp_perm_db_init(perm_path) == 0, "init perm db");
    fsp_auth_register_handlers();

    uint32_t uid = 0;
    CHECK(fsp_user_register("hbuser", "pass1234", NULL, &uid) == FSP_STATUS_CREATED,
          "tao user hbuser");
    CHECK(fsp_perm_register("/home/hbuser/note.txt", uid, FSP_DEFAULT_FILE_PERM,
                            FSP_LEVEL_PRIVATE) == FSP_STATUS_CREATED,
          "tao perm note.txt");

    fsp_server_t *srv = fsp_server_create(0, 16);
    CHECK(srv != NULL, "tao fsp_server heartbeat");
    fsp_server_set_verbose(srv, 0);
    fsp_server_set_recv_timeout_ms(srv, 300);
    uint16_t port = fsp_server_port(srv);

    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv) == 0, "chay server thread");

    /* 1. Doi chung (Control): tat heartbeat -> sau 550ms (> 300ms SO_RCVTIMEO) phai bi server cat
     */
    ev_collector_t col_ctrl;
    collector_init(&col_ctrl);
    client_net_t *net_ctrl = client_net_start(collect_cb, &col_ctrl);
    CHECK(net_ctrl != NULL, "start net_ctrl");

    client_net_resilience_cfg_t off_cfg = client_net_default_resilience();
    off_cfg.enabled = false;
    off_cfg.heartbeat_ms = 0;
    off_cfg.max_retries = 0;
    CHECK(client_net_set_resilience(net_ctrl, &off_cfg) == 0, "tat resilience cho control");

    client_cmd_t cmd;
    client_net_event_t ev;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = port;
    uint64_t id = client_net_post(net_ctrl, &cmd);
    CHECK(id > 0 && collector_wait_result(&col_ctrl, id, &ev) == 0 && ev.status == 0,
          "control connect OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "hbuser");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
    id = client_net_post(net_ctrl, &cmd);
    CHECK(id > 0 && collector_wait_result(&col_ctrl, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "control login OK");

    sleep_ms(550);

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PING;
    id = client_net_post(net_ctrl, &cmd);
    CHECK(id > 0 && collector_wait_result(&col_ctrl, id, &ev) == 0 && ev.status < 0,
          "control khong heartbeat bi server SO_RCVTIMEO ngat sau 550ms");

    client_net_stop(net_ctrl);
    collector_destroy(&col_ctrl);

    /* 2. Bat heartbeat 80ms (max_retries=0 de cam gian lan bang reconnect) -> song vuot 650ms */
    ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "start net heartbeat");

    client_net_resilience_cfg_t hb_cfg = client_net_default_resilience();
    hb_cfg.enabled = true;
    hb_cfg.heartbeat_ms = 80u;
    hb_cfg.max_retries = 0u;
    CHECK(client_net_set_resilience(net, &hb_cfg) == 0, "cau hinh heartbeat 80ms");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = port;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == 0, "hb connect OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "hbuser");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "hb login OK");

    uint64_t accepted_before = fsp_server_total_accepted(srv);
    sleep_ms(650);

    CHECK(fsp_server_total_accepted(srv) == accepted_before,
          "giu nguyen 1 ket noi TCP duy nhat (khong reconnect)");
    CHECK(fsp_server_active_clients(srv) == 1, "van con 1 client dang hoat dong tren server");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_GET;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/hbuser/note.txt");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "phien goc van song sau > 2x SO_RCVTIMEO nho heartbeat PING/PONG");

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

/* ---------------------------------------------------------------------------
 * Slice 2 (NFR-D4): Primary Restart + Mode 2 Re-Auth/CWD + Active-Standby + Guards
 * @covers: UC02, UC04, UC05, UC06, UC08, UC09, UC13, NFR-A3, NFR-A5, NFR-D2,
 *          NFR-D4, NFR-E4, NFR-C3, NFR-G1
 * ------------------------------------------------------------------------- */
static int init_full_server_dbs(const char *users_path, const char *perm_path) {
    dispatcher_reset();
    if (fsp_user_db_init(users_path) != 0)
        return -1;
    if (fsp_session_init() != 0)
        return -1;
    if (fsp_perm_db_init(perm_path) != 0)
        return -1;
    fsp_auth_register_handlers();
    if (fsp_vfs_register_handlers() != 0)
        return -1;
    if (fsp_transfer_register_handlers() != 0)
        return -1;
    if (fsp_search_register_handlers() != 0)
        return -1;
    return 0;
}

static void destroy_full_server_dbs(void) {
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();
}

static uint16_t pick_free_port(void) {
    int fd = fsp_listen(0, 4);
    if (fd < 0)
        return 0;
    uint16_t port = fsp_local_port(fd);
    fsp_close(fd);
    return port;
}

static int test_nfr_d4_primary_restart_mode2_reauth_and_cwd_restore(void) {
    int fds_before = fsp_test_count_open_fds();
    char orig_cwd[1024];
    CHECK(getcwd(orig_cwd, sizeof(orig_cwd)) != NULL, "luu orig_cwd");

    char tmp_dir[] = "/tmp/fsp_d4_restart_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam restart");
    CHECK(chdir(tmp_dir) == 0, "chdir tmp_dir");
    CHECK(mkdir("storage", 0755) == 0 && mkdir("storage/server_root", 0755) == 0,
          "tao storage/server_root");

    CHECK(init_full_server_dbs("storage/users.json", "storage/permissions.json") == 0,
          "khoi tao full server db lan 1");

    fsp_server_t *srv1 = fsp_server_create(0, 16);
    CHECK(srv1 != NULL, "tao primary srv1");
    fsp_server_set_verbose(srv1, 0);
    uint16_t port = fsp_server_port(srv1);

    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv1) == 0, "chay srv1");

    ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "start client_net");

    client_net_resilience_cfg_t cfg = client_net_default_resilience();
    cfg.heartbeat_ms = 60u;
    cfg.base_backoff_ms = 40u;
    cfg.max_backoff_ms = 160u;
    cfg.max_retries = 8u;
    CHECK(client_net_set_resilience(net, &cfg) == 0, "set resilience");

    client_cmd_t cmd;
    client_net_event_t ev;
    uint64_t id = 0;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = port;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == 0, "connect OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_REGISTER;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "reuser");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_CREATED,
          "register OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "reuser");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "login OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_MKDIR;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "work");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_CREATED,
          "mkdir work");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_MKDIR;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "work/sub");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_CREATED,
          "mkdir work/sub");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CD;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/reuser/work/sub");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK &&
              strcmp(ev.path, "/home/reuser/work/sub") == 0,
          "cd /home/reuser/work/sub");

    /* Pha 1: Tat srv1 (xoa sach session RAM) va khoi dong lai srv2 cung cong P */
    size_t cursor = collector_current_count(&col);
    fsp_server_request_stop(srv1);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv1);
    destroy_full_server_dbs();

    sleep_ms(120);

    CHECK(init_full_server_dbs("storage/users.json", "storage/permissions.json") == 0,
          "nap lai DB tu dia cho srv2");
    fsp_server_t *srv2 = fsp_server_create(port, 16);
    CHECK(srv2 != NULL, "bind lai cung cong P bang SO_REUSEADDR");
    fsp_server_set_verbose(srv2, 0);
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv2) == 0, "chay srv2");

    client_net_event_t conn_ev;
    CHECK(collector_wait_conn_state_after(&col, cursor, CLIENT_CONN_RECONNECTED, 5u, &conn_ev,
                                          &cursor) == 0,
          "client tu dong reconnect + Mode 2 re-auth sau khi srv1 restart");
    CHECK(conn_ev.endpoint_port == port, "endpoint_port khop cong P");
    CHECK(strcmp(conn_ev.path, "/home/reuser/work/sub") == 0,
          "Mode 2 phuc hoi dung saved_cwd /home/reuser/work/sub");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PWD;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK &&
              strcmp(ev.path, "/home/reuser/work/sub") == 0,
          "CMD_PWD xac nhan phien moi dang o /home/reuser/work/sub");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_MKDIR;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "after_restart");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_CREATED,
          "CMD_MKDIR sau reconnect thanh cong trong thu muc da phuc hoi");

    /* Pha 2: Xoa thu muc saved_cwd tren dia roi restart srv3 -> fallback sach ve home */
    cursor = collector_current_count(&col);
    fsp_server_request_stop(srv2);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv2);
    destroy_full_server_dbs();

    CHECK(rmdir("storage/server_root/home/reuser/work/sub/after_restart") == 0,
          "xoa after_restart");
    CHECK(rmdir("storage/server_root/home/reuser/work/sub") == 0, "xoa thu muc sub");
    sleep_ms(120);

    CHECK(init_full_server_dbs("storage/users.json", "storage/permissions.json") == 0,
          "nap lai DB cho srv3");
    fsp_server_t *srv3 = fsp_server_create(port, 16);
    CHECK(srv3 != NULL, "tao srv3");
    fsp_server_set_verbose(srv3, 0);
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv3) == 0, "chay srv3");

    CHECK(collector_wait_conn_state_after(&col, cursor, CLIENT_CONN_RECONNECTED, 5u, &conn_ev,
                                          &cursor) == 0,
          "client tu dong reconnect khi saved_cwd bi xoa");
    CHECK(strcmp(conn_ev.path, "/home/reuser") == 0,
          "fallback an toan ve /home/reuser khi saved_cwd khong con ton tai");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PWD;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK &&
              strcmp(ev.path, "/home/reuser") == 0,
          "CMD_PWD sau fallback tra /home/reuser");

    client_net_stop(net);
    collector_destroy(&col);

    fsp_server_request_stop(srv3);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv3);
    destroy_full_server_dbs();

    rmdir("storage/server_root/home/reuser/work");
    rmdir("storage/server_root/home/reuser");
    rmdir("storage/server_root/home");
    rmdir("storage/server_root");
    unlink("storage/users.json");
    unlink("storage/permissions.json");
    rmdir("storage");
    CHECK(chdir(orig_cwd) == 0, "khoi phuc orig_cwd");
    rmdir(tmp_dir);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

static int test_nfr_d4_active_standby_failover_rpo0_rto5s(void) {
    int fds_before = fsp_test_count_open_fds();
    char orig_cwd[1024];
    CHECK(getcwd(orig_cwd, sizeof(orig_cwd)) != NULL, "luu orig_cwd");

    char tmp_dir[] = "/tmp/fsp_d4_failover_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam failover");
    CHECK(chdir(tmp_dir) == 0, "chdir tmp_dir");
    CHECK(mkdir("storage", 0755) == 0 && mkdir("storage/server_root", 0755) == 0,
          "tao storage/server_root");

    /* Tao file goc 128 KB (2 chunk) de kiem chung RPO = 0 */
    const size_t file_len = 131072u;
    uint8_t *orig_data = malloc(file_len);
    CHECK(orig_data != NULL, "cap phat orig_data");
    for (size_t i = 0; i < file_len; ++i) {
        orig_data[i] = (uint8_t)((i * 73u + 19u) & 0xFFu);
    }
    FILE *fp = fopen("src.bin", "wb");
    CHECK(fp != NULL && fwrite(orig_data, 1, file_len, fp) == file_len && fclose(fp) == 0,
          "ghi src.bin");

    CHECK(init_full_server_dbs("storage/users.json", "storage/permissions.json") == 0,
          "khoi tao DB primary");
    fsp_server_t *srv1 = fsp_server_create(0, 16);
    CHECK(srv1 != NULL, "tao primary srv1");
    fsp_server_set_verbose(srv1, 0);
    uint16_t p1 = fsp_server_port(srv1);
    uint16_t p2 = pick_free_port();
    CHECK(p2 != 0 && p2 != p1, "chon cong standby p2 != p1");

    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv1) == 0, "chay primary srv1");

    ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "start client_net");

    client_net_endpoint_t eps[2];
    memset(eps, 0, sizeof(eps));
    snprintf(eps[0].host, sizeof(eps[0].host), "127.0.0.1");
    eps[0].port = p1;
    snprintf(eps[1].host, sizeof(eps[1].host), "127.0.0.1");
    eps[1].port = p2;
    CHECK(client_net_set_endpoints(net, eps, 2) == 0, "set endpoints [primary, standby]");

    client_net_resilience_cfg_t cfg = client_net_default_resilience();
    cfg.heartbeat_ms = 5000u; /* De co y kiem chung failover ngay khi gui lenh read-only */
    cfg.base_backoff_ms = 50u;
    cfg.max_backoff_ms = 200u;
    cfg.max_retries = 4u;
    CHECK(client_net_set_resilience(net, &cfg) == 0, "set resilience failover");

    client_cmd_t cmd;
    client_net_event_t ev;
    uint64_t id = 0;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = p1;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == 0,
          "connect primary OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_REGISTER;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "failuser");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_CREATED,
          "register failuser OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "failuser");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "login primary OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_UPLOAD;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "src.bin");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "/home/failuser/committed.bin");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_CREATED,
          "upload committed.bin len primary");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_SET;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/failuser/committed.bin");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "0640");
    snprintf(cmd.arg3, sizeof(cmd.arg3), "SHARED");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "set perm 0640 SHARED tren primary");

    /* Sap Primary -> Standby tiep quan chung storage/ tren cong p2 */
    size_t cursor = collector_current_count(&col);
    uint64_t t_fail = monotonic_ms();
    fsp_server_request_stop(srv1);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv1);
    destroy_full_server_dbs();

    CHECK(init_full_server_dbs("storage/users.json", "storage/permissions.json") == 0,
          "standby nap DB tu dia");
    fsp_server_t *srv2 = fsp_server_create(p2, 16);
    CHECK(srv2 != NULL, "tao standby srv2 tren p2");
    fsp_server_set_verbose(srv2, 0);
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv2) == 0, "chay standby srv2");

    /* Gui lenh read-only CMD_LIST ngay lap tuc (khong cho heartbeat 5s) -> tu failover + retry 1
     * lan */
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LIST;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "CMD_LIST tu dong failover sang standby va thanh cong 200 OK");
    uint64_t rto_ms = monotonic_ms() - t_fail;
    CHECK(rto_ms <= 5000u, "RTO failover phai <= 5000 ms");

    client_net_event_t conn_ev;
    CHECK(collector_wait_conn_state_after(&col, cursor, CLIENT_CONN_RECONNECTED, 2u, &conn_ev,
                                          &cursor) == 0 &&
              conn_ev.endpoint_port == p2,
          "su kien CLIENT_CONN_RECONNECTED bao dung cong standby p2");

    /* Kiem chung RPO = 0: tai ve file & xem lai perm tu Standby */
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_GET;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/failuser/committed.bin");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK &&
              ev.perm_info.perm_bits == 0640u && ev.perm_info.sharing_level == FSP_LEVEL_SHARED,
          "RPO=0: metadata perm 0640 SHARED con nguyen tren standby");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_DOWNLOAD;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/failuser/committed.bin");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "dst.bin");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "download committed.bin tu standby thanh cong");

    uint8_t *dl_data = malloc(file_len);
    CHECK(dl_data != NULL, "cap phat dl_data");
    fp = fopen("dst.bin", "rb");
    CHECK(fp != NULL && fread(dl_data, 1, file_len, fp) == file_len && fclose(fp) == 0,
          "doc dst.bin");
    CHECK(memcmp(orig_data, dl_data, file_len) == 0, "RPO=0: du lieu 128 KB khop 100% tung byte");
    free(dl_data);
    free(orig_data);

    client_net_stop(net);
    collector_destroy(&col);

    fsp_server_request_stop(srv2);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv2);
    destroy_full_server_dbs();

    unlink("src.bin");
    unlink("dst.bin");
    unlink("storage/server_root/home/failuser/committed.bin");
    rmdir("storage/server_root/home/failuser");
    rmdir("storage/server_root/home");
    rmdir("storage/server_root");
    unlink("storage/users.json");
    unlink("storage/permissions.json");
    rmdir("storage");
    CHECK(chdir(orig_cwd) == 0, "khoi phuc orig_cwd");
    rmdir(tmp_dir);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

typedef struct {
    int listen_fd;
    pthread_mutex_t mu;
    int upload_req_count;
    int reauth_seen;
} drop_upload_peer_t;

static void *drop_upload_peer_thread(void *arg) {
    drop_upload_peer_t *p = (drop_upload_peer_t *)arg;

    /* Lan 1: Login OK -> nhan FILE_UPLOAD_REQ -> nhan 1 chunk -> CAT DOT NGOT */
    int fd1 = accept(p->listen_fd, NULL, NULL);
    if (fd1 >= 0) {
        fsp_frame_t req;
        if (fsp_recv_frame(fd1, &req) == 0 && strcmp(req.event, FSP_EV_AUTH_LOGIN) == 0) {
            fsp_frame_free(&req);
            fsp_send_response(fd1, FSP_EV_AUTH_LOGIN, FSP_STATUS_OK,
                              "\"token\":\"tok1\",\"home\":\"/home/u\"", NULL);
            if (fsp_recv_frame(fd1, &req) == 0 && strcmp(req.event, FSP_EV_FILE_UPLOAD_REQ) == 0) {
                pthread_mutex_lock(&p->mu);
                p->upload_req_count++;
                pthread_mutex_unlock(&p->mu);
                fsp_frame_free(&req);
                fsp_send_response(fd1, FSP_EV_FILE_UPLOAD_REQ, FSP_STATUS_OK,
                                  "\"transfer_id\":\"tx-drop\",\"chunk_size\":65536,"
                                  "\"total_chunks\":4",
                                  NULL);
                /* Doc 1 chunk roi cat ngang */
                if (fsp_recv_frame(fd1, &req) == 0)
                    fsp_frame_free(&req);
            } else {
                fsp_frame_free(&req);
            }
        } else {
            fsp_frame_free(&req);
        }
        close(fd1);
    }

    /* Lan 2: Client tu dong reconnect -> Re-Auth + DIR_CHANGE -> khong bao gio gui lai UPLOAD */
    int fd2 = accept(p->listen_fd, NULL, NULL);
    if (fd2 >= 0) {
        for (;;) {
            fsp_frame_t req;
            if (fsp_recv_frame(fd2, &req) != 0)
                break;
            if (req.type == FSP_MSG_PING) {
                fsp_send_frame(fd2, (uint8_t)FSP_MSG_PONG, "PONG", NULL, 0);
            } else if (strcmp(req.event, FSP_EV_AUTH_LOGIN) == 0) {
                pthread_mutex_lock(&p->mu);
                p->reauth_seen++;
                pthread_mutex_unlock(&p->mu);
                fsp_send_response(fd2, FSP_EV_AUTH_LOGIN, FSP_STATUS_OK,
                                  "\"token\":\"tok2\",\"home\":\"/home/u\"", NULL);
            } else if (strcmp(req.event, FSP_EV_DIR_CHANGE) == 0) {
                fsp_send_response(fd2, FSP_EV_DIR_CHANGE, FSP_STATUS_OK, "\"cwd\":\"/home/u\"",
                                  NULL);
            } else if (strcmp(req.event, FSP_EV_FILE_UPLOAD_REQ) == 0) {
                pthread_mutex_lock(&p->mu);
                p->upload_req_count++;
                pthread_mutex_unlock(&p->mu);
                fsp_send_response(fd2, FSP_EV_FILE_UPLOAD_REQ, FSP_STATUS_INTERNAL_SERVER_ERROR,
                                  NULL, "Unexpected blind retry");
            }
            fsp_frame_free(&req);
        }
        close(fd2);
    }
    return NULL;
}

static int test_nfr_d4_security_guards_401_exhausted_and_upload_fail_closed(void) {
    int fds_before = fsp_test_count_open_fds();

    /* --- 3A: Guard chong tu khoa 401 (dung ngay sau 401, khong gay lockout NFR-E4) --- */
    char tmp_dir[] = "/tmp/fsp_d4_guards_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam guards");
    char users1[256], perm1[256], users2[256], perm2[256];
    snprintf(users1, sizeof(users1), "%s/users1.json", tmp_dir);
    snprintf(perm1, sizeof(perm1), "%s/perm1.json", tmp_dir);
    snprintf(users2, sizeof(users2), "%s/users2.json", tmp_dir);
    snprintf(perm2, sizeof(perm2), "%s/perm2.json", tmp_dir);

    dispatcher_reset();
    CHECK(fsp_user_db_init(users1) == 0 && fsp_session_init() == 0 && fsp_perm_db_init(perm1) == 0,
          "init db 3A");
    fsp_auth_register_handlers();
    uint32_t uid = 0;
    CHECK(fsp_user_register("guardu", "oldpass123", NULL, &uid) == FSP_STATUS_CREATED,
          "tao guardu mat khau cu");

    fsp_server_t *srv = fsp_server_create(0, 16);
    CHECK(srv != NULL, "tao srv 3A");
    fsp_server_set_verbose(srv, 0);
    uint16_t port = fsp_server_port(srv);
    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv) == 0, "chay srv 3A");

    ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "start net 3A");

    client_net_resilience_cfg_t cfg = client_net_default_resilience();
    cfg.heartbeat_ms = 50u;
    cfg.base_backoff_ms = 30u;
    cfg.max_backoff_ms = 80u;
    cfg.max_retries = 6u;
    CHECK(client_net_set_resilience(net, &cfg) == 0, "set resilience 3A");

    client_cmd_t cmd;
    client_net_event_t ev;
    uint64_t id = 0;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = port;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == 0, "connect 3A OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "guardu");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "oldpass123");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "login 3A OK");

    /* Doi DB server voi mat khau moi de Re-Auth gap 401 */
    size_t cursor = collector_current_count(&col);
    fsp_server_request_stop(srv);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv);
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();

    dispatcher_reset();
    CHECK(fsp_user_db_init(users2) == 0 && fsp_session_init() == 0 && fsp_perm_db_init(perm2) == 0,
          "init db 3A mat khau moi");
    fsp_auth_register_handlers();
    CHECK(fsp_user_register("guardu", "newpass999", NULL, &uid) == FSP_STATUS_CREATED,
          "tao guardu mat khau moi");

    srv = fsp_server_create(port, 16);
    CHECK(srv != NULL, "tao srv 3A lan 2");
    fsp_server_set_verbose(srv, 0);
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv) == 0, "chay srv 3A lan 2");

    client_net_event_t conn_ev;
    CHECK(collector_wait_conn_state_after(&col, cursor, CLIENT_CONN_AUTH_FAILED, 5u, &conn_ev,
                                          &cursor) == 0,
          "Mode 2 phat CLIENT_CONN_AUTH_FAILED ngay khi gap 401");
    sleep_ms(200);
    CHECK(collector_count_conn_state(&col, CLIENT_CONN_RECONNECTED) == 0,
          "khong bao gio RECONNECTED khi 401");

    /* Tai khoan KHONG bi lockout 5 lan tren server */
    fsp_user_t ucheck;
    CHECK(fsp_user_verify_login("guardu", "newpass999", &ucheck) == FSP_STATUS_OK,
          "401 dung ngay lap tuc -> khong kich hoat khoa 5 lan NFR-E4");

    client_net_stop(net);
    collector_destroy(&col);

    /* --- 3B: Het max_retries -> phat CLIENT_CONN_DISCONNECTED co chan tren --- */
    ev_collector_t col_ex;
    collector_init(&col_ex);
    client_net_t *net_ex = client_net_start(collect_cb, &col_ex);
    CHECK(net_ex != NULL, "start net 3B");
    cfg.heartbeat_ms = 50u;
    cfg.base_backoff_ms = 25u;
    cfg.max_backoff_ms = 50u;
    cfg.max_retries = 2u;
    CHECK(client_net_set_resilience(net_ex, &cfg) == 0, "set resilience 3B");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = port;
    id = client_net_post(net_ex, &cmd);
    CHECK(id > 0 && collector_wait_result(&col_ex, id, &ev) == 0 && ev.status == 0,
          "connect 3B OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "guardu");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "newpass999");
    id = client_net_post(net_ex, &cmd);
    CHECK(id > 0 && collector_wait_result(&col_ex, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "login 3B OK");

    size_t ex_cursor = collector_current_count(&col_ex);
    fsp_server_request_stop(srv);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv);
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();

    CHECK(collector_wait_conn_state_after(&col_ex, ex_cursor, CLIENT_CONN_DISCONNECTED, 5u,
                                          &conn_ev, &ex_cursor) == 0,
          "het 2 lan retry -> phat CLIENT_CONN_DISCONNECTED");
    size_t rec_cnt = collector_count_conn_state(&col_ex, CLIENT_CONN_RECONNECTING);
    CHECK(rec_cnt >= 1u && rec_cnt <= 2u, "so lan RECONNECTING bi chan boi max_retries == 2");

    client_net_stop(net_ex);
    collector_destroy(&col_ex);

    /* --- 3C: Rot mang giua CMD_UPLOAD -> Fail-Closed (0 blind retry) + van heal phien --- */
    char up_src[256];
    snprintf(up_src, sizeof(up_src), "%s/up200k.bin", tmp_dir);
    FILE *fp = fopen(up_src, "wb");
    CHECK(fp != NULL, "tao up200k.bin");
    uint8_t blk[4096];
    memset(blk, 0x5A, sizeof(blk));
    for (int i = 0; i < 50; ++i) {
        CHECK(fwrite(blk, 1, sizeof(blk), fp) == sizeof(blk), "ghi up200k.bin");
    }
    fclose(fp);

    drop_upload_peer_t peer;
    memset(&peer, 0, sizeof(peer));
    pthread_mutex_init(&peer.mu, NULL);
    peer.listen_fd = fsp_listen(0, 4);
    CHECK(peer.listen_fd >= 0, "listen drop_upload_peer");
    uint16_t peer_port = fsp_local_port(peer.listen_fd);

    pthread_t peer_th;
    CHECK(pthread_create(&peer_th, NULL, drop_upload_peer_thread, &peer) == 0,
          "chay drop_upload_peer");

    ev_collector_t col_up;
    collector_init(&col_up);
    client_net_t *net_up = client_net_start(collect_cb, &col_up);
    CHECK(net_up != NULL, "start net 3C");
    cfg.heartbeat_ms = 5000u;
    cfg.base_backoff_ms = 30u;
    cfg.max_backoff_ms = 80u;
    cfg.max_retries = 3u;
    CHECK(client_net_set_resilience(net_up, &cfg) == 0, "set resilience 3C");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = peer_port;
    id = client_net_post(net_up, &cmd);
    CHECK(id > 0 && collector_wait_result(&col_up, id, &ev) == 0 && ev.status == 0,
          "connect 3C OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "u");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
    id = client_net_post(net_up, &cmd);
    CHECK(id > 0 && collector_wait_result(&col_up, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "login 3C OK");

    size_t up_cursor = collector_current_count(&col_up);
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_UPLOAD;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", up_src);
    snprintf(cmd.arg2, sizeof(cmd.arg2), "/home/u/up200k.bin");
    id = client_net_post(net_up, &cmd);
    CHECK(id > 0 && collector_wait_result(&col_up, id, &ev) == 0 && ev.status < 0,
          "CMD_UPLOAD rot giua chung phai tra loi fail-closed (status < 0)");

    CHECK(collector_wait_conn_state_after(&col_up, up_cursor, CLIENT_CONN_RECONNECTED, 5u, &conn_ev,
                                          &up_cursor) == 0,
          "sau khi bao loi UPLOAD, phien van duoc tu dong khoi phuc");
    sleep_ms(100);

    pthread_mutex_lock(&peer.mu);
    int up_reqs = peer.upload_req_count;
    int reauths = peer.reauth_seen;
    pthread_mutex_unlock(&peer.mu);
    CHECK(up_reqs == 1, "KHONG bao gio tu dong thu lai mu CMD_UPLOAD (upload_req_count == 1)");
    CHECK(reauths == 1, "da tu dong Re-Auth 1 lan sau khi upload rot");

    client_net_stop(net_up);
    pthread_join(peer_th, NULL);
    fsp_close(peer.listen_fd);
    pthread_mutex_destroy(&peer.mu);
    collector_destroy(&col_up);

    unlink(up_src);
    unlink(users1);
    unlink(perm1);
    unlink(users2);
    unlink(perm2);
    rmdir(tmp_dir);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * [F4-1] Half-Open Blackhole Primary (khong tra PONG) -> client SO_RCVTIMEO
 *        tu cat va failover sang Standby that
 * @covers: UC02, UC03, NFR-D3, NFR-D4, NFR-C3, NFR-G1
 * ------------------------------------------------------------------------- */
typedef struct {
    int listen_fd;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool stop;
    int ping_received;
} blackhole_peer_t;

static void *blackhole_peer_thread(void *arg) {
    blackhole_peer_t *p = (blackhole_peer_t *)arg;
    int fd = accept(p->listen_fd, NULL, NULL);
    if (fd < 0)
        return NULL;

    fsp_frame_t req;
    if (fsp_recv_frame(fd, &req) == 0 && strcmp(req.event, FSP_EV_AUTH_LOGIN) == 0) {
        fsp_frame_free(&req);
        fsp_send_response(fd, FSP_EV_AUTH_LOGIN, FSP_STATUS_OK,
                          "\"token\":\"tok-bh\",\"home\":\"/home/bhuser\"", NULL);

        /* Cho dung 1 khung PING roi IM LANG TUYET DOI (khong tra PONG, khong dong fd) */
        if (fsp_recv_frame(fd, &req) == 0) {
            int is_ping = (req.type == (uint8_t)FSP_MSG_PING);
            fsp_frame_free(&req);
            pthread_mutex_lock(&p->mu);
            if (is_ping)
                p->ping_received = 1;
            while (!p->stop) {
                pthread_cond_wait(&p->cv, &p->mu);
            }
            pthread_mutex_unlock(&p->mu);
        }
    } else {
        fsp_frame_free(&req);
    }

    close(fd);
    return NULL;
}

static int test_nfr_d4_f4_1_half_open_blackhole_timeout_and_failover(void) {
    int fds_before = fsp_test_count_open_fds();

    char tmp_dir[] = "/tmp/fsp_d4_f41_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam F4-1");
    char users_path[256], perm_path[256];
    snprintf(users_path, sizeof(users_path), "%s/users.json", tmp_dir);
    snprintf(perm_path, sizeof(perm_path), "%s/permissions.json", tmp_dir);

    dispatcher_reset();
    CHECK(fsp_user_db_init(users_path) == 0 && fsp_session_init() == 0 &&
              fsp_perm_db_init(perm_path) == 0,
          "init db F4-1");
    fsp_auth_register_handlers();
    uint32_t uid = 0;
    CHECK(fsp_user_register("bhuser", "pass1234", NULL, &uid) == FSP_STATUS_CREATED,
          "tao user bhuser");
    CHECK(fsp_perm_register("/home/bhuser/safe.txt", uid, FSP_DEFAULT_FILE_PERM,
                            FSP_LEVEL_PRIVATE) == FSP_STATUS_CREATED,
          "tao perm safe.txt");

    /* Standby that chay tren cong p2 */
    fsp_server_t *standby = fsp_server_create(0, 16);
    CHECK(standby != NULL, "tao standby F4-1");
    fsp_server_set_verbose(standby, 0);
    uint16_t p2 = fsp_server_port(standby);
    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, standby) == 0, "chay standby F4-1");

    /* Primary ho den im lang chay tren cong p1 */
    blackhole_peer_t peer;
    memset(&peer, 0, sizeof(peer));
    pthread_mutex_init(&peer.mu, NULL);
    pthread_cond_init(&peer.cv, NULL);
    peer.listen_fd = fsp_listen(0, 4);
    CHECK(peer.listen_fd >= 0, "listen blackhole primary");
    uint16_t p1 = fsp_local_port(peer.listen_fd);
    pthread_t peer_th;
    CHECK(pthread_create(&peer_th, NULL, blackhole_peer_thread, &peer) == 0, "chay blackhole peer");

    ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "start client_net F4-1");

    client_net_endpoint_t eps[2];
    memset(eps, 0, sizeof(eps));
    snprintf(eps[0].host, sizeof(eps[0].host), "127.0.0.1");
    eps[0].port = p1;
    snprintf(eps[1].host, sizeof(eps[1].host), "127.0.0.1");
    eps[1].port = p2;
    CHECK(client_net_set_endpoints(net, eps, 2) == 0, "set endpoints [blackhole, standby]");

    client_net_resilience_cfg_t cfg = client_net_default_resilience();
    cfg.heartbeat_ms = 60u;
    cfg.io_timeout_ms = 200u; /* Cat ho den im lang sau 200 ms */
    cfg.base_backoff_ms = 30u;
    cfg.max_backoff_ms = 80u;
    cfg.max_retries = 4u;
    CHECK(client_net_set_resilience(net, &cfg) == 0, "set resilience io_timeout_ms=200");

    client_cmd_t cmd;
    client_net_event_t ev;
    uint64_t id = 0;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = p1;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == 0,
          "connect blackhole OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "bhuser");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "login blackhole OK");

    /* Cho heartbeat gui PING -> bi blackhole -> SO_RCVTIMEO cat -> failover sang Standby p2 */
    size_t cursor = collector_current_count(&col);
    uint64_t t0 = monotonic_ms();
    client_net_event_t conn_ev;
    CHECK(collector_wait_conn_state_after(&col, cursor, CLIENT_CONN_RECONNECTED, 5u, &conn_ev,
                                          &cursor) == 0,
          "phai tu phat hien ho den qua SO_RCVTIMEO va failover sang Standby");
    uint64_t elapsed = monotonic_ms() - t0;
    CHECK(elapsed < 2500u, "thoi gian cat ho den + failover < 2500 ms");
    CHECK(conn_ev.endpoint_port == p2, "da chuyen chinh xac sang Standby p2");

    pthread_mutex_lock(&peer.mu);
    int saw_ping = peer.ping_received;
    pthread_mutex_unlock(&peer.mu);
    CHECK(saw_ping == 1, "xac nhan blackhole primary that su da nhan khung PING");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_GET;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/bhuser/safe.txt");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "CMD_PERM_GET tren Standby hoat dong 200 OK");

    client_net_stop(net);
    collector_destroy(&col);

    pthread_mutex_lock(&peer.mu);
    peer.stop = true;
    pthread_cond_broadcast(&peer.cv);
    pthread_mutex_unlock(&peer.mu);
    pthread_join(peer_th, NULL);
    fsp_close(peer.listen_fd);
    pthread_cond_destroy(&peer.cv);
    pthread_mutex_destroy(&peer.mu);

    fsp_server_request_stop(standby);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(standby);
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();

    unlink(users_path);
    unlink(perm_path);
    rmdir(tmp_dir);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * [F4-2] Lenh thuong nhan 401 -> xoa trang thong tin dang nhap ngay lap tuc,
 *        KHONG tu dong re-auth ngam o nhip heartbeat hoac khi server restart
 * @covers: UC02, UC03, UC04, NFR-D4, NFR-E2, NFR-E4, NFR-C3, NFR-G1
 * ------------------------------------------------------------------------- */
static int test_nfr_d4_f4_2_explicit_401_scrubs_creds_no_silent_reauth(void) {
    int fds_before = fsp_test_count_open_fds();

    char tmp_dir[] = "/tmp/fsp_d4_f42_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam F4-2");
    char users_path[256], perm_path[256];
    snprintf(users_path, sizeof(users_path), "%s/users.json", tmp_dir);
    snprintf(perm_path, sizeof(perm_path), "%s/permissions.json", tmp_dir);

    dispatcher_reset();
    CHECK(fsp_user_db_init(users_path) == 0 && fsp_session_init() == 0 &&
              fsp_perm_db_init(perm_path) == 0,
          "init db F4-2");
    fsp_auth_register_handlers();
    uint32_t uid = 0;
    CHECK(fsp_user_register("revuser", "pass1234", NULL, &uid) == FSP_STATUS_CREATED,
          "tao user revuser");
    CHECK(fsp_perm_register("/home/revuser/doc.txt", uid, FSP_DEFAULT_FILE_PERM,
                            FSP_LEVEL_PRIVATE) == FSP_STATUS_CREATED,
          "tao perm doc.txt");

    fsp_server_t *srv1 = fsp_server_create(0, 16);
    CHECK(srv1 != NULL, "tao srv1 F4-2");
    fsp_server_set_verbose(srv1, 0);
    uint16_t port = fsp_server_port(srv1);
    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv1) == 0, "chay srv1 F4-2");

    ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "start client_net F4-2");

    client_net_resilience_cfg_t cfg = client_net_default_resilience();
    cfg.heartbeat_ms = 50u;
    cfg.base_backoff_ms = 30u;
    cfg.max_backoff_ms = 80u;
    cfg.max_retries = 4u;
    CHECK(client_net_set_resilience(net, &cfg) == 0, "set resilience F4-2");

    client_cmd_t cmd;
    client_net_event_t ev;
    uint64_t id = 0;

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
    cmd.port = port;
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == 0, "connect F4-2 OK");

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_LOGIN;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "revuser");
    snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 && ev.status == FSP_STATUS_OK,
          "login F4-2 OK");

    /* Server chu dong thu hoi phien trong RAM khi TCP van mo */
    fsp_session_destroy_all();
    CHECK(fsp_session_init() == 0, "re-init session table rong");

    /* Lenh thuong nhan 401 -> phai xoa trang thong tin dang nhap ngay lap tuc */
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_PERM_GET;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "/home/revuser/doc.txt");
    id = client_net_post(net, &cmd);
    CHECK(id > 0 && collector_wait_result(&col, id, &ev) == 0 &&
              ev.status == (int)FSP_STATUS_UNAUTHORIZED,
          "CMD_PERM_GET sau thu hoi phien phai tra 401");

    /* Tat srv1 va bat lai srv2 cung cong + cung mat khau cu -> KHONG duoc reconnect ngam */
    fsp_server_request_stop(srv1);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv1);

    fsp_server_t *srv2 = fsp_server_create(port, 16);
    CHECK(srv2 != NULL, "tao srv2 F4-2 cung cong");
    fsp_server_set_verbose(srv2, 0);
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv2) == 0, "chay srv2 F4-2");

    sleep_ms(300);

    CHECK(collector_count_conn_state(&col, CLIENT_CONN_RECONNECTING) == 0u,
          "sau 401 khong duoc kich hoat RECONNECTING");
    CHECK(collector_count_conn_state(&col, CLIENT_CONN_RECONNECTED) == 0u,
          "sau 401 khong duoc tu dong RECONNECTED ngam");
    CHECK(fsp_server_total_accepted(srv2) == 0u,
          "srv2 khong nhan bat ky ket noi re-auth ngam nao sau 401");

    client_net_stop(net);
    collector_destroy(&col);

    fsp_server_request_stop(srv2);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv2);
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();

    unlink(users_path);
    unlink(perm_path);
    rmdir(tmp_dir);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* @covers: UC01, UC02, NFR-D1 */
static int test_connect_reuses_live_unauth_socket_on_repeated_register(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_net_reuse_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "mkdtemp");
    char users_path[256], perm_path[256];
    snprintf(users_path, sizeof(users_path), "%s/users.json", tmp_dir);
    snprintf(perm_path, sizeof(perm_path), "%s/permissions.json", tmp_dir);

    CHECK(fsp_user_db_init(users_path) == 0 && fsp_session_init() == 0 &&
              fsp_perm_db_init(perm_path) == 0,
          "init dbs");
    uint32_t uid = 0;
    CHECK(fsp_user_register("dupuser", "pass1234", NULL, &uid) == 201, "seed dupuser");

    dispatcher_reset();
    fsp_auth_register_handlers();
    fsp_server_t *srv = fsp_server_create(0, 8);
    CHECK(srv != NULL, "create server");
    fsp_server_set_verbose(srv, 0);
    uint16_t port = fsp_server_port(srv);
    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv) == 0, "start server");

    ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "create client_net");

    /* Repeated CMD_CONNECT + CMD_REGISTER (409) to the same endpoint should reuse 1 TCP socket */
    for (int i = 0; i < 4; ++i) {
        client_cmd_t cmd;
        memset(&cmd, 0, sizeof(cmd));
        cmd.type = CMD_CONNECT;
        snprintf(cmd.arg1, sizeof(cmd.arg1), "127.0.0.1");
        cmd.port = port;
        uint64_t id_c = client_net_post(net, &cmd);
        client_net_event_t ev;
        CHECK(collector_wait_result(&col, id_c, &ev) == 0 && ev.status == 0, "CMD_CONNECT -> 0");

        memset(&cmd, 0, sizeof(cmd));
        cmd.type = CMD_REGISTER;
        snprintf(cmd.arg1, sizeof(cmd.arg1), "dupuser");
        snprintf(cmd.arg2, sizeof(cmd.arg2), "pass1234");
        uint64_t id_r = client_net_post(net, &cmd);
        CHECK(collector_wait_result(&col, id_r, &ev) == 0 && ev.status == 409,
              "repeated duplicate register returns 409 on reused socket");
    }

    client_net_stop(net);
    collector_destroy(&col);
    fsp_server_request_stop(srv);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv);
    dispatcher_reset();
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
    RUN_TEST(test_nfr_d4_resilience_config_and_endpoints, passed);
    RUN_TEST(test_nfr_d4_heartbeat_keeps_idle_session_alive, passed);
    RUN_TEST(test_nfr_d4_primary_restart_mode2_reauth_and_cwd_restore, passed);
    RUN_TEST(test_nfr_d4_active_standby_failover_rpo0_rto5s, passed);
    RUN_TEST(test_nfr_d4_security_guards_401_exhausted_and_upload_fail_closed, passed);
    RUN_TEST(test_nfr_d4_f4_1_half_open_blackhole_timeout_and_failover, passed);
    RUN_TEST(test_nfr_d4_f4_2_explicit_401_scrubs_creds_no_silent_reauth, passed);
    RUN_TEST(test_connect_reuses_live_unauth_socket_on_repeated_register, passed);

    printf("\n=== ALL %d CLIENT NET TESTS PASSED ===\n", passed);
    return 0;
}
