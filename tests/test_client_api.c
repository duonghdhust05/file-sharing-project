/*
 * ============================================================================
 * Adversarial 4-Layer Tests for Client SDK (M4.0b - fsp_client_api)
 * Covers: UC01-UC13, FR-1.x..FR-6.x, NFR-A1..A4, NFR-B1, NFR-D1, NFR-E2
 * ============================================================================
 */

#include <arpa/inet.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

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

static uint64_t be64_read(const uint8_t *p) {
    return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) | ((uint64_t)p[2] << 40) |
           ((uint64_t)p[3] << 32) | ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
           ((uint64_t)p[6] << 8) | (uint64_t)p[7];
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
 * Layer 1: Pure Sans-IO Unit Tests (Chunk Header & TSV Parsers)
 * @covers: UC04, UC08, UC10, UC11, UC12, NFR-A4
 * ------------------------------------------------------------------------- */
static int test_tier1_chunk_header_and_tsv_parsers(void) {
    FileChunkHeader in_hdr;
    memset(&in_hdr, 0, sizeof(in_hdr));
    snprintf(in_hdr.transfer_id, sizeof(in_hdr.transfer_id), "tx-001");
    in_hdr.chunk_index = 2;
    in_hdr.total_chunks = 5;
    in_hdr.chunk_size = 65536u;
    in_hdr.chunk_crc = 0x12345678u;

    uint8_t wire[FSP_CHUNK_HEADER_SIZE];
    CHECK(fsp_chunk_header_pack(&in_hdr, wire) == 0, "pack FileChunkHeader phai thanh cong");
    CHECK(be64_read(wire + 64) == 2u, "chunk_index phai o big-endian offset 64");
    CHECK(be64_read(wire + 72) == 5u, "total_chunks phai o big-endian offset 72");
    CHECK(be32_read(wire + 80) == 65536u, "chunk_size phai o big-endian offset 80");
    CHECK(be32_read(wire + 84) == 0x12345678u, "chunk_crc phai o big-endian offset 84");

    FileChunkHeader out_hdr;
    CHECK(fsp_chunk_header_unpack(wire, &out_hdr) == 0, "unpack FileChunkHeader phai thanh cong");
    CHECK(strcmp(out_hdr.transfer_id, "tx-001") == 0, "transfer_id khop");
    CHECK(out_hdr.chunk_index == 2u && out_hdr.total_chunks == 5u, "index/total khop");
    CHECK(out_hdr.chunk_size == 65536u && out_hdr.chunk_crc == 0x12345678u, "size/crc khop");

    /* Reject oversized chunk_size > 65536 */
    be32_write(wire + 80, 65537u);
    CHECK(fsp_chunk_header_unpack(wire, &out_hdr) == -1, "chunk_size > 64KB phai bi tu choi");

    /* DIR_LIST TSV */
    const char *dir_tsv =
        "docs\td\t0\t1700000000\tan\t0755\t0\nreport.pdf\tf\t1024\t1700000100\tbinh\t0644\t2\n";
    fsp_dir_entry_t entries[4];
    size_t count = 0;
    CHECK(fsp_client_parse_dir_list_tsv(dir_tsv, entries, 4, &count) == 0, "parse DIR_LIST TSV");
    CHECK(count == 2, "phai parse dung 2 dong DIR_LIST");
    CHECK(strcmp(entries[0].name, "docs") == 0 && entries[0].is_dir &&
              entries[0].perm_bits == 0755u && entries[0].sharing_level == 0,
          "entry 0 DIR_LIST dung");
    CHECK(strcmp(entries[1].name, "report.pdf") == 0 && !entries[1].is_dir &&
              entries[1].size == 1024u && entries[1].perm_bits == 0644u &&
              entries[1].sharing_level == 2,
          "entry 1 DIR_LIST dung");

    /* SEARCH_QUERY TSV */
    const char *search_tsv = "/home/an/notes.txt\t512\tan\n/shared/guide.txt\t2048\tbinh\n";
    fsp_search_entry_t s_entries[4];
    size_t s_count = 0;
    CHECK(fsp_client_parse_search_tsv(search_tsv, s_entries, 4, &s_count) == 0,
          "parse SEARCH_QUERY TSV");
    CHECK(s_count == 2, "phai parse dung 2 dong SEARCH_QUERY");
    CHECK(strcmp(s_entries[0].path, "/home/an/notes.txt") == 0 && s_entries[0].size == 512u &&
              strcmp(s_entries[0].owner, "an") == 0,
          "search entry 0 dung");

    /* MANIFEST TSV */
    const char *man_tsv = "d\tsub\nf\tsub/a.txt\t12\n";
    fsp_manifest_entry_t m_entries[4];
    size_t m_count = 0;
    CHECK(fsp_client_parse_manifest_tsv(man_tsv, m_entries, 4, &m_count) == 0,
          "parse MANIFEST TSV");
    CHECK(m_count == 2, "phai parse dung 2 dong MANIFEST");
    CHECK(m_entries[0].is_dir && strcmp(m_entries[0].rel_path, "sub") == 0, "manifest dir dung");
    CHECK(!m_entries[1].is_dir && strcmp(m_entries[1].rel_path, "sub/a.txt") == 0 &&
              m_entries[1].size == 12u,
          "manifest file dung");

    const char *share_tsv = "binh\t1\nchi\t5\n";
    fsp_share_entry_t acl_entries[4];
    size_t acl_count = 0;
    CHECK(fsp_client_parse_share_list_tsv(share_tsv, acl_entries, 4, &acl_count) == 0,
          "parse SHARE_LIST TSV");
    CHECK(acl_count == 2, "phai parse dung 2 dong SHARE_LIST");
    CHECK(strcmp(acl_entries[0].username, "binh") == 0 && acl_entries[0].mask == FSP_ACCESS_READ,
          "share entry 0 dung");
    CHECK(strcmp(acl_entries[1].username, "chi") == 0 &&
              acl_entries[1].mask == (FSP_ACCESS_READ | FSP_ACCESS_SHARE),
          "share entry 1 dung");
    return 0;
}

