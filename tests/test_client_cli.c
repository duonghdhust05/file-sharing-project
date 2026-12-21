/*
 * ============================================================================
 * Adversarial 3-Layer Tests for CLI Client (M4.1 - NFR-H2)
 * Covers: UC01-UC13, NFR-H2, NFR-F2, NFR-F4
 * ============================================================================
 */

#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "client/fsp_cli.h"
#include "client/fsp_client_api.h"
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

static uint64_t be64_read(const uint8_t *p) {
    return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) | ((uint64_t)p[2] << 40) |
           ((uint64_t)p[3] << 32) | ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
           ((uint64_t)p[6] << 8) | (uint64_t)p[7];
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

static size_t read_stream(FILE *fp, char *buf, size_t cap) {
    fflush(fp);
    rewind(fp);
    size_t n = fread(buf, 1, cap - 1u, fp);
    buf[n] = '\0';
    return n;
}

static void reset_stream(FILE *fp) {
    rewind(fp);
    if (ftruncate(fileno(fp), 0) != 0) {
        /* ignore */
    }
    rewind(fp);
}

/* ---------------------------------------------------------------------------
 * Layer 1: Pure Sans-IO Tokenizer & Built-in CLI Commands
 * @covers: NFR-H2, NFR-F2
 * ------------------------------------------------------------------------- */
static int test_tier1_cli_tokenizer_and_builtin_cmds(void) {
    int fds_before = fsp_test_count_open_fds();
    char argv[FSP_CLI_MAX_ARGS][FSP_CLI_MAX_ARG_LEN];

    int n = fsp_cli_tokenize("put \"my doc.txt\" \"/home/an/my doc.txt\"", argv, FSP_CLI_MAX_ARGS);
    CHECK(n == 3, "tokenizer phai tach dung 3 token co ngoac kep");
    CHECK(strcmp(argv[0], "put") == 0, "token 0 phai la put");
    CHECK(strcmp(argv[1], "my doc.txt") == 0, "token 1 phai la my doc.txt");
    CHECK(strcmp(argv[2], "/home/an/my doc.txt") == 0, "token 2 phai la /home/an/my doc.txt");

    CHECK(fsp_cli_tokenize("   \n", argv, FSP_CLI_MAX_ARGS) == 0, "dong trong tra ve 0");
    CHECK(fsp_cli_tokenize("# test comment", argv, FSP_CLI_MAX_ARGS) == 0, "dong comment tra ve 0");
    CHECK(fsp_cli_tokenize("put \"unclosed", argv, FSP_CLI_MAX_ARGS) == -1,
          "ngoac kep khong dong tra ve -1");
    CHECK(fsp_cli_tokenize("a b c d e f g h i", argv, FSP_CLI_MAX_ARGS) == -1,
          "vuot qua max_args tra ve -1");

    fsp_client_t cli;
    fsp_client_init(&cli);

    FILE *out = tmpfile();
    FILE *err = tmpfile();
    CHECK(out != NULL && err != NULL, "tao tmpfile out/err");

    char out_buf[4096];
    char err_buf[4096];

    CHECK(fsp_cli_exec_line(&cli, "   \n", out, err) == FSP_CLI_OK, "dong trong -> FSP_CLI_OK");
    CHECK(fsp_cli_exec_line(&cli, "# test comment", out, err) == FSP_CLI_OK,
          "comment -> FSP_CLI_OK");
    CHECK(fsp_cli_exec_line(&cli, "put \"unclosed", out, err) == FSP_CLI_ERR,
          "ngoac kep loi -> FSP_CLI_ERR");

    reset_stream(out);
    reset_stream(err);
    CHECK(fsp_cli_exec_line(&cli, "help", out, err) == FSP_CLI_OK, "help -> FSP_CLI_OK");
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "register") != NULL && strstr(out_buf, "chmod") != NULL,
          "help phai in danh sach lenh co register va chmod");

    CHECK(fsp_cli_exec_line(&cli, "quit", out, err) == FSP_CLI_QUIT, "quit -> FSP_CLI_QUIT");
    CHECK(fsp_cli_exec_line(&cli, "exit", out, err) == FSP_CLI_QUIT, "exit -> FSP_CLI_QUIT");

    reset_stream(err);
    CHECK(fsp_cli_exec_line(&cli, "foobar", out, err) == FSP_CLI_ERR,
          "lenh khong ton tai -> FSP_CLI_ERR");
    read_stream(err, err_buf, sizeof(err_buf));
    CHECK(err_buf[0] != '\0', "lenh la phai ghi thong bao loi ra err");

    reset_stream(err);
    CHECK(fsp_cli_exec_line(&cli, "login onlyuser", out, err) == FSP_CLI_ERR,
          "thieu tham so -> FSP_CLI_ERR");
    read_stream(err, err_buf, sizeof(err_buf));
    CHECK(err_buf[0] != '\0', "thieu tham so phai ghi thong bao loi ra err");

    fclose(out);
    fclose(err);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Layer 2: Component Socketpair Tests (ls, mv, put, get, putdir, getdir, find)
 * @covers: UC04, UC07, UC08, UC09, UC10, UC11, UC12, NFR-H2, NFR-F4
 * ------------------------------------------------------------------------- */
typedef struct {
    int fd;
    const uint8_t *expected_file;
    size_t expected_len;
    int upload_ok;
} cli_peer_arg_t;

static void *peer_cli_fs_server(void *arg) {
    cli_peer_arg_t *a = (cli_peer_arg_t *)arg;
    fsp_frame_t req;

    /* 1. ls /home/an */
    if (fsp_recv_frame(a->fd, &req) == 0) {
        if (strcmp(req.event, FSP_EV_DIR_LIST) == 0) {
            fsp_send_response(a->fd, req.event, FSP_STATUS_OK, "\"path\":\"/home/an\",\"count\":2",
                              "sub\td\t0\t1700\tan\t0755\t0\nhello.txt\tf\t5\t1701\tan\t0644\t1\n");
        }
        fsp_frame_free(&req);
    }

    /* 2. mv /home/an/a.txt b.txt */
    if (fsp_recv_frame(a->fd, &req) == 0) {
        fsp_send_response(a->fd, req.event, FSP_STATUS_OK, NULL, NULL);
        fsp_frame_free(&req);
    }

    /* 2b. mv cross-dir (FS_MOVE) & cp (FS_COPY) */
    if (fsp_recv_frame(a->fd, &req) == 0 && strcmp(req.event, FSP_EV_FS_MOVE) == 0) {
        fsp_frame_free(&req);
        fsp_send_response(a->fd, FSP_EV_FS_MOVE, FSP_STATUS_OK, "\"path\":\"/home/an/sub/a.txt\"",
                          NULL);
    }
    if (fsp_recv_frame(a->fd, &req) == 0 && strcmp(req.event, FSP_EV_FS_COPY) == 0) {
        fsp_frame_free(&req);
        fsp_send_response(a->fd, FSP_EV_FS_COPY, FSP_STATUS_CREATED,
                          "\"path\":\"/home/an/sub/copy.txt\",\"copied\":2,\"skipped\":1", NULL);
    }
    if (fsp_recv_frame(a->fd, &req) == 0 && strcmp(req.event, FSP_EV_FS_COPY) == 0) {
        char cf[32] = {0};
        if (req.payload)
            (void)fsp_json_get_str((const char *)req.payload, "conflict", cf, sizeof(cf));
        fsp_frame_free(&req);
        fsp_send_response(a->fd, FSP_EV_FS_COPY,
                          strcmp(cf, "rename") == 0 ? FSP_STATUS_CREATED : FSP_STATUS_BAD_REQUEST,
                          "\"path\":\"/home/an/sub/copy (1).txt\",\"copied\":1,\"skipped\":0",
                          NULL);
    }

    /* 3. put src.bin -> /home/an/src.bin */
    if (fsp_recv_frame(a->fd, &req) == 0 && strcmp(req.event, FSP_EV_FILE_UPLOAD_REQ) == 0) {
        fsp_frame_free(&req);
        fsp_send_response(a->fd, FSP_EV_FILE_UPLOAD_REQ, FSP_STATUS_OK,
                          "\"transfer_id\":\"tx-cli-up\",\"chunk_size\":65536,\"total_chunks\":1",
                          NULL);
        fsp_frame_t cf, fin;
        if (fsp_recv_frame(a->fd, &cf) == 0) {
            if (cf.type == FSP_MSG_FILE_CHUNK &&
                cf.payload_len == FSP_CHUNK_HEADER_SIZE + a->expected_len) {
                uint32_t csz = be32_read(cf.payload + 80);
                uint32_t crc = be32_read(cf.payload + 84);
                const uint8_t *data = cf.payload + FSP_CHUNK_HEADER_SIZE;
                if (csz == a->expected_len && fsp_crc32(data, csz) == crc &&
                    memcmp(data, a->expected_file, a->expected_len) == 0) {
                    a->upload_ok = 1;
                }
            }
            fsp_frame_free(&cf);
        }
        if (fsp_recv_frame(a->fd, &fin) == 0) {
            fsp_send_response(a->fd, fin.event,
                              a->upload_ok ? FSP_STATUS_CREATED : FSP_STATUS_BAD_REQUEST, NULL,
                              NULL);
            fsp_frame_free(&fin);
        }
    }

    /* 4. get /home/an/src.bin -> dst.bin */
    if (fsp_recv_frame(a->fd, &req) == 0 && strcmp(req.event, FSP_EV_FILE_DOWNLOAD_REQ) == 0) {
        fsp_frame_free(&req);
        char fields[160];
        snprintf(fields, sizeof(fields),
                 "\"transfer_id\":\"tx-cli-dl\",\"size\":%zu,\"total_chunks\":1", a->expected_len);
        fsp_send_response(a->fd, FSP_EV_FILE_DOWNLOAD_REQ, FSP_STATUS_OK, fields, NULL);

        uint8_t *buf = malloc(FSP_CHUNK_HEADER_SIZE + a->expected_len);
        if (buf) {
            memset(buf, 0, FSP_CHUNK_HEADER_SIZE);
            snprintf((char *)buf, FSP_UUID_MAX_LEN, "tx-cli-dl");
            be64_write(buf + 64, 0u);
            be64_write(buf + 72, 1u);
            be32_write(buf + 80, (uint32_t)a->expected_len);
            be32_write(buf + 84, fsp_crc32(a->expected_file, a->expected_len));
            memcpy(buf + FSP_CHUNK_HEADER_SIZE, a->expected_file, a->expected_len);
            fsp_send_frame(a->fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", buf,
                           (uint32_t)(FSP_CHUNK_HEADER_SIZE + a->expected_len));
            free(buf);
        }
    }

    /* 5. putdir */
    if (fsp_recv_frame(a->fd, &req) == 0 && strcmp(req.event, FSP_EV_FOLDER_UPLOAD_REQ) == 0) {
        fsp_frame_free(&req);
        fsp_send_response(a->fd, FSP_EV_FOLDER_UPLOAD_REQ, FSP_STATUS_CREATED, "\"dirs\":1", NULL);
        if (fsp_recv_frame(a->fd, &req) == 0 && strcmp(req.event, FSP_EV_FILE_UPLOAD_REQ) == 0) {
            fsp_frame_free(&req);
            fsp_send_response(
                a->fd, FSP_EV_FILE_UPLOAD_REQ, FSP_STATUS_OK,
                "\"transfer_id\":\"tx-fd-up\",\"chunk_size\":65536,\"total_chunks\":1", NULL);
            fsp_frame_t cf, fin;
            if (fsp_recv_frame(a->fd, &cf) == 0)
                fsp_frame_free(&cf);
            if (fsp_recv_frame(a->fd, &fin) == 0) {
                fsp_send_response(a->fd, fin.event, FSP_STATUS_CREATED, NULL, NULL);
                fsp_frame_free(&fin);
            }
        }
    }

    /* 6. getdir */
    if (fsp_recv_frame(a->fd, &req) == 0 && strcmp(req.event, FSP_EV_FOLDER_DOWNLOAD_REQ) == 0) {
        fsp_frame_free(&req);
        fsp_send_response(a->fd, FSP_EV_FOLDER_DOWNLOAD_REQ, FSP_STATUS_OK,
                          "\"count\":2,\"skipped\":1", "d\tsub\nf\tsub/note.txt\t5\n");
        if (fsp_recv_frame(a->fd, &req) == 0 && strcmp(req.event, FSP_EV_FILE_DOWNLOAD_REQ) == 0) {
            fsp_frame_free(&req);
            fsp_send_response(a->fd, FSP_EV_FILE_DOWNLOAD_REQ, FSP_STATUS_OK,
                              "\"transfer_id\":\"tx-fd-dl\",\"size\":5,\"total_chunks\":1", NULL);
            uint8_t buf[FSP_CHUNK_HEADER_SIZE + 5];
            memset(buf, 0, sizeof(buf));
            snprintf((char *)buf, FSP_UUID_MAX_LEN, "tx-fd-dl");
            be64_write(buf + 64, 0u);
            be64_write(buf + 72, 1u);
            be32_write(buf + 80, 5u);
            memcpy(buf + FSP_CHUNK_HEADER_SIZE, "CLI5B", 5);
            be32_write(buf + 84, fsp_crc32("CLI5B", 5));
            fsp_send_frame(a->fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", buf, sizeof(buf));
        }
    }

    /* 7. find */
    if (fsp_recv_frame(a->fd, &req) == 0 && strcmp(req.event, FSP_EV_SEARCH_QUERY) == 0) {
        fsp_frame_free(&req);
        fsp_send_response(a->fd, FSP_EV_SEARCH_QUERY, FSP_STATUS_OK, "\"count\":1",
                          "/home/an/report.pdf\t4096\tan\n");
    }

    (void)be64_read;
    return NULL;
}

static int test_tier2_cli_fs_transfer_search_wire(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_cli_t2_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam T2");

    const size_t file_len = 4096u;
    uint8_t *orig = malloc(file_len);
    CHECK(orig != NULL, "cap phat 4096B");
    for (size_t i = 0; i < file_len; ++i) {
        orig[i] = (uint8_t)((i * 13u + 5u) & 0xFFu);
    }

    char src_path[256], dst_path[256], updir[256], upsub[280], upfile[300], dldir[256], dlsub[280],
        dlfile[300];
    snprintf(src_path, sizeof(src_path), "%s/src.bin", tmp_dir);
    snprintf(dst_path, sizeof(dst_path), "%s/dst.bin", tmp_dir);
    snprintf(updir, sizeof(updir), "%s/updir", tmp_dir);
    snprintf(upsub, sizeof(upsub), "%s/sub", updir);
    snprintf(upfile, sizeof(upfile), "%s/in.txt", upsub);
    snprintf(dldir, sizeof(dldir), "%s/dldir", tmp_dir);
    snprintf(dlsub, sizeof(dlsub), "%s/sub", dldir);
    snprintf(dlfile, sizeof(dlfile), "%s/note.txt", dlsub);

    FILE *fp = fopen(src_path, "wb");
    CHECK(fp != NULL && fwrite(orig, 1, file_len, fp) == file_len, "ghi src.bin");
    fclose(fp);

    CHECK(mkdir(updir, 0755) == 0 && mkdir(upsub, 0755) == 0, "tao updir");
    fp = fopen(upfile, "wb");
    CHECK(fp != NULL && fwrite("HELLO", 1, 5, fp) == 5, "ghi updir/sub/in.txt");
    fclose(fp);

    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair cli T2");
    cli_peer_arg_t arg = {sv[1], orig, file_len, 0};
    pthread_t th;
    CHECK(pthread_create(&th, NULL, peer_cli_fs_server, &arg) == 0, "peer thread");

    fsp_client_t cli;
    fsp_client_init(&cli);
    cli.fd = sv[0];
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-cli");

    FILE *out = tmpfile();
    FILE *err = tmpfile();
    CHECK(out != NULL && err != NULL, "tao tmpfile out/err");

    char cmd[640], out_buf[4096];

    reset_stream(out);
    CHECK(fsp_cli_exec_line(&cli, "ls /home/an", out, err) == FSP_CLI_OK, "ls -> FSP_CLI_OK");
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "hello.txt") != NULL, "ls output phai chua hello.txt");

    CHECK(fsp_cli_exec_line(&cli, "mv /home/an/a.txt b.txt", out, err) == FSP_CLI_OK,
          "mv -> FSP_CLI_OK");

    reset_stream(out);
    CHECK(fsp_cli_exec_line(&cli, "mv /home/an/a.txt /home/an/sub/a.txt", out, err) == FSP_CLI_OK,
          "mv cross-dir -> FSP_CLI_OK");
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "/home/an/sub/a.txt") != NULL, "mv cross-dir prints dest path");

    reset_stream(out);
    CHECK(
        fsp_cli_exec_line(&cli, "cp /home/an/a.txt /home/an/sub/copy.txt", out, err) == FSP_CLI_OK,
        "cp -> FSP_CLI_OK");
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "/home/an/sub/copy.txt") != NULL && strstr(out_buf, "2") != NULL &&
              strstr(out_buf, "1") != NULL,
          "cp prints dest path and copied/skipped counts");

    reset_stream(out);
    CHECK(fsp_cli_exec_line(&cli, "cp --rename /home/an/a.txt /home/an/sub/copy.txt", out, err) ==
              FSP_CLI_OK,
          "cp --rename -> FSP_CLI_OK");
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "/home/an/sub/copy (1).txt") != NULL,
          "cp --rename prints server-resolved auto-suffixed path");

    reset_stream(out);
    snprintf(cmd, sizeof(cmd), "put \"%s\" /home/an/src.bin", src_path);
    CHECK(fsp_cli_exec_line(&cli, cmd, out, err) == FSP_CLI_OK, "put -> FSP_CLI_OK");
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "100%") != NULL, "put phai in tien trinh 100%");

    snprintf(cmd, sizeof(cmd), "get /home/an/src.bin \"%s\"", dst_path);
    CHECK(fsp_cli_exec_line(&cli, cmd, out, err) == FSP_CLI_OK, "get -> FSP_CLI_OK");
    CHECK_NO_PART_FILES(tmp_dir);

    uint8_t *got = malloc(file_len);
    CHECK(got != NULL, "malloc got");
    fp = fopen(dst_path, "rb");
    CHECK(fp != NULL && fread(got, 1, file_len, fp) == file_len && memcmp(orig, got, file_len) == 0,
          "get phai ghi du 4096B khop tung byte");
    fclose(fp);
    free(got);

    snprintf(cmd, sizeof(cmd), "putdir \"%s\" /home/an/updir", updir);
    CHECK(fsp_cli_exec_line(&cli, cmd, out, err) == FSP_CLI_OK, "putdir -> FSP_CLI_OK");

    reset_stream(out);
    snprintf(cmd, sizeof(cmd), "getdir /home/an/updir \"%s\"", dldir);
    CHECK(fsp_cli_exec_line(&cli, cmd, out, err) == FSP_CLI_OK, "getdir -> FSP_CLI_OK");
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "1") != NULL, "getdir phai bao so muc skipped=1");

    char note[16] = {0};
    fp = fopen(dlfile, "rb");
    CHECK(fp != NULL && fread(note, 1, 5, fp) == 5 && strcmp(note, "CLI5B") == 0,
          "file trong dldir khop");
    fclose(fp);

    reset_stream(out);
    CHECK(fsp_cli_exec_line(&cli, "find report pdf", out, err) == FSP_CLI_OK, "find -> FSP_CLI_OK");
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "/home/an/report.pdf") != NULL, "find output phai chua report.pdf");

    fsp_client_disconnect(&cli);
    pthread_join(th, NULL);
    close(sv[1]);
    CHECK(arg.upload_ok == 1, "peer xac nhan du lieu upload dung CRC32");

    fclose(out);
    fclose(err);

    unlink(src_path);
    unlink(dst_path);
    unlink(upfile);
    rmdir(upsub);
    rmdir(updir);
    unlink(dlfile);
    rmdir(dlsub);
    rmdir(dldir);
    rmdir(tmp_dir);
    free(orig);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Layer 3: Real Loopback Server (M1 + M2) — register, login, chmod, getperm, logout
 * @covers: UC01, UC02, UC03, UC13, NFR-H2
 * ------------------------------------------------------------------------- */