/* ---------------------------------------------------------------------------
 * Layer 2: Component Socketpair Tests (DIR_LIST, FS_RENAME, SEARCH_QUERY)
 * @covers: UC04, UC07, UC12, NFR-A4, NFR-B3
 * ------------------------------------------------------------------------- */
static void *peer_list_rename_search(void *arg) {
    int fd = *(int *)arg;
    fsp_frame_t req;

    /* 1. DIR_LIST */
    if (fsp_recv_frame(fd, &req) == 0) {
        if (strcmp(req.event, FSP_EV_DIR_LIST) == 0) {
            fsp_send_response(fd, req.event, FSP_STATUS_OK, "\"path\":\"/home/an\",\"count\":2",
                              "sub\td\t0\t1700\tan\t0755\t0\nhello.txt\tf\t5\t1701\tan\t0644\t1\n");
        }
        fsp_frame_free(&req);
    }

    /* 2. FS_RENAME */
    if (fsp_recv_frame(fd, &req) == 0) {
        char path[128] = {0}, new_name[128] = {0};
        int ok = (strcmp(req.event, FSP_EV_FS_RENAME) == 0 &&
                  fsp_json_get_str((const char *)req.payload, "path", path, sizeof(path)) == 0 &&
                  fsp_json_get_str((const char *)req.payload, "new_name", new_name,
                                   sizeof(new_name)) == 0 &&
                  strcmp(path, "/home/an/a.txt") == 0 && strcmp(new_name, "b.txt") == 0);
        fsp_send_response(fd, req.event, ok ? FSP_STATUS_OK : FSP_STATUS_BAD_REQUEST, NULL, NULL);
        fsp_frame_free(&req);
    }

    /* 3. SEARCH_QUERY */
    if (fsp_recv_frame(fd, &req) == 0) {
        char kw[64] = {0}, ext[32] = {0};
        int ok = (strcmp(req.event, FSP_EV_SEARCH_QUERY) == 0 &&
                  fsp_json_get_str((const char *)req.payload, "keyword", kw, sizeof(kw)) == 0 &&
                  fsp_json_get_str((const char *)req.payload, "ext", ext, sizeof(ext)) == 0 &&
                  strcmp(kw, "report") == 0 && strcmp(ext, "pdf") == 0);
        if (ok) {
            fsp_send_response(fd, req.event, FSP_STATUS_OK, "\"count\":1",
                              "/home/an/report.pdf\t4096\tan\n");
        } else {
            fsp_send_error(fd, req.event, FSP_STATUS_BAD_REQUEST, "bad search");
        }
        fsp_frame_free(&req);
    }

    return NULL;
}