static void *run_real_server(void *arg) {
    fsp_server_run((fsp_server_t *)arg);
    return NULL;
}

static int test_tier3_cli_loopback_auth_and_perm(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_cli_t3_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam server T3");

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

    fsp_client_t cli;
    fsp_client_init(&cli);
    CHECK(fsp_client_connect(&cli, "127.0.0.1", port) == 0, "connect loopback");

    FILE *out = tmpfile();
    FILE *err = tmpfile();
    CHECK(out != NULL && err != NULL, "tao tmpfile out/err");

    CHECK(fsp_cli_exec_line(&cli, "ping", out, err) == FSP_CLI_OK, "ping -> FSP_CLI_OK");
    CHECK(fsp_cli_exec_line(&cli, "register cliuser pass1234", out, err) == FSP_CLI_OK,
          "register cliuser -> FSP_CLI_OK");
    CHECK(fsp_cli_exec_line(&cli, "login cliuser pass1234", out, err) == FSP_CLI_OK,
          "login cliuser -> FSP_CLI_OK");
    CHECK(cli.is_logged_in, "cli.is_logged_in phai true");

    fsp_user_t u;
    CHECK(fsp_user_find_by_name("cliuser", &u) == 0, "tim user cliuser");
    CHECK(fsp_perm_register("/home/cliuser/doc.txt", u.id, FSP_DEFAULT_FILE_PERM,
                            FSP_LEVEL_PRIVATE) == FSP_STATUS_CREATED,
          "dang ky metadata file test");

    CHECK(
        fsp_cli_exec_line(&cli, "chmod /home/cliuser/doc.txt 0640 SHARED", out, err) == FSP_CLI_OK,
        "chmod -> FSP_CLI_OK");

    uint32_t peer_id = 0;
    CHECK(fsp_user_register("clibinh", "pass1234", NULL, &peer_id) == FSP_STATUS_CREATED,
          "tao clibinh");
    CHECK(fsp_cli_exec_line(&cli, "share /home/cliuser/doc.txt clibinh r", out, err) == FSP_CLI_OK,
          "share -> FSP_CLI_OK");

    reset_stream(out);
    CHECK(fsp_cli_exec_line(&cli, "getperm /home/cliuser/doc.txt", out, err) == FSP_CLI_OK,
          "getperm -> FSP_CLI_OK");
    char out_buf[1024];
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "0640") != NULL && strstr(out_buf, "SHARED") != NULL &&
              strstr(out_buf, "clibinh") != NULL,
          "getperm phai hien 0640, SHARED va clibinh");

    CHECK(fsp_cli_exec_line(&cli, "unshare /home/cliuser/doc.txt clibinh", out, err) == FSP_CLI_OK,
          "unshare -> FSP_CLI_OK");

    /* Slice 2: CLI relative paths for chmod / share / getperm */
    CHECK(fsp_cli_exec_line(&cli, "chmod doc.txt 0644 PUBLIC", out, err) == FSP_CLI_OK,
          "chmod relative path -> FSP_CLI_OK");
    CHECK(fsp_cli_exec_line(&cli, "share ./doc.txt clibinh r", out, err) == FSP_CLI_OK,
          "share relative path -> FSP_CLI_OK");
    reset_stream(out);
    CHECK(fsp_cli_exec_line(&cli, "getperm doc.txt", out, err) == FSP_CLI_OK,
          "getperm relative path -> FSP_CLI_OK");
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "0644") != NULL && strstr(out_buf, "PUBLIC") != NULL &&
              strstr(out_buf, "clibinh") != NULL,
          "getperm relative path shows 0644, PUBLIC, clibinh");

    CHECK(fsp_cli_exec_line(&cli, "logout", out, err) == FSP_CLI_OK, "logout -> FSP_CLI_OK");
    CHECK(!cli.is_logged_in, "sau logout is_logged_in phai false");

    fclose(out);
    fclose(err);
    fsp_client_disconnect(&cli);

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