static int test_tier2_list_rename_search_wire(void) {
    int fds_before = fsp_test_count_open_fds();
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "tao socketpair");

    pthread_t th;
    CHECK(pthread_create(&th, NULL, peer_list_rename_search, &sv[1]) == 0, "tao peer thread");

    fsp_client_t cli;
    fsp_client_init(&cli);
    cli.fd = sv[0];
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-123");

    fsp_dir_entry_t list_out[4];
    size_t list_cnt = 0;
    int st = fsp_client_list(&cli, "/home/an", list_out, 4, &list_cnt);
    CHECK(st == 200 && list_cnt == 2, "fsp_client_list phai tra 200 va 2 muc");
    CHECK(strcmp(list_out[1].name, "hello.txt") == 0 && list_out[1].size == 5u,
          "muc thu 2 cua list dung");

    st = fsp_client_rename(&cli, "/home/an/a.txt", "b.txt");
    CHECK(st == 200, "fsp_client_rename phai tra 200");

    fsp_search_entry_t search_out[4];
    size_t search_cnt = 0;
    st = fsp_client_search(&cli, "report", "pdf", search_out, 4, &search_cnt);
    CHECK(st == 200 && search_cnt == 1, "fsp_client_search phai tra 200 va 1 ket qua");
    CHECK(strcmp(search_out[0].path, "/home/an/report.pdf") == 0 && search_out[0].size == 4096u,
          "ket qua search khop");

    fsp_client_disconnect(&cli);
    pthread_join(th, NULL);
    close(sv[1]);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Layer 2: Multi-chunk 64 KB Upload / Download + Probe 4 (Corrupted CRC32)
 * @covers: UC08, UC09, FR-3.1, FR-3.2, FR-3.4, NFR-A2, NFR-A3, NFR-B1, NFR-D1
 * ------------------------------------------------------------------------- */
typedef struct {
    int fd;
    uint8_t *expected_buf;
    size_t expected_len;
    int corrupt_chunk1;
    int server_ok;
} transfer_peer_arg_t;

static void *peer_upload_server(void *arg) {
    transfer_peer_arg_t *a = (transfer_peer_arg_t *)arg;
    a->server_ok = 0;

    fsp_frame_t req;
    if (fsp_recv_frame(a->fd, &req) != 0)
        return NULL;
    long long req_size = -1;
    if (strcmp(req.event, FSP_EV_FILE_UPLOAD_REQ) != 0 ||
        fsp_json_get_int((const char *)req.payload, "size", &req_size) != 0 ||
        (size_t)req_size != a->expected_len) {
        fsp_frame_free(&req);
        return NULL;
    }
    fsp_frame_free(&req);

    size_t total_chunks = (a->expected_len + FSP_DEFAULT_CHUNK_SIZE - 1u) / FSP_DEFAULT_CHUNK_SIZE;
    char fields[160];
    snprintf(fields, sizeof(fields),
             "\"transfer_id\":\"tx-up-1\",\"chunk_size\":65536,\"total_chunks\":%zu", total_chunks);
    if (fsp_send_response(a->fd, FSP_EV_FILE_UPLOAD_REQ, FSP_STATUS_OK, fields, NULL) != 0)
        return NULL;

    uint8_t *rebuilt = malloc(a->expected_len);
    if (!rebuilt)
        return NULL;
    size_t offset = 0;

    for (size_t i = 0; i < total_chunks; ++i) {
        fsp_frame_t cf;
        if (fsp_recv_frame(a->fd, &cf) != 0) {
            free(rebuilt);
            return NULL;
        }
        if (cf.type != FSP_MSG_FILE_CHUNK || cf.payload_len < FSP_CHUNK_HEADER_SIZE) {
            fsp_frame_free(&cf);
            free(rebuilt);
            return NULL;
        }
        uint64_t idx = be64_read(cf.payload + 64);
        uint32_t csz = be32_read(cf.payload + 80);
        uint32_t ccrc = be32_read(cf.payload + 84);
        const uint8_t *cdata = cf.payload + FSP_CHUNK_HEADER_SIZE;
        if (idx != i || cf.payload_len != FSP_CHUNK_HEADER_SIZE + csz ||
            fsp_crc32(cdata, csz) != ccrc || offset + csz > a->expected_len) {
            fsp_frame_free(&cf);
            free(rebuilt);
            return NULL;
        }
        memcpy(rebuilt + offset, cdata, csz);
        offset += csz;
        fsp_frame_free(&cf);
    }

    fsp_frame_t fin;
    if (fsp_recv_frame(a->fd, &fin) == 0) {
        if (strcmp(fin.event, FSP_EV_FILE_UPLOAD_FINISH) == 0 && offset == a->expected_len &&
            memcmp(rebuilt, a->expected_buf, a->expected_len) == 0) {
            fsp_send_response(a->fd, fin.event, FSP_STATUS_CREATED, NULL, NULL);
            a->server_ok = 1;
        }
        fsp_frame_free(&fin);
    }
    free(rebuilt);
    return NULL;
}