/* @covers: NFR-H2, NFR-F5 */
static int test_cli_language_switching(void) {
    CHECK(fsp_cli_get_lang() == FSP_LANG_EN, "CLI defaults to EN");
    FILE *out = tmpfile();
    FILE *err = tmpfile();
    CHECK(out != NULL && err != NULL, "tmpfile");

    CHECK(fsp_cli_exec_line(NULL, "lang vi", out, err) == FSP_CLI_OK, "switch CLI to VI");
    CHECK(fsp_cli_get_lang() == FSP_LANG_VI, "CLI lang is VI");
    reset_stream(out);
    CHECK(fsp_cli_exec_line(NULL, "help", out, err) == FSP_CLI_OK, "help in VI");
    char buf[2048];
    read_stream(out, buf, sizeof(buf));
    CHECK(strstr(buf, "Danh sách lệnh") != NULL && strstr(buf, "đích danh") != NULL,
          "VI help printed with proper Vietnamese spelling");

    CHECK(fsp_cli_exec_line(NULL, "lang jp", out, err) == FSP_CLI_ERR, "invalid lang fails");

    CHECK(fsp_cli_exec_line(NULL, "lang en", out, err) == FSP_CLI_OK, "switch CLI back to EN");
    CHECK(fsp_cli_get_lang() == FSP_LANG_EN, "CLI lang is EN");
    reset_stream(out);
    CHECK(fsp_cli_exec_line(NULL, "help", out, err) == FSP_CLI_OK, "help in EN");
    read_stream(out, buf, sizeof(buf));
    CHECK(strstr(buf, "FSP CLI Commands") != NULL && strstr(buf, "List directory") != NULL,
          "EN help printed");

    fclose(out);
    fclose(err);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Slice M4-2 (RT-M4-04): CLI chmod preserves sharing_level & cd prints resolved cwd
 * @covers: UC04, UC13, FR-2.2, FR-6.4, NFR-H2
 * ------------------------------------------------------------------------- */
static void *peer_cd_resolved(void *arg) {
    int fd = *(int *)arg;
    fsp_frame_t req;
    if (fsp_recv_frame(fd, &req) == 0) {
        if (strcmp(req.event, FSP_EV_DIR_CHANGE) == 0) {
            fsp_send_response(fd, req.event, FSP_STATUS_OK, "\"path\":\"/home/an\"", NULL);
        }
        fsp_frame_free(&req);
    }
    return NULL;
}

static int test_m4_slice2_chmod_preserves_level_and_cd_prints_resolved(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_cli_s2_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "mkdtemp s2");

    /* 1. CLI cd .. must print resolved cli->current_dir (/home/an), not raw '..' */
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair cd");
    pthread_t cd_th;
    CHECK(pthread_create(&cd_th, NULL, peer_cd_resolved, &sv[1]) == 0, "peer cd");

    fsp_client_t cli;
    fsp_client_init(&cli);
    cli.fd = sv[0];
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-cd");
    snprintf(cli.current_dir, sizeof(cli.current_dir), "/home/an/sub");

    FILE *out = tmpfile();
    FILE *err = tmpfile();
    CHECK(out != NULL && err != NULL, "tmpfile out/err");

    char out_buf[1024];
    CHECK(fsp_cli_exec_line(&cli, "cd ..", out, err) == FSP_CLI_OK, "cd .. -> OK");
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "/home/an") != NULL && strstr(out_buf, "..") == NULL,
          "cd .. must display resolved path /home/an, not raw '..'");

    fsp_client_disconnect(&cli);
    pthread_join(cd_th, NULL);
    close(sv[1]);

    /* 2. CLI chmod <path> <mode> (omitting [level]) must NOT downgrade SHARED to PRIVATE */
    char users_path[256], perm_path[256];
    snprintf(users_path, sizeof(users_path), "%s/users.json", tmp_dir);
    snprintf(perm_path, sizeof(perm_path), "%s/permissions.json", tmp_dir);
    CHECK(fsp_user_db_init(users_path) == 0, "init user db s2");
    CHECK(fsp_session_init() == 0, "init session s2");
    CHECK(fsp_perm_db_init(perm_path) == 0, "init perm db s2");

    dispatcher_reset();
    fsp_auth_register_handlers();
    fsp_server_t *srv = fsp_server_create(0, 8);
    CHECK(srv != NULL, "create server s2");
    fsp_server_set_verbose(srv, 0);
    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv) == 0, "run server s2");

    fsp_client_init(&cli);
    CHECK(fsp_client_connect(&cli, "127.0.0.1", fsp_server_port(srv)) == 0, "connect s2");
    CHECK(fsp_cli_exec_line(&cli, "register s2user pass1234", out, err) == FSP_CLI_OK, "reg s2");
    CHECK(fsp_cli_exec_line(&cli, "login s2user pass1234", out, err) == FSP_CLI_OK, "login s2");

    fsp_user_t u;
    CHECK(fsp_user_find_by_name("s2user", &u) == 0, "find s2user");
    CHECK(fsp_perm_register("/home/s2user/shared.txt", u.id, 0644, FSP_LEVEL_SHARED) ==
              FSP_STATUS_CREATED,
          "register SHARED file");

    reset_stream(out);
    CHECK(fsp_cli_exec_line(&cli, "chmod /home/s2user/shared.txt 0640", out, err) == FSP_CLI_OK,
          "chmod without level -> OK");
    reset_stream(out);
    CHECK(fsp_cli_exec_line(&cli, "getperm /home/s2user/shared.txt", out, err) == FSP_CLI_OK,
          "getperm after chmod -> OK");
    read_stream(out, out_buf, sizeof(out_buf));
    CHECK(strstr(out_buf, "0640") != NULL && strstr(out_buf, "SHARED") != NULL,
          "chmod omitting [level] must preserve SHARED instead of clobbering to PRIVATE");

    /* Also verify direct SDK call with level == NULL preserves PUBLIC */
    CHECK(fsp_client_set_perm(&cli, "/home/s2user/shared.txt", "0644", "PUBLIC", false) ==
              FSP_STATUS_OK,
          "set PUBLIC");
    CHECK(
        fsp_client_set_perm(&cli, "/home/s2user/shared.txt", "0600", NULL, false) == FSP_STATUS_OK,
        "set_perm level=NULL -> 200");
    fsp_perm_info_t info;
    CHECK(fsp_client_get_perm(&cli, "/home/s2user/shared.txt", &info) == FSP_STATUS_OK &&
              info.perm_bits == 0600u && info.sharing_level == FSP_LEVEL_PUBLIC,
          "SDK set_perm(level=NULL) preserves PUBLIC");

    (void)fsp_client_logout(&cli);
    fsp_client_disconnect(&cli);
    fclose(out);
    fclose(err);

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

    RUN_TEST(test_tier1_cli_tokenizer_and_builtin_cmds, passed);
    RUN_TEST(test_tier2_cli_fs_transfer_search_wire, passed);
    RUN_TEST(test_tier3_cli_loopback_auth_and_perm, passed);
    RUN_TEST(test_cli_language_switching, passed);
    RUN_TEST(test_m4_slice2_chmod_preserves_level_and_cd_prints_resolved, passed);

    printf("\n=== ALL %d CLI CLIENT TESTS PASSED ===\n", passed);
    return 0;
}