static void *peer_download_server(void *arg) {
    transfer_peer_arg_t *a = (transfer_peer_arg_t *)arg;
    a->server_ok = 0;

    fsp_frame_t req;
    if (fsp_recv_frame(a->fd, &req) != 0)
        return NULL;
    if (strcmp(req.event, FSP_EV_FILE_DOWNLOAD_REQ) != 0) {
        fsp_frame_free(&req);
        return NULL;
    }
    fsp_frame_free(&req);

    size_t total_chunks = (a->expected_len + FSP_DEFAULT_CHUNK_SIZE - 1u) / FSP_DEFAULT_CHUNK_SIZE;
    char fields[160];
    snprintf(fields, sizeof(fields),
             "\"transfer_id\":\"tx-dl-1\",\"size\":%zu,\"total_chunks\":%zu", a->expected_len,
             total_chunks);
    if (fsp_send_response(a->fd, FSP_EV_FILE_DOWNLOAD_REQ, FSP_STATUS_OK, fields, NULL) != 0)
        return NULL;

    uint8_t *frame_buf = malloc(FSP_CHUNK_HEADER_SIZE + FSP_DEFAULT_CHUNK_SIZE);
    if (!frame_buf)
        return NULL;

    for (size_t i = 0; i < total_chunks; ++i) {
        size_t off = i * FSP_DEFAULT_CHUNK_SIZE;
        size_t csz = a->expected_len - off;
        if (csz > FSP_DEFAULT_CHUNK_SIZE)
            csz = FSP_DEFAULT_CHUNK_SIZE;

        memset(frame_buf, 0, FSP_CHUNK_HEADER_SIZE);
        snprintf((char *)frame_buf, FSP_UUID_MAX_LEN, "tx-dl-1");
        be64_write(frame_buf + 64, (uint64_t)i);
        be64_write(frame_buf + 72, (uint64_t)total_chunks);
        be32_write(frame_buf + 80, (uint32_t)csz);
        uint32_t crc = fsp_crc32(a->expected_buf + off, csz);
        be32_write(frame_buf + 84, crc);
        memcpy(frame_buf + FSP_CHUNK_HEADER_SIZE, a->expected_buf + off, csz);

        /* Probe 4: flip 1 bit in chunk 1 payload without updating CRC32 */
        if (a->corrupt_chunk1 && i == 1) {
            frame_buf[FSP_CHUNK_HEADER_SIZE + 17] ^= 0x01u;
        }

        if (fsp_send_frame(a->fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", frame_buf,
                           (uint32_t)(FSP_CHUNK_HEADER_SIZE + csz)) != 0) {
            break;
        }
    }

    free(frame_buf);
    a->server_ok = 1;
    return NULL;
}

typedef struct {
    size_t last_sent;
    size_t last_total;
    int calls;
} prog_state_t;

static void on_progress(size_t done, size_t total, void *ud) {
    prog_state_t *ps = (prog_state_t *)ud;
    ps->last_sent = done;
    ps->last_total = total;
    ps->calls++;
}

static int test_tier2_upload_download_multi_chunk_and_probe4(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_cli_tx_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam cho transfer");

    /* Create 150 KB deterministic payload (3 chunks: 64K + 64K + 22K) */
    const size_t data_len = 150000u;
    uint8_t *orig = malloc(data_len);
    CHECK(orig != NULL, "cap phat buffer 150KB");
    for (size_t i = 0; i < data_len; ++i) {
        orig[i] = (uint8_t)((i * 31u + 7u) & 0xFFu);
    }

    char src_path[256], dst_path[256], bad_path[256];
    snprintf(src_path, sizeof(src_path), "%s/src.bin", tmp_dir);
    snprintf(dst_path, sizeof(dst_path), "%s/dst.bin", tmp_dir);
    snprintf(bad_path, sizeof(bad_path), "%s/bad.bin", tmp_dir);

    FILE *fp = fopen(src_path, "wb");
    CHECK(fp != NULL && fwrite(orig, 1, data_len, fp) == data_len, "ghi file nguon 150KB");
    fclose(fp);

    /* 1. Upload 3 chunks */
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair upload");
    transfer_peer_arg_t up_arg = {sv[1], orig, data_len, 0, 0};
    pthread_t th;
    CHECK(pthread_create(&th, NULL, peer_upload_server, &up_arg) == 0, "peer upload");

    fsp_client_t cli;
    fsp_client_init(&cli);
    cli.fd = sv[0];
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-up");

    prog_state_t ps = {0, 0, 0};
    int st = fsp_client_upload_file(&cli, src_path, "/home/an/src.bin", on_progress, &ps);
    fsp_client_disconnect(&cli);
    pthread_join(th, NULL);
    close(sv[1]);

    CHECK((st == 200 || st == 201) && up_arg.server_ok == 1, "upload 150KB phai thanh cong");
    CHECK(ps.calls >= 3 && ps.last_sent == data_len && ps.last_total == data_len,
          "progress callback phai du 3 chunk");

    /* 2. Download 3 chunks (happy path) */
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair download");
    transfer_peer_arg_t dl_arg = {sv[1], orig, data_len, 0, 0};
    CHECK(pthread_create(&th, NULL, peer_download_server, &dl_arg) == 0, "peer download");

    fsp_client_init(&cli);
    cli.fd = sv[0];
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-dl");

    ps.calls = 0;
    ps.last_sent = 0;
    st = fsp_client_download_file(&cli, "/home/an/src.bin", dst_path, on_progress, &ps);
    fsp_client_disconnect(&cli);
    pthread_join(th, NULL);
    close(sv[1]);

    CHECK(st == 200 && ps.last_sent == data_len, "download 150KB phai tra 200");
    CHECK_NO_PART_FILES(tmp_dir);

    uint8_t *got = malloc(data_len);
    CHECK(got != NULL, "malloc verify");
    fp = fopen(dst_path, "rb");
    CHECK(fp != NULL && fread(got, 1, data_len, fp) == data_len, "doc file da download");
    fclose(fp);
    CHECK(memcmp(orig, got, data_len) == 0, "du lieu download khop tung byte");
    free(got);

    /* 3. Probe 4: Corrupted chunk CRC32 on download -> fail-closed & zero .part */
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair probe4");
    transfer_peer_arg_t bad_arg = {sv[1], orig, data_len, 1, 0};
    CHECK(pthread_create(&th, NULL, peer_download_server, &bad_arg) == 0, "peer probe4");

    fsp_client_init(&cli);
    cli.fd = sv[0];
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-bad");

    st = fsp_client_download_file(&cli, "/home/an/src.bin", bad_path, NULL, NULL);
    fsp_client_disconnect(&cli);
    pthread_join(th, NULL);
    close(sv[1]);

    CHECK(st == -1, "Probe 4: sai CRC32 phai tra -1 fail-closed");
    struct stat st_bad;
    CHECK(stat(bad_path, &st_bad) != 0, "Probe 4: khong duoc tao file dich khi hong CRC32");
    CHECK_NO_PART_FILES(tmp_dir);

    unlink(src_path);
    unlink(dst_path);
    rmdir(tmp_dir);
    free(orig);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Layer 2: Folder Upload (skip symlinks) & Folder Download (skipped count)
 * @covers: UC10, UC11, FR-4.1, FR-4.2, FR-4.3, NFR-A2, NFR-E2
 * ------------------------------------------------------------------------- */
static void *peer_folder_server(void *arg) {
    int fd = *(int *)arg;
    fsp_frame_t req;

    /* 1. FOLDER_UPLOAD_REQ + 1 file upload */
    if (fsp_recv_frame(fd, &req) == 0) {
        int has_dir = (req.payload && strstr((const char *)req.payload, "d\tsub") != NULL);
        int has_file =
            (req.payload && strstr((const char *)req.payload, "f\tsub/a.txt\t5") != NULL);
        int has_link = (req.payload && strstr((const char *)req.payload, "link.txt") != NULL);
        if (strcmp(req.event, FSP_EV_FOLDER_UPLOAD_REQ) == 0 && has_dir && has_file && !has_link) {
            fsp_send_response(fd, req.event, FSP_STATUS_CREATED, "\"dirs\":1", NULL);
        } else {
            fsp_send_error(fd, req.event, FSP_STATUS_BAD_REQUEST, "bad manifest");
        }
        fsp_frame_free(&req);
    }

    /* Receive the 1 file inside folder */
    if (fsp_recv_frame(fd, &req) == 0 && strcmp(req.event, FSP_EV_FILE_UPLOAD_REQ) == 0) {
        fsp_frame_free(&req);
        fsp_send_response(fd, FSP_EV_FILE_UPLOAD_REQ, FSP_STATUS_OK,
                          "\"transfer_id\":\"tx-f1\",\"chunk_size\":65536,\"total_chunks\":1",
                          NULL);
        fsp_frame_t cf, fin;
        if (fsp_recv_frame(fd, &cf) == 0)
            fsp_frame_free(&cf);
        if (fsp_recv_frame(fd, &fin) == 0) {
            fsp_send_response(fd, fin.event, FSP_STATUS_CREATED, NULL, NULL);
            fsp_frame_free(&fin);
        }
    }

    /* 2. FOLDER_DOWNLOAD_REQ + 1 file download */
    if (fsp_recv_frame(fd, &req) == 0 && strcmp(req.event, FSP_EV_FOLDER_DOWNLOAD_REQ) == 0) {
        fsp_send_response(fd, req.event, FSP_STATUS_OK, "\"count\":2,\"skipped\":1",
                          "d\tsub\nf\tsub/hello.txt\t5\n");
        fsp_frame_free(&req);
    }

    if (fsp_recv_frame(fd, &req) == 0 && strcmp(req.event, FSP_EV_FILE_DOWNLOAD_REQ) == 0) {
        fsp_frame_free(&req);
        fsp_send_response(fd, FSP_EV_FILE_DOWNLOAD_REQ, FSP_STATUS_OK,
                          "\"transfer_id\":\"tx-fd1\",\"size\":5,\"total_chunks\":1", NULL);
        uint8_t buf[FSP_CHUNK_HEADER_SIZE + 5];
        memset(buf, 0, sizeof(buf));
        snprintf((char *)buf, FSP_UUID_MAX_LEN, "tx-fd1");
        be64_write(buf + 64, 0);
        be64_write(buf + 72, 1);
        be32_write(buf + 80, 5);
        memcpy(buf + FSP_CHUNK_HEADER_SIZE, "WORLD", 5);
        be32_write(buf + 84, fsp_crc32("WORLD", 5));
        fsp_send_frame(fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", buf, sizeof(buf));
    }

    return NULL;
}

static int test_tier2_folder_upload_and_download(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_cli_dir_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam folder");

    char up_root[256], up_sub[280], up_file[300], up_link[300], dl_root[256], dl_sub[280],
        dl_file[300];
    snprintf(up_root, sizeof(up_root), "%s/up", tmp_dir);
    snprintf(up_sub, sizeof(up_sub), "%s/sub", up_root);
    snprintf(up_file, sizeof(up_file), "%s/a.txt", up_sub);
    snprintf(up_link, sizeof(up_link), "%s/link.txt", up_root);
    snprintf(dl_root, sizeof(dl_root), "%s/dl", tmp_dir);
    snprintf(dl_sub, sizeof(dl_sub), "%s/sub", dl_root);
    snprintf(dl_file, sizeof(dl_file), "%s/hello.txt", dl_sub);

    CHECK(mkdir(up_root, 0755) == 0 && mkdir(up_sub, 0755) == 0, "tao cay thu muc upload");
    FILE *fp = fopen(up_file, "wb");
    CHECK(fp != NULL && fwrite("HELLO", 1, 5, fp) == 5, "ghi file a.txt");
    fclose(fp);
    CHECK(symlink("/etc/passwd", up_link) == 0, "tao symlink de test bo qua");

    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair folder");
    pthread_t th;
    CHECK(pthread_create(&th, NULL, peer_folder_server, &sv[1]) == 0, "peer folder");

    fsp_client_t cli;
    fsp_client_init(&cli);
    cli.fd = sv[0];
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-dir");

    int st = fsp_client_upload_folder(&cli, up_root, "/home/an/up", NULL, NULL);
    CHECK(st == 200 || st == 201, "fsp_client_upload_folder phai thanh cong va bo symlink");

    size_t skipped = 0;
    st = fsp_client_download_folder(&cli, "/home/an/up", dl_root, NULL, NULL, &skipped);
    CHECK(st == 200 && skipped == 1, "fsp_client_download_folder phai tra 200 va skipped=1");

    char content[16] = {0};
    fp = fopen(dl_file, "rb");
    CHECK(fp != NULL && fread(content, 1, 5, fp) == 5 && strcmp(content, "WORLD") == 0,
          "file trong thu muc tai ve khop");
    fclose(fp);

    fsp_client_disconnect(&cli);
    pthread_join(th, NULL);
    close(sv[1]);

    unlink(up_link);
    unlink(up_file);
    rmdir(up_sub);
    rmdir(up_root);
    unlink(dl_file);
    rmdir(dl_sub);
    rmdir(dl_root);
    rmdir(tmp_dir);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Layer 3: Real Loopback Server (M1 + M2) — Auth + PERM_SET/PERM_GET Contract
 * @covers: UC01, UC02, UC03, UC13, FR-1.1, FR-1.2, FR-6.4, NFR-E2
 * ------------------------------------------------------------------------- */
static void *run_real_server(void *arg) {
    fsp_server_run((fsp_server_t *)arg);
    return NULL;
}

static int test_tier3_loopback_auth_and_perm_real_server(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_cli_srv_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam cho server M2");

    char users_path[256], perm_path[256];
    snprintf(users_path, sizeof(users_path), "%s/users.json", tmp_dir);
    snprintf(perm_path, sizeof(perm_path), "%s/permissions.json", tmp_dir);

    CHECK(fsp_user_db_init(users_path) == 0, "khoi tao fsp_user");
    CHECK(fsp_session_init() == 0, "khoi tao fsp_session");
    CHECK(fsp_perm_db_init(perm_path) == 0, "khoi tao fsp_perm");

    dispatcher_reset();
    fsp_auth_register_handlers();

    fsp_server_t *srv = fsp_server_create(0, 16);
    CHECK(srv != NULL, "tao server loopback port 0");
    fsp_server_set_verbose(srv, 0);
    uint16_t port = fsp_server_port(srv);

    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv) == 0, "chay server thread");

    fsp_client_t cli;
    fsp_client_init(&cli);
    CHECK(fsp_client_connect(&cli, "127.0.0.1", port) == 0, "ket noi loopback");
    CHECK(fsp_client_ping(&cli) == 0, "PING/PONG loopback");
    CHECK(fsp_client_register(&cli, "m4user", "pass1234") == FSP_STATUS_CREATED,
          "register m4user -> 201");
    CHECK(fsp_client_login(&cli, "m4user", "pass1234") == FSP_STATUS_OK, "login m4user -> 200");
    CHECK(cli.is_logged_in && cli.token[0] != '\0', "token duoc luu");

    fsp_user_t u;
    CHECK(fsp_user_find_by_name("m4user", &u) == 0, "tim user m4user");
    CHECK(fsp_perm_register("/home/m4user/doc.txt", u.id, FSP_DEFAULT_FILE_PERM,
                            FSP_LEVEL_PRIVATE) == FSP_STATUS_CREATED,
          "dang ky metadata file test");

    /* Catch drift: set_perm must send integer perm_bits (0640 = 416), not string "mode" */
    CHECK(
        fsp_client_set_perm(&cli, "/home/m4user/doc.txt", "0640", "PUBLIC", false) == FSP_STATUS_OK,
        "fsp_client_set_perm -> 200");

    fsp_perm_info_t info;
    memset(&info, 0, sizeof(info));
    CHECK(fsp_client_get_perm(&cli, "/home/m4user/doc.txt", &info) == FSP_STATUS_OK,
          "fsp_client_get_perm -> 200");
    CHECK(info.owner_id == u.id, "owner_id khop");
    CHECK(info.perm_bits == 0640u, "perm_bits phai dung 0640 (bat loi mode vs perm_bits)");
    CHECK(info.sharing_level == FSP_LEVEL_PUBLIC, "sharing_level phai dung PUBLIC");

    CHECK(fsp_client_logout(&cli) == 0, "logout");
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

/* @covers: UC13, FR-6.1, FR-6.3, FR-6.4, FR-6.5, NFR-E2 */
static int test_tier3_perm_share_list_and_probe3(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_cli_perm_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam perm test");

    char users_path[256], perm_path[256];
    snprintf(users_path, sizeof(users_path), "%s/users.json", tmp_dir);
    snprintf(perm_path, sizeof(perm_path), "%s/permissions.json", tmp_dir);

    CHECK(fsp_user_db_init(users_path) == 0, "init user db");
    CHECK(fsp_session_init() == 0, "init session");
    CHECK(fsp_perm_db_init(perm_path) == 0, "init perm db");

    dispatcher_reset();
    fsp_auth_register_handlers();

    fsp_server_t *srv = fsp_server_create(0, 16);
    CHECK(srv != NULL, "create loopback server");
    fsp_server_set_verbose(srv, 0);
    uint16_t port = fsp_server_port(srv);

    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv) == 0, "run server");

    fsp_client_t cli_an, cli_chi;
    fsp_client_init(&cli_an);
    fsp_client_init(&cli_chi);
    CHECK(fsp_client_connect(&cli_an, "127.0.0.1", port) == 0, "connect an");
    CHECK(fsp_client_connect(&cli_chi, "127.0.0.1", port) == 0, "connect chi");

    /* Probe 2: chua dang nhap goi PERM_GET -> 401 */
    fsp_perm_info_t info;
    memset(&info, 0, sizeof(info));
    CHECK(fsp_client_get_perm(&cli_an, "/home/an/doc.txt", &info) == FSP_STATUS_UNAUTHORIZED,
          "PERM_GET khong token phai tra 401");

    CHECK(fsp_client_register(&cli_an, "an_user", "pass1234") == FSP_STATUS_CREATED, "reg an_user");
    uint32_t binh_id = 0;
    CHECK(fsp_user_register("binh", "pass1234", NULL, &binh_id) == FSP_STATUS_CREATED, "reg binh");
    CHECK(fsp_client_register(&cli_chi, "chi", "pass1234") == FSP_STATUS_CREATED, "reg chi");

    CHECK(fsp_client_login(&cli_an, "an_user", "pass1234") == FSP_STATUS_OK, "login an_user");
    CHECK(fsp_client_login(&cli_chi, "chi", "pass1234") == FSP_STATUS_OK, "login chi");

    fsp_user_t u_an, u_chi;
    CHECK(fsp_user_find_by_name("an_user", &u_an) == 0, "find an_user");
    CHECK(fsp_user_find_by_name("chi", &u_chi) == 0, "find chi");

    CHECK(fsp_perm_register("/home/an_user/BaoCao", u_an.id, 0755, FSP_LEVEL_PRIVATE) ==
              FSP_STATUS_CREATED,
          "reg dir BaoCao");
    CHECK(fsp_perm_register("/home/an_user/BaoCao/notes.txt", u_an.id, 0644, FSP_LEVEL_PRIVATE) ==
              FSP_STATUS_CREATED,
          "reg file notes.txt");

    /* Chi khong co quyen -> PERM_GET & PERM_SET -> 403 */
    CHECK(fsp_client_get_perm(&cli_chi, "/home/an_user/BaoCao/notes.txt", &info) ==
              FSP_STATUS_FORBIDDEN,
          "chi PERM_GET PRIVATE -> 403");
    CHECK(fsp_client_grant_perm(&cli_chi, "/home/an_user/BaoCao", "binh", FSP_ACCESS_READ, true) ==
              FSP_STATUS_FORBIDDEN,
          "chi PERM_SET grant -> 403");

    /* PROBE-UC13-03: user khong ton tai -> 404, khong thay doi permissions.json */
    CHECK(fsp_client_grant_perm(&cli_an, "/home/an_user/BaoCao", "ghost_user", FSP_ACCESS_READ,
                                true) == FSP_STATUS_NOT_FOUND,
          "grant ghost_user -> 404");

    /* Dat SHARED + grant binh READ recursive=true */
    CHECK(fsp_client_set_perm(&cli_an, "/home/an_user/BaoCao", "0750", "SHARED", true) ==
              FSP_STATUS_OK,
          "set BaoCao SHARED recursive");
    CHECK(fsp_client_grant_perm(&cli_an, "/home/an_user/BaoCao", "binh", FSP_ACCESS_READ, true) ==
              FSP_STATUS_OK,
          "grant binh READ recursive -> 200");

    memset(&info, 0, sizeof(info));
    CHECK(fsp_client_get_perm(&cli_an, "/home/an_user/BaoCao/notes.txt", &info) == FSP_STATUS_OK,
          "get_perm child notes.txt -> 200");
    CHECK(strcmp(info.owner, "an_user") == 0, "owner username khop 'an_user'");
    CHECK(info.perm_bits == 0750u && info.sharing_level == FSP_LEVEL_SHARED,
          "child ke thua perm_bits & SHARED");
    CHECK(info.share_count == 1 && strcmp(info.share_list[0].username, "binh") == 0 &&
              info.share_list[0].mask == FSP_ACCESS_READ,
          "share_list child co binh:READ");

    CHECK(fsp_can_access(binh_id, "/home/an_user/BaoCao/notes.txt", FSP_ACCESS_READ) == true,
          "binh doc duoc notes.txt");
    CHECK(fsp_can_access(u_chi.id, "/home/an_user/BaoCao/notes.txt", FSP_ACCESS_READ) == false,
          "chi van bi tu choi notes.txt");

    /* Revoke binh recursive=true */
    CHECK(fsp_client_revoke_perm(&cli_an, "/home/an_user/BaoCao", "binh", true) == FSP_STATUS_OK,
          "revoke binh recursive -> 200");
    memset(&info, 0, sizeof(info));
    CHECK(fsp_client_get_perm(&cli_an, "/home/an_user/BaoCao/notes.txt", &info) == FSP_STATUS_OK,
          "get_perm sau revoke -> 200");
    CHECK(info.share_count == 0, "share_list rong sau revoke");
    CHECK(fsp_can_access(binh_id, "/home/an_user/BaoCao/notes.txt", FSP_ACCESS_READ) == false,
          "binh bi tu choi sau revoke");

    fsp_client_logout(&cli_an);
    fsp_client_logout(&cli_chi);
    fsp_client_disconnect(&cli_an);
    fsp_client_disconnect(&cli_chi);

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

    RUN_TEST(test_tier1_chunk_header_and_tsv_parsers, passed);
    RUN_TEST(test_tier2_list_rename_search_wire, passed);
    RUN_TEST(test_tier2_upload_download_multi_chunk_and_probe4, passed);
    RUN_TEST(test_tier2_folder_upload_and_download, passed);
    RUN_TEST(test_tier3_loopback_auth_and_perm_real_server, passed);
    RUN_TEST(test_tier3_perm_share_list_and_probe3, passed);

    printf("\n=== ALL %d CLIENT API TESTS PASSED ===\n", passed);
    return 0;
}
