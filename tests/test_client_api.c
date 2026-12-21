/*
 * ============================================================================
 * Adversarial 4-Layer Tests for Client SDK (M4.0b - fsp_client_api)
 * Covers: UC01-UC13, FR-1.x..FR-6.x, NFR-A1..A4, NFR-B1, NFR-D1, NFR-E2
 * ============================================================================
 */

#include <arpa/inet.h>
#include <errno.h>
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
#include "server/fsp_search.h"
#include "server/fsp_server.h"
#include "server/fsp_session.h"
#include "server/fsp_transfer.h"
#include "server/fsp_user.h"
#include "server/fsp_vfs.h"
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

    /* Slice 3: mode octal sai phai fail-closed (-1), khong am tham doi thanh 0644 */
    CHECK(fsp_client_set_perm(&cli_an, "/home/an_user/BaoCao", "999", "SHARED", false) == -1,
          "invalid octal mode 999 rejected fail-closed");
    CHECK(fsp_client_set_perm(&cli_an, "/home/an_user/BaoCao", "abc", "SHARED", false) == -1,
          "non-octal mode abc rejected fail-closed");
    CHECK(fsp_client_set_perm(&cli_an, "/home/an_user/BaoCao", "01000", "SHARED", false) == -1,
          "out-of-range mode 01000 rejected fail-closed");
    CHECK(fsp_client_set_perm(&cli_an, "/home/an_user/BaoCao", "+0644", "SHARED", false) == -1,
          "signed mode +0644 rejected fail-closed");
    memset(&info, 0, sizeof(info));
    CHECK(fsp_client_get_perm(&cli_an, "/home/an_user/BaoCao", &info) == FSP_STATUS_OK &&
              info.perm_bits == 0750u,
          "invalid client mode calls did not alter server perm_bits 0750");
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

/* ---------------------------------------------------------------------------
 * Layer 3 E2E (M1 + M2 + M3 + M4): SRS §3.4 An-Binh-Chi, 3-level 20-file tree
 * @covers: UC10, UC11, UC12, UC09, UC13, FR-4.1, FR-4.2, FR-4.3, FR-4.4,
 *          FR-5.1, FR-5.2, FR-5.3, FR-5.4, FR-6.1, FR-6.2, NFR-A1, NFR-A3,
 *          NFR-E1, NFR-E2, NFR-G1
 * ------------------------------------------------------------------------- */
static void rm_rf_dir(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0)
        return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(path);
        return;
    }
    DIR *d = opendir(path);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
                continue;
            char child[1024];
            snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
            rm_rf_dir(child);
        }
        closedir(d);
    }
    rmdir(path);
}

static int write_file_bytes(const char *path, const char *data, size_t len) {
    FILE *fp = fopen(path, "wb");
    if (!fp)
        return -1;
    if (len > 0 && fwrite(data, 1, len, fp) != len) {
        fclose(fp);
        return -1;
    }
    return fclose(fp) == 0 ? 0 : -1;
}

static int files_equal(const char *path_a, const char *path_b) {
    FILE *fa = fopen(path_a, "rb");
    FILE *fb = fopen(path_b, "rb");
    if (!fa || !fb) {
        if (fa)
            fclose(fa);
        if (fb)
            fclose(fb);
        return 0;
    }
    uint8_t ba[1024], bb[1024];
    int eq = 1;
    for (;;) {
        size_t na = fread(ba, 1, sizeof(ba), fa);
        size_t nb = fread(bb, 1, sizeof(bb), fb);
        if (na != nb || (na > 0 && memcmp(ba, bb, na) != 0)) {
            eq = 0;
            break;
        }
        if (na == 0)
            break;
    }
    fclose(fa);
    fclose(fb);
    return eq;
}

typedef struct {
    char tmp_dir[64];
    char saved_cwd[1024];
    fsp_server_t *srv;
    pthread_t srv_th;
    int srv_running;
    fsp_client_t cli_an;
    fsp_client_t cli_binh;
    fsp_client_t cli_chi;
} e2e_w1_ctx_t;

static int run_e2e_an_binh_chi_body(e2e_w1_ctx_t *e) {
    CHECK(mkdir("storage", 0755) == 0 && mkdir(FSP_DEFAULT_SERVER_STORAGE, 0755) == 0,
          "tao storage/server_root trong sandbox");
    CHECK(fsp_user_db_init("storage/users.json") == 0, "init users.json");
    CHECK(fsp_session_init() == 0, "init session");
    CHECK(fsp_perm_db_init("storage/permissions.json") == 0, "init permissions.json");

    dispatcher_reset();
    fsp_auth_register_handlers();
    CHECK(fsp_vfs_register_handlers() == 0, "register VFS handlers");
    CHECK(fsp_transfer_register_handlers() == 0, "register Transfer/Folder handlers");
    CHECK(fsp_search_register_handlers() == 0, "register Search handler");

    e->srv = fsp_server_create(0, 16);
    CHECK(e->srv != NULL, "tao server loopback E2E");
    fsp_server_set_verbose(e->srv, 0);
    uint16_t port = fsp_server_port(e->srv);
    CHECK(pthread_create(&e->srv_th, NULL, run_real_server, e->srv) == 0, "start server thread");
    e->srv_running = 1;

    /* Pre-seed admin (id=1) so an/binh/chi are genuine non-admin users (id >= 2) */
    uint32_t admin_id = 0;
    CHECK(fsp_user_register("admin_seed", "pass1234", NULL, &admin_id) == FSP_STATUS_CREATED &&
              admin_id == 1u,
          "seed admin id=1");

    CHECK(fsp_client_connect(&e->cli_an, "127.0.0.1", port) == 0, "connect an");
    CHECK(fsp_client_connect(&e->cli_binh, "127.0.0.1", port) == 0, "connect binh");
    CHECK(fsp_client_connect(&e->cli_chi, "127.0.0.1", port) == 0, "connect chi");

    CHECK(fsp_client_register(&e->cli_an, "an_user", "pass1234") == FSP_STATUS_CREATED,
          "reg an_user");
    CHECK(fsp_client_register(&e->cli_binh, "binh", "pass1234") == FSP_STATUS_CREATED, "reg binh");
    CHECK(fsp_client_register(&e->cli_chi, "chi", "pass1234") == FSP_STATUS_CREATED, "reg chi");

    CHECK(fsp_client_login(&e->cli_an, "an_user", "pass1234") == FSP_STATUS_OK, "login an_user");
    CHECK(fsp_client_login(&e->cli_binh, "binh", "pass1234") == FSP_STATUS_OK, "login binh");
    CHECK(fsp_client_login(&e->cli_chi, "chi", "pass1234") == FSP_STATUS_OK, "login chi");

    /* Build 3-level, 20-file source tree + 1 symlink (must be skipped) + 1 empty folder */
    char src_root[256], src_l1[280], src_l2[300], src_empty[256], dl_binh[256], dl_chi[256];
    snprintf(src_root, sizeof(src_root), "%s/src_baocao", e->tmp_dir);
    snprintf(src_l1, sizeof(src_l1), "%s/level1", src_root);
    snprintf(src_l2, sizeof(src_l2), "%s/level2", src_l1);
    snprintf(src_empty, sizeof(src_empty), "%s/src_empty", e->tmp_dir);
    snprintf(dl_binh, sizeof(dl_binh), "%s/dl_binh", e->tmp_dir);
    snprintf(dl_chi, sizeof(dl_chi), "%s/dl_chi", e->tmp_dir);

    CHECK(mkdir(src_root, 0755) == 0 && mkdir(src_l1, 0755) == 0 && mkdir(src_l2, 0755) == 0 &&
              mkdir(src_empty, 0755) == 0,
          "tao cay 3 cap + thu muc rong");

    const char *rel_files[20] = {"baocao_01.pdf",
                                 "baocao_02.pdf",
                                 "baocao_03.pdf",
                                 "note_01.txt",
                                 "note_02.txt",
                                 "note_03.txt",
                                 "level1/baocao_04.pdf",
                                 "level1/baocao_05.pdf",
                                 "level1/baocao_06.pdf",
                                 "level1/baocao_secret.pdf",
                                 "level1/note_04.txt",
                                 "level1/note_05.txt",
                                 "level1/note_06.txt",
                                 "level1/level2/baocao_07.pdf",
                                 "level1/level2/baocao_08.pdf",
                                 "level1/level2/baocao_09.pdf",
                                 "level1/level2/note_07.txt",
                                 "level1/level2/note_08.txt",
                                 "level1/level2/note_09.txt",
                                 "level1/level2/empty_note.txt"};

    for (size_t i = 0; i < 20; ++i) {
        char fp[512], body[128];
        snprintf(fp, sizeof(fp), "%s/%s", src_root, rel_files[i]);
        if (i == 19) {
            CHECK(write_file_bytes(fp, "", 0) == 0, "ghi file 0-byte");
        } else {
            int n = snprintf(body, sizeof(body), "FSP-E2E-FILE-%zu-%s-CONTENT\n", i, rel_files[i]);
            CHECK(n > 0 && write_file_bytes(fp, body, (size_t)n) == 0, "ghi file fixture");
        }
    }
    char sym_path[512];
    snprintf(sym_path, sizeof(sym_path), "%s/escape_link.pdf", src_root);
    CHECK(symlink("/etc/passwd", sym_path) == 0, "tao symlink de test bo qua");

    /* UC10: An uploads 3-level 20-file folder */
    int st = fsp_client_upload_folder(&e->cli_an, src_root, "/home/an_user/BaoCao", NULL, NULL);
    CHECK(st == FSP_STATUS_CREATED || st == FSP_STATUS_OK, "UC10 upload cay 3 cap 20 file -> 201");

    struct stat st_link;
    CHECK(lstat("storage/server_root/home/an_user/BaoCao/escape_link.pdf", &st_link) != 0,
          "symlink khong duoc upload len server");
    fsp_path_meta_t meta;
    CHECK(fsp_perm_get_meta("/home/an_user/BaoCao/level1/level2/empty_note.txt", &meta) == 0 &&
              meta.sharing_level == FSP_LEVEL_PRIVATE && meta.perm_bits == FSP_DEFAULT_FILE_PERM,
          "file 0-byte trong cay thu muc phai co ban ghi quyen mac dinh PRIVATE 0644");

    /* Edge case: Empty folder upload -> 201, duplicate upload -> 409 */
    CHECK(fsp_client_upload_folder(&e->cli_an, src_empty, "/home/an_user/EmptyDir", NULL, NULL) ==
              FSP_STATUS_CREATED,
          "upload thu muc rong -> 201");
    CHECK(fsp_client_upload_folder(&e->cli_an, src_empty, "/home/an_user/EmptyDir", NULL, NULL) ==
              FSP_STATUS_CONFLICT,
          "upload trung thu muc dich -> 409 Conflict");

    /* UC13: Share /home/an_user/BaoCao recursively to binh, keep 1 inner file as PRIVATE 0666 */
    CHECK(fsp_client_set_perm(&e->cli_an, "/home/an_user/BaoCao", "0750", "SHARED", true) ==
              FSP_STATUS_OK,
          "dat BaoCao SHARED de quy");
    CHECK(fsp_client_grant_perm(&e->cli_an, "/home/an_user/BaoCao", "binh", FSP_ACCESS_READ,
                                true) == FSP_STATUS_OK,
          "cap quyen READ BaoCao cho binh de quy");
    CHECK(fsp_client_set_perm(&e->cli_an, "/home/an_user/BaoCao/level1/baocao_secret.pdf", "0666",
                              "PRIVATE", false) == FSP_STATUS_OK,
          "Probe 3: giu baocao_secret.pdf o PRIVATE voi bit 0666");

    /* UC12: Binh searches "baocao" + ".pdf" -> 9 readable PDFs, owner == "an_user", zero-leak */
    fsp_search_entry_t s_out[32];
    size_t s_count = 0;
    CHECK(fsp_client_search(&e->cli_binh, "baocao", ".pdf", s_out, 32, &s_count) == FSP_STATUS_OK,
          "UC12 binh SEARCH_QUERY .pdf -> 200");
    CHECK(s_count == 9, "binh phai thay dung 9 file PDF (bo qua baocao_secret.pdf)");
    for (size_t i = 0; i < s_count; ++i) {
        CHECK(strstr(s_out[i].path, "baocao_secret.pdf") == NULL,
              "Zero-Leak: file PRIVATE 0666 khong duoc lo trong ket qua tim kiem");
        CHECK(strcmp(s_out[i].owner, "an_user") == 0,
              "Contract UC12/SRS 6.4: cot owner trong SEARCH_QUERY phai la username 'an_user'");
    }

    /* Case-insensitive keyword + ext without leading dot ("pdf") */
    size_t s_count2 = 0;
    CHECK(fsp_client_search(&e->cli_binh, "BAOCAO", "pdf", s_out, 32, &s_count2) == FSP_STATUS_OK &&
              s_count2 == 9,
          "tim kiem khong phan biet hoa thuong & ext='pdf' -> 9 ket qua");

    /* UC12 include UC09: Binh downloads a search result directly */
    const char *prefix = "/home/an_user/BaoCao/";
    size_t prefix_len = strlen(prefix);
    CHECK(strncmp(s_out[0].path, prefix, prefix_len) == 0, "duong dan ket qua nam trong BaoCao");
    char search_dl[256];
    snprintf(search_dl, sizeof(search_dl), "%s/from_search.pdf", e->tmp_dir);
    CHECK(fsp_client_download_file(&e->cli_binh, s_out[0].path, search_dl, NULL, NULL) ==
              FSP_STATUS_OK,
          "UC12 include UC09: tai truc tiep file tu duong dan ket qua tim kiem");
    char orig_search_file[1024];
    int sn = snprintf(orig_search_file, sizeof(orig_search_file), "%s/%s", src_root,
                      s_out[0].path + prefix_len);
    CHECK(sn > 0 && (size_t)sn < sizeof(orig_search_file), "tao duong dan file goc hop le");
    CHECK(files_equal(orig_search_file, search_dl),
          "file tai tu ket qua tim kiem khop 100% tung byte voi ban goc");

    /* UC12 Zero-Leak for Chi: search returns 200 with 0 results */
    size_t chi_count = 99;
    CHECK(fsp_client_search(&e->cli_chi, "baocao", NULL, s_out, 32, &chi_count) == FSP_STATUS_OK &&
              chi_count == 0,
          "SRS 3.4 Zero-Leak: Chi tim 'baocao' phai nhan 0 ket qua");

    /* UC11: Binh downloads /home/an_user/BaoCao -> 200, skipped == 1, 19 files byte-exact */
    size_t skipped = 99;
    CHECK(fsp_client_download_folder(&e->cli_binh, "/home/an_user/BaoCao", dl_binh, NULL, NULL,
                                     &skipped) == FSP_STATUS_OK,
          "UC11 binh download thu muc /home/an_user/BaoCao -> 200");
    CHECK(skipped == 1, "UC11 FR-4.3: skipped phai dung bang 1 (baocao_secret.pdf)");

    char secret_dl[512];
    snprintf(secret_dl, sizeof(secret_dl), "%s/level1/baocao_secret.pdf", dl_binh);
    CHECK(lstat(secret_dl, &st_link) != 0, "file PRIVATE khong duoc tai ve may binh");

    for (size_t i = 0; i < 20; ++i) {
        if (strcmp(rel_files[i], "level1/baocao_secret.pdf") == 0)
            continue;
        char orig_p[512], dl_p[512];
        snprintf(orig_p, sizeof(orig_p), "%s/%s", src_root, rel_files[i]);
        snprintf(dl_p, sizeof(dl_p), "%s/%s", dl_binh, rel_files[i]);
        CHECK(files_equal(orig_p, dl_p), "tat ca 19 file trong thu muc tai ve khop tung byte");
    }
    CHECK_NO_PART_FILES(dl_binh);

    /* UC11 Authorization: Chi download folder -> 403 */
    CHECK(fsp_client_download_folder(&e->cli_chi, "/home/an_user/BaoCao", dl_chi, NULL, NULL,
                                     &skipped) == FSP_STATUS_FORBIDDEN,
          "Chi tai thu muc khong co quyen -> 403");

    /* Probe 2: Logged-out token rejected with 401 on SEARCH_QUERY & FOLDER_DOWNLOAD_REQ */
    char old_chi_tok[65];
    snprintf(old_chi_tok, sizeof(old_chi_tok), "%s", e->cli_chi.token);
    CHECK(fsp_client_logout(&e->cli_chi) == 0, "logout chi");
    snprintf(e->cli_chi.token, sizeof(e->cli_chi.token), "%s", old_chi_tok);
    CHECK(fsp_client_search(&e->cli_chi, "baocao", NULL, s_out, 32, &chi_count) ==
              FSP_STATUS_UNAUTHORIZED,
          "Probe 2: SEARCH_QUERY voi token da logout -> 401");
    CHECK(fsp_client_download_folder(&e->cli_chi, "/home/an_user/BaoCao", dl_chi, NULL, NULL,
                                     &skipped) == FSP_STATUS_UNAUTHORIZED,
          "Probe 2: FOLDER_DOWNLOAD_REQ voi token da logout -> 401");

    CHECK_NO_PART_FILES("storage/server_root/home/an_user/BaoCao");
    return 0;
}

static int test_tier3_e2e_folder_transfer_and_search_an_binh_chi(void) {
    int fds_before = fsp_test_count_open_fds();
    e2e_w1_ctx_t e;
    memset(&e, 0, sizeof(e));
    fsp_client_init(&e.cli_an);
    fsp_client_init(&e.cli_binh);
    fsp_client_init(&e.cli_chi);
    snprintf(e.tmp_dir, sizeof(e.tmp_dir), "/tmp/fsp_e2e_w1_XXXXXX");
    CHECK(mkdtemp(e.tmp_dir) != NULL, "tao thu muc sandbox E2E");
    CHECK(getcwd(e.saved_cwd, sizeof(e.saved_cwd)) != NULL, "luu cwd goc");
    CHECK(chdir(e.tmp_dir) == 0, "chdir vao sandbox E2E");

    int rc = run_e2e_an_binh_chi_body(&e);

    fsp_client_disconnect(&e.cli_an);
    fsp_client_disconnect(&e.cli_binh);
    fsp_client_disconnect(&e.cli_chi);
    if (e.srv) {
        fsp_server_request_stop(e.srv);
        if (e.srv_running)
            pthread_join(e.srv_th, NULL);
        fsp_server_destroy(e.srv);
    }
    dispatcher_reset();
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();
    if (e.saved_cwd[0] != '\0' && chdir(e.saved_cwd) != 0)
        rc = 1;
    rm_rf_dir(e.tmp_dir);
    if (rc != 0)
        return rc;
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* @covers: UC01, UC02, FR-1.1, NFR-E3b */
static int test_tier3_password_128_with_json_escapes(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char saved_cwd[512] = {0};
    char tmp_dir[] = "/tmp/fsp_cli_pw128_XXXXXX";
    fsp_server_t *srv = NULL;
    pthread_t srv_th;
    int srv_running = 0;
    fsp_client_t cli;
    fsp_client_init(&cli);

    if (getcwd(saved_cwd, sizeof(saved_cwd)) == NULL || mkdtemp(tmp_dir) == NULL ||
        chdir(tmp_dir) != 0) {
        rc = 1;
        goto cleanup;
    }
    if (mkdir("storage", 0700) != 0 || mkdir("storage/server_root", 0755) != 0 ||
        fsp_user_db_init("storage/users.json") != 0 || fsp_session_init() != 0 ||
        fsp_perm_db_init("storage/permissions.json") != 0) {
        rc = 1;
        goto cleanup;
    }

    dispatcher_reset();
    fsp_auth_register_handlers();
    srv = fsp_server_create(0, 8);
    if (!srv) {
        rc = 1;
        goto cleanup;
    }
    fsp_server_set_verbose(srv, 0);
    if (pthread_create(&srv_th, NULL, run_real_server, srv) != 0) {
        rc = 1;
        goto cleanup;
    }
    srv_running = 1;

    if (fsp_client_connect(&cli, "127.0.0.1", fsp_server_port(srv)) != 0) {
        rc = 1;
        goto cleanup;
    }

    /* Mật khẩu đúng 128 ký tự có chứa " và \ (sau JSON-escape dài > 200B, vượt xa p_esc[64] cũ) */
    char pw128[129];
    for (int i = 0; i < 126; i += 2) {
        pw128[i] = '"';
        pw128[i + 1] = '\\';
    }
    pw128[126] = 'X';
    pw128[127] = '9';
    pw128[128] = '\0';

    char pw128_bad[129];
    memcpy(pw128_bad, pw128, sizeof(pw128));
    pw128_bad[127] = '8';

    if (fsp_client_register(&cli, "pw128_cli", pw128) != FSP_STATUS_CREATED) {
        fprintf(stderr, "[FAIL] fsp_client_register 128B escaped password\n");
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_login(&cli, "pw128_cli", pw128_bad) != FSP_STATUS_UNAUTHORIZED) {
        fprintf(stderr, "[FAIL] mutated 128th char must return 401\n");
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_login(&cli, "pw128_cli", pw128) != FSP_STATUS_OK || !cli.is_logged_in) {
        fprintf(stderr, "[FAIL] exact 128B escaped password login must return 200\n");
        rc = 1;
        goto cleanup;
    }
    (void)fsp_client_logout(&cli);

cleanup:
    fsp_client_disconnect(&cli);
    if (srv) {
        fsp_server_request_stop(srv);
        if (srv_running)
            pthread_join(srv_th, NULL);
        fsp_server_destroy(srv);
    }
    dispatcher_reset();
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();
    if (saved_cwd[0] != '\0' && chdir(saved_cwd) != 0)
        rc = 1;
    rm_rf_dir(tmp_dir);
    if (rc != 0)
        return rc;
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* @covers: UC04, UC10, UC11, UC12, NFR-G6 */
static int test_tier1_tsv_parser_rejects_oversized_columns(void) {
    char long_name[260], long_owner[70], long_path[520];
    char line[1024];
    size_t count = 0;

    /* 1. DIR_LIST: name >= 256 hoặc owner >= 64 -> phải trả -1 fail-closed */
    memset(long_name, 'a', 256);
    long_name[256] = '\0';
    snprintf(line, sizeof(line), "%s\tf\t10\t1700000000\talice\t0644\t0\n", long_name);
    fsp_dir_entry_t dir_out[2];
    CHECK(fsp_client_parse_dir_list_tsv(line, dir_out, 2, &count) == -1,
          "DIR_LIST rejects 256-char name instead of truncating");

    memset(long_owner, 'u', 64);
    long_owner[64] = '\0';
    snprintf(line, sizeof(line), "ok.txt\tf\t10\t1700000000\t%s\t0644\t0\n", long_owner);
    CHECK(fsp_client_parse_dir_list_tsv(line, dir_out, 2, &count) == -1,
          "DIR_LIST rejects 64-char owner instead of truncating");

    /* Biên hợp lệ: name = 255, owner = 63 -> thành công và giữ nguyên từng byte */
    long_name[255] = '\0';
    long_owner[63] = '\0';
    snprintf(line, sizeof(line), "%s\tf\t10\t1700000000\t%s\t0644\t2\n", long_name, long_owner);
    CHECK(fsp_client_parse_dir_list_tsv(line, dir_out, 2, &count) == 0 && count == 1 &&
              strcmp(dir_out[0].name, long_name) == 0 && strcmp(dir_out[0].owner, long_owner) == 0,
          "DIR_LIST accepts exact 255-char name and 63-char owner");

    /* 2. SEARCH_QUERY: path >= 512 hoặc owner >= 64 -> phải trả -1 */
    memset(long_path, 'p', 512);
    long_path[0] = '/';
    long_path[512] = '\0';
    snprintf(line, sizeof(line), "%s\t42\talice\n", long_path);
    fsp_search_entry_t search_out[2];
    CHECK(fsp_client_parse_search_tsv(line, search_out, 2, &count) == -1,
          "SEARCH_QUERY rejects 512-char path instead of truncating");

    memset(long_owner, 'o', 64);
    long_owner[64] = '\0';
    snprintf(line, sizeof(line), "/home/alice/ok.txt\t42\t%s\n", long_owner);
    CHECK(fsp_client_parse_search_tsv(line, search_out, 2, &count) == -1,
          "SEARCH_QUERY rejects 64-char owner instead of truncating");

    long_path[511] = '\0';
    long_owner[63] = '\0';
    snprintf(line, sizeof(line), "%s\t42\t%s\n", long_path, long_owner);
    CHECK(fsp_client_parse_search_tsv(line, search_out, 2, &count) == 0 && count == 1 &&
              strcmp(search_out[0].path, long_path) == 0 &&
              strcmp(search_out[0].owner, long_owner) == 0,
          "SEARCH_QUERY accepts exact 511-char path and 63-char owner");

    /* 3. MANIFEST: rel_path >= 512 -> phải trả -1 */
    memset(long_path, 'm', 512);
    long_path[512] = '\0';
    snprintf(line, sizeof(line), "f\t%s\t9\n", long_path);
    fsp_manifest_entry_t man_out[2];
    CHECK(fsp_client_parse_manifest_tsv(line, man_out, 2, &count) == -1,
          "MANIFEST rejects 512-char rel_path instead of truncating");

    long_path[511] = '\0';
    snprintf(line, sizeof(line), "f\t%s\t9\n", long_path);
    CHECK(fsp_client_parse_manifest_tsv(line, man_out, 2, &count) == 0 && count == 1 &&
              strcmp(man_out[0].rel_path, long_path) == 0,
          "MANIFEST accepts exact 511-char rel_path");
    return 0;
}

typedef struct {
    int fd;
    int wire_ok;
} trailing_slash_peer_t;

static void *peer_trailing_slash_server(void *arg) {
    trailing_slash_peer_t *p = (trailing_slash_peer_t *)arg;
    int fd = p->fd;
    p->wire_ok = 1;
    fsp_frame_t req;
    char path[512];

    /* 1. FOLDER_UPLOAD_REQ: path phải bỏ dấu '/' cuối */
    if (fsp_recv_frame(fd, &req) != 0 || strcmp(req.event, FSP_EV_FOLDER_UPLOAD_REQ) != 0) {
        p->wire_ok = 0;
        return NULL;
    }
    if (fsp_json_get_str((const char *)req.payload, "path", path, sizeof(path)) != 0 ||
        strcmp(path, "/home/an_user/BaoCao") != 0) {
        p->wire_ok = 0;
    }
    fsp_frame_free(&req);
    fsp_send_response(fd, FSP_EV_FOLDER_UPLOAD_REQ, FSP_STATUS_CREATED, "\"dirs\":1", NULL);

    /* 2. FILE_UPLOAD_REQ: path tuyệt đối KHÔNG chứa "//" */
    if (fsp_recv_frame(fd, &req) != 0 || strcmp(req.event, FSP_EV_FILE_UPLOAD_REQ) != 0) {
        p->wire_ok = 0;
        return NULL;
    }
    if (fsp_json_get_str((const char *)req.payload, "path", path, sizeof(path)) != 0 ||
        strcmp(path, "/home/an_user/BaoCao/sub/item.txt") != 0) {
        p->wire_ok = 0;
    }
    fsp_frame_free(&req);
    fsp_send_response(fd, FSP_EV_FILE_UPLOAD_REQ, FSP_STATUS_OK,
                      "\"transfer_id\":\"tx-ts1\",\"chunk_size\":65536,\"total_chunks\":1", NULL);
    fsp_frame_t cf, fin;
    if (fsp_recv_frame(fd, &cf) == 0)
        fsp_frame_free(&cf);
    if (fsp_recv_frame(fd, &fin) == 0) {
        fsp_send_response(fd, fin.event, FSP_STATUS_CREATED, NULL, NULL);
        fsp_frame_free(&fin);
    }

    /* 3. FOLDER_DOWNLOAD_REQ: path bỏ chuỗi "///"" cuối */
    if (fsp_recv_frame(fd, &req) != 0 || strcmp(req.event, FSP_EV_FOLDER_DOWNLOAD_REQ) != 0) {
        p->wire_ok = 0;
        return NULL;
    }
    if (fsp_json_get_str((const char *)req.payload, "path", path, sizeof(path)) != 0 ||
        strcmp(path, "/home/an_user/BaoCao") != 0) {
        p->wire_ok = 0;
    }
    fsp_frame_free(&req);
    fsp_send_response(fd, FSP_EV_FOLDER_DOWNLOAD_REQ, FSP_STATUS_OK, "\"count\":2,\"skipped\":0",
                      "d\tsub\nf\tsub/item.txt\t4\n");

    /* 4. FILE_DOWNLOAD_REQ: path tuyệt đối KHÔNG chứa "//" */
    if (fsp_recv_frame(fd, &req) != 0 || strcmp(req.event, FSP_EV_FILE_DOWNLOAD_REQ) != 0) {
        p->wire_ok = 0;
        return NULL;
    }
    if (fsp_json_get_str((const char *)req.payload, "path", path, sizeof(path)) != 0 ||
        strcmp(path, "/home/an_user/BaoCao/sub/item.txt") != 0) {
        p->wire_ok = 0;
    }
    fsp_frame_free(&req);
    fsp_send_response(fd, FSP_EV_FILE_DOWNLOAD_REQ, FSP_STATUS_OK,
                      "\"transfer_id\":\"tx-ts2\",\"size\":4,\"total_chunks\":1", NULL);
    uint8_t buf[FSP_CHUNK_HEADER_SIZE + 4];
    memset(buf, 0, sizeof(buf));
    snprintf((char *)buf, FSP_UUID_MAX_LEN, "tx-ts2");
    be64_write(buf + 64, 0);
    be64_write(buf + 72, 1);
    be32_write(buf + 80, 4);
    memcpy(buf + FSP_CHUNK_HEADER_SIZE, "DATA", 4);
    be32_write(buf + 84, fsp_crc32("DATA", 4));
    fsp_send_frame(fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", buf, sizeof(buf));
    return NULL;
}

/* @covers: UC10, UC11, FR-3.5, NFR-G6 */
static int test_tier2_folder_trailing_slash_wire_and_e2e(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char saved_cwd[512] = {0};
    char tmp_dir[] = "/tmp/fsp_cli_tslash_XXXXXX";
    int sv[2] = {-1, -1};
    pthread_t peer_th;
    int peer_running = 0;
    fsp_server_t *srv = NULL;
    pthread_t srv_th;
    int srv_running = 0;
    fsp_client_t cli;
    fsp_client_init(&cli);

    if (getcwd(saved_cwd, sizeof(saved_cwd)) == NULL || mkdtemp(tmp_dir) == NULL) {
        rc = 1;
        goto cleanup;
    }

    char up_dir[1024], up_sub[1024], up_file[1024], up_dir_slash[1024];
    char dl_dir[1024], dl_dir_slash[1024], dl_file[1024];
    snprintf(up_dir, sizeof(up_dir), "%s/up", tmp_dir);
    snprintf(up_sub, sizeof(up_sub), "%s/up/sub", tmp_dir);
    snprintf(up_file, sizeof(up_file), "%s/up/sub/item.txt", tmp_dir);
    snprintf(up_dir_slash, sizeof(up_dir_slash), "%s/up/", tmp_dir);
    snprintf(dl_dir, sizeof(dl_dir), "%s/dl", tmp_dir);
    snprintf(dl_dir_slash, sizeof(dl_dir_slash), "%s/dl///", tmp_dir);
    snprintf(dl_file, sizeof(dl_file), "%s/dl/sub/item.txt", tmp_dir);

    if (mkdir(up_dir, 0755) != 0 || mkdir(up_sub, 0755) != 0) {
        rc = 1;
        goto cleanup;
    }
    FILE *fp = fopen(up_file, "wb");
    if (!fp || fwrite("DATA", 1, 4, fp) != 4 || fclose(fp) != 0) {
        rc = 1;
        goto cleanup;
    }

    /* Phần A: Kiểm tra trực tiếp chuỗi đường dẫn trên dây (zero "//") */
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        rc = 1;
        goto cleanup;
    }
    trailing_slash_peer_t peer = {sv[1], 0};
    if (pthread_create(&peer_th, NULL, peer_trailing_slash_server, &peer) != 0) {
        rc = 1;
        goto cleanup;
    }
    peer_running = 1;

    cli.fd = sv[0];
    sv[0] = -1;
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-ts");

    int st = fsp_client_upload_folder(&cli, up_dir_slash, "/home/an_user/BaoCao/", NULL, NULL);
    size_t skipped = 99;
    int dst = fsp_client_download_folder(&cli, "/home/an_user/BaoCao///", dl_dir_slash, NULL, NULL,
                                         &skipped);
    fsp_client_disconnect(&cli);
    pthread_join(peer_th, NULL);
    peer_running = 0;
    close(sv[1]);
    sv[1] = -1;

    if ((st != 200 && st != 201) || dst != 200 || skipped != 0 || !peer.wire_ok) {
        fprintf(stderr,
                "[FAIL] trailing slash wire paths normalized cleanly (st=%d dst=%d wire_ok=%d)\n",
                st, dst, peer.wire_ok);
        rc = 1;
        goto cleanup;
    }

    /* Phần B: Round-trip thật trên loopback server M1+M2+M3 với dấu '/' cuối */
    if (chdir(tmp_dir) != 0 || mkdir("storage", 0700) != 0 ||
        mkdir("storage/server_root", 0755) != 0 || fsp_user_db_init("storage/users.json") != 0 ||
        fsp_session_init() != 0 || fsp_perm_db_init("storage/permissions.json") != 0) {
        rc = 1;
        goto cleanup;
    }
    dispatcher_reset();
    fsp_auth_register_handlers();
    if (fsp_vfs_register_handlers() != 0 || fsp_transfer_register_handlers() != 0) {
        rc = 1;
        goto cleanup;
    }
    srv = fsp_server_create(0, 8);
    if (!srv) {
        rc = 1;
        goto cleanup;
    }
    fsp_server_set_verbose(srv, 0);
    if (pthread_create(&srv_th, NULL, run_real_server, srv) != 0) {
        rc = 1;
        goto cleanup;
    }
    srv_running = 1;

    fsp_client_init(&cli);
    if (fsp_client_connect(&cli, "127.0.0.1", fsp_server_port(srv)) != 0 ||
        fsp_client_register(&cli, "an_user", "secret123") != FSP_STATUS_CREATED ||
        fsp_client_login(&cli, "an_user", "secret123") != FSP_STATUS_OK) {
        rc = 1;
        goto cleanup;
    }

    char dl2_dir_slash[1024], dl2_file[1024];
    snprintf(dl2_dir_slash, sizeof(dl2_dir_slash), "%s/dl_e2e/", tmp_dir);
    snprintf(dl2_file, sizeof(dl2_file), "%s/dl_e2e/sub/item.txt", tmp_dir);
    st = fsp_client_upload_folder(&cli, up_dir_slash, "/home/an_user/BaoCao/", NULL, NULL);
    dst = fsp_client_download_folder(&cli, "/home/an_user/BaoCao///", dl2_dir_slash, NULL, NULL,
                                     &skipped);
    if ((st != 200 && st != 201) || dst != 200 || skipped != 0) {
        fprintf(stderr, "[FAIL] E2E trailing slash folder roundtrip failed (st=%d dst=%d)\n", st,
                dst);
        rc = 1;
        goto cleanup;
    }
    char verify[16] = {0};
    fp = fopen(dl2_file, "rb");
    if (!fp || fread(verify, 1, 4, fp) != 4 || fclose(fp) != 0 || strcmp(verify, "DATA") != 0) {
        fprintf(stderr, "[FAIL] E2E downloaded content mismatch\n");
        rc = 1;
        goto cleanup;
    }
    (void)fsp_client_logout(&cli);

cleanup:
    fsp_client_disconnect(&cli);
    if (peer_running)
        pthread_join(peer_th, NULL);
    if (sv[0] >= 0)
        close(sv[0]);
    if (sv[1] >= 0)
        close(sv[1]);
    if (srv) {
        fsp_server_request_stop(srv);
        if (srv_running)
            pthread_join(srv_th, NULL);
        fsp_server_destroy(srv);
    }
    dispatcher_reset();
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();
    if (saved_cwd[0] != '\0' && chdir(saved_cwd) != 0)
        rc = 1;
    rm_rf_dir(tmp_dir);
    if (rc != 0)
        return rc;
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* @covers: UC12, FR-4.1, NFR-B2, NFR-G6 */
static int test_tier3_search_100_long_paths_and_32_char_owner(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char saved_cwd[512] = {0};
    char tmp_dir[] = "/tmp/fsp_cli_srch100_XXXXXX";
    fsp_server_t *srv = NULL;
    pthread_t srv_th;
    int srv_running = 0;
    fsp_client_t cli;
    fsp_client_init(&cli);
    fsp_search_entry_t *results = NULL;

    if (getcwd(saved_cwd, sizeof(saved_cwd)) == NULL || mkdtemp(tmp_dir) == NULL ||
        chdir(tmp_dir) != 0) {
        rc = 1;
        goto cleanup;
    }
    if (mkdir("storage", 0700) != 0 || mkdir("storage/server_root", 0755) != 0 ||
        fsp_user_db_init("storage/users.json") != 0 || fsp_session_init() != 0 ||
        fsp_perm_db_init("storage/permissions.json") != 0) {
        rc = 1;
        goto cleanup;
    }

    /* Tạo user có đúng 32 ký tự (biên tối đa FR-1.1) */
    const char *owner32 = "owner_with_exactly_32_characters";
    uint32_t owner_id = 0;
    char home_path[FSP_PATH_MAX];
    if (strlen(owner32) != 32u ||
        fsp_user_register(owner32, "secret123", NULL, &owner_id) != (int)FSP_STATUS_CREATED ||
        fsp_vfs_prepare_home(owner_id, home_path) != FSP_STATUS_OK) {
        rc = 1;
        goto cleanup;
    }

    /* Tạo cây thư mục sâu để mỗi đường dẫn ảo ~490B (< 512B) cho 105 tệp khớp */
    char vdir[FSP_PATH_MAX];
    char ddir[1024];
    snprintf(vdir, sizeof(vdir), "%s", home_path);
    snprintf(ddir, sizeof(ddir), "storage/server_root%s", home_path);
    char seg[81];
    memset(seg, 'd', 80);
    seg[80] = '\0';
    for (int depth = 0; depth < 5; ++depth) {
        size_t vl = strlen(vdir);
        size_t dl = strlen(ddir);
        snprintf(vdir + vl, sizeof(vdir) - vl, "/%s", seg);
        snprintf(ddir + dl, sizeof(ddir) - dl, "/%s", seg);
        if (mkdir(ddir, 0755) != 0 || fsp_perm_register(vdir, owner_id, FSP_DEFAULT_DIR_PERM,
                                                        FSP_LEVEL_PRIVATE) != FSP_STATUS_CREATED) {
            rc = 1;
            goto cleanup;
        }
    }

    /* Tổng độ dài vdir ~ 38 + 5*81 = 443B; thêm tên file 47B -> ~491B mỗi kết quả */
    for (int i = 0; i < 105; ++i) {
        char vfile[640], dfile[1280];
        int vn = snprintf(vfile, sizeof(vfile), "%s/report_long_boundary_name_%03d_match_item.txt",
                          vdir, i);
        int dn = snprintf(dfile, sizeof(dfile), "%s/report_long_boundary_name_%03d_match_item.txt",
                          ddir, i);
        if (vn < 0 || vn >= FSP_PATH_MAX || dn < 0 || (size_t)dn >= sizeof(dfile)) {
            rc = 1;
            goto cleanup;
        }
        FILE *fp = fopen(dfile, "wb");
        if (!fp || fwrite("OK", 1, 2, fp) != 2 || fclose(fp) != 0 ||
            fsp_perm_register(vfile, owner_id, FSP_DEFAULT_FILE_PERM, FSP_LEVEL_PRIVATE) !=
                FSP_STATUS_CREATED) {
            rc = 1;
            goto cleanup;
        }
    }

    dispatcher_reset();
    fsp_auth_register_handlers();
    if (fsp_vfs_register_handlers() != 0 || fsp_transfer_register_handlers() != 0 ||
        fsp_search_register_handlers() != 0) {
        rc = 1;
        goto cleanup;
    }
    srv = fsp_server_create(0, 8);
    if (!srv) {
        rc = 1;
        goto cleanup;
    }
    fsp_server_set_verbose(srv, 0);
    if (pthread_create(&srv_th, NULL, run_real_server, srv) != 0) {
        rc = 1;
        goto cleanup;
    }
    srv_running = 1;

    if (fsp_client_connect(&cli, "127.0.0.1", fsp_server_port(srv)) != 0 ||
        fsp_client_login(&cli, owner32, "secret123") != FSP_STATUS_OK) {
        rc = 1;
        goto cleanup;
    }

    results = (fsp_search_entry_t *)calloc(100, sizeof(*results));
    if (!results) {
        rc = 1;
        goto cleanup;
    }
    size_t count = 0;
    int st = fsp_client_search(&cli, "match_item", "txt", results, 100, &count);
    if (st != FSP_STATUS_OK || count != 100u) {
        fprintf(stderr, "[FAIL] SEARCH_QUERY 100 near-500B results expected 200/100 (got %d/%zu)\n",
                st, count);
        rc = 1;
        goto cleanup;
    }
    for (size_t i = 0; i < count; ++i) {
        if (strlen(results[i].path) < 485u || strcmp(results[i].owner, owner32) != 0 ||
            results[i].size != 2u) {
            fprintf(stderr, "[FAIL] search entry #%zu corrupted or truncated\n", i);
            rc = 1;
            goto cleanup;
        }
    }

    /* Tải trực tiếp kết quả đầu tiên với đường dẫn ~490B để xác nhận tính nhất quán */
    char dl_path[1024];
    snprintf(dl_path, sizeof(dl_path), "%s/downloaded_long.txt", tmp_dir);
    if (fsp_client_download_file(&cli, results[0].path, dl_path, NULL, NULL) != FSP_STATUS_OK) {
        fprintf(stderr, "[FAIL] download near-500B search result failed\n");
        rc = 1;
        goto cleanup;
    }
    (void)fsp_client_logout(&cli);

cleanup:
    free(results);
    fsp_client_disconnect(&cli);
    if (srv) {
        fsp_server_request_stop(srv);
        if (srv_running)
            pthread_join(srv_th, NULL);
        fsp_server_destroy(srv);
    }
    dispatcher_reset();
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();
    if (saved_cwd[0] != '\0' && chdir(saved_cwd) != 0)
        rc = 1;
    rm_rf_dir(tmp_dir);
    if (rc != 0)
        return rc;
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Slice M4-1 (RT-M4-01): Download to unwritable dir must NOT desync TCP stream
 * @covers: UC09, FR-3.2, NFR-A3, NFR-D1
 * ------------------------------------------------------------------------- */
static int test_m4_slice1_download_unwritable_dir_no_desync(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char saved_cwd[512] = {0};
    char tmp_dir[] = "/tmp/fsp_m4s1_dl_XXXXXX";
    fsp_server_t *srv = NULL;
    pthread_t srv_th;
    int srv_running = 0;
    fsp_client_t cli;
    fsp_client_init(&cli);
    uint8_t *buf = NULL;

    if (getcwd(saved_cwd, sizeof(saved_cwd)) == NULL || mkdtemp(tmp_dir) == NULL ||
        chdir(tmp_dir) != 0) {
        rc = 1;
        goto cleanup;
    }
    if (mkdir("storage", 0700) != 0 || mkdir("storage/server_root", 0755) != 0 ||
        mkdir("dl_ok", 0755) != 0 || fsp_user_db_init("storage/users.json") != 0 ||
        fsp_session_init() != 0 || fsp_perm_db_init("storage/permissions.json") != 0) {
        rc = 1;
        goto cleanup;
    }

    dispatcher_reset();
    fsp_auth_register_handlers();
    if (fsp_vfs_register_handlers() != 0 || fsp_transfer_register_handlers() != 0) {
        rc = 1;
        goto cleanup;
    }
    srv = fsp_server_create(0, 8);
    if (!srv) {
        rc = 1;
        goto cleanup;
    }
    fsp_server_set_verbose(srv, 0);
    if (pthread_create(&srv_th, NULL, run_real_server, srv) != 0) {
        rc = 1;
        goto cleanup;
    }
    srv_running = 1;

    if (fsp_client_connect(&cli, "127.0.0.1", fsp_server_port(srv)) != 0 ||
        fsp_client_register(&cli, "an_dl", "pass1234") != FSP_STATUS_CREATED ||
        fsp_client_login(&cli, "an_dl", "pass1234") != FSP_STATUS_OK) {
        rc = 1;
        goto cleanup;
    }

    /* Upload 70 KB (2 chunks) so server streams real FILE_CHUNK frames on download */
    const size_t data_len = 70000u;
    buf = malloc(data_len);
    if (!buf) {
        rc = 1;
        goto cleanup;
    }
    for (size_t i = 0; i < data_len; ++i)
        buf[i] = (uint8_t)((i * 31u + 7u) & 0xFFu);

    char src_path[512];
    snprintf(src_path, sizeof(src_path), "%s/src.bin", tmp_dir);
    FILE *fp = fopen(src_path, "wb");
    if (!fp || fwrite(buf, 1, data_len, fp) != data_len || fclose(fp) != 0) {
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_upload_file(&cli, src_path, "/home/an_dl/stream.bin", NULL, NULL) !=
        FSP_STATUS_CREATED) {
        fprintf(stderr, "[FAIL] upload stream.bin failed\n");
        rc = 1;
        goto cleanup;
    }

    /* 1. Download into non-existent local dir -> fail fast (-1), ZERO TCP stream desync */
    char bad_local[512];
    snprintf(bad_local, sizeof(bad_local), "%s/no_such_dir/out.bin", tmp_dir);
    int st = fsp_client_download_file(&cli, "/home/an_dl/stream.bin", bad_local, NULL, NULL);
    if (st != -1 || !cli.is_connected) {
        fprintf(stderr,
                "[FAIL] unwritable local path must return -1 and keep socket synced "
                "(st=%d, connected=%d)\n",
                st, (int)cli.is_connected);
        rc = 1;
        goto cleanup;
    }

    char cwd[FSP_PATH_MAX] = {0};
    int pwd_st = fsp_client_pwd(&cli, cwd, sizeof(cwd));
    if (pwd_st != FSP_STATUS_OK || strcmp(cwd, "/home/an_dl") != 0) {
        fprintf(stderr, "[FAIL] TCP desync after failed local fopen (pwd_st=%d, cwd='%s')\n",
                pwd_st, cwd);
        rc = 1;
        goto cleanup;
    }

    /* 2. Download non-existent remote file into writable dir -> 404 + zero .part left behind */
    char ok_dl_dir[512], miss_local[512];
    snprintf(ok_dl_dir, sizeof(ok_dl_dir), "%s/dl_ok", tmp_dir);
    snprintf(miss_local, sizeof(miss_local), "%s/dl_ok/missing.bin", tmp_dir);
    st = fsp_client_download_file(&cli, "/home/an_dl/does_not_exist.bin", miss_local, NULL, NULL);
    if (st != FSP_STATUS_NOT_FOUND) {
        fprintf(stderr, "[FAIL] expected 404 for missing remote file, got %d\n", st);
        rc = 1;
        goto cleanup;
    }
    if (fsp_test_has_part_files(ok_dl_dir)) {
        fprintf(stderr, "[FAIL] orphan .part left behind after 404 download\n");
        rc = 1;
        goto cleanup;
    }
    pwd_st = fsp_client_pwd(&cli, cwd, sizeof(cwd));
    if (pwd_st != FSP_STATUS_OK || strcmp(cwd, "/home/an_dl") != 0) {
        fprintf(stderr, "[FAIL] socket broken after 404 download (pwd_st=%d)\n", pwd_st);
        rc = 1;
        goto cleanup;
    }

    (void)fsp_client_logout(&cli);

cleanup:
    free(buf);
    fsp_client_disconnect(&cli);
    if (srv) {
        fsp_server_request_stop(srv);
        if (srv_running)
            pthread_join(srv_th, NULL);
        fsp_server_destroy(srv);
    }
    dispatcher_reset();
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();
    if (saved_cwd[0] != '\0' && chdir(saved_cwd) != 0)
        rc = 1;
    rm_rf_dir(tmp_dir);
    if (rc != 0)
        return rc;
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Slice M4-1 (RT-M4-02): Oversized JSON payloads fail closed & 64-hex token
 * @covers: UC02, UC05, UC06, UC07, UC08, UC09, UC12, UC13, NFR-E4
 * ------------------------------------------------------------------------- */
static void *peer_login_tok64(void *arg) {
    int fd = *(int *)arg;
    fsp_frame_t req;
    if (fsp_recv_frame(fd, &req) == 0) {
        fsp_send_response(
            fd, req.event, FSP_STATUS_OK,
            "\"token\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\","
            "\"home\":\"/home/tokuser\"",
            NULL);
        fsp_frame_free(&req);
    }
    return NULL;
}

static int assert_no_wire_bytes(int peer_fd) {
    uint8_t b = 0;
    ssize_t n = recv(peer_fd, &b, 1, MSG_DONTWAIT);
    return (n == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)) ? 0 : -1;
}

static int test_m4_slice1_oversized_path_fail_closed_and_tok64(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_m4s1_ovf_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "mkdtemp for overflow test");

    char local_src[512], local_dst[512];
    snprintf(local_src, sizeof(local_src), "%s/small.txt", tmp_dir);
    snprintf(local_dst, sizeof(local_dst), "%s/dl.txt", tmp_dir);
    FILE *fp = fopen(local_src, "wb");
    CHECK(fp != NULL && fwrite("abc", 1, 3, fp) == 3 && fclose(fp) == 0, "create small.txt");

    /* Construct a 320-quote path whose JSON-escaped length is 640+ bytes */
    char long_path[400];
    snprintf(long_path, sizeof(long_path), "/home/an/");
    size_t base = strlen(long_path);
    memset(long_path + base, '"', 320u);
    long_path[base + 320u] = '\0';

    char long_tok[200];
    memset(long_tok, '"', 160u);
    long_tok[160u] = '\0';

    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair overflow");

    fsp_client_t cli;
    fsp_client_init(&cli);
    cli.fd = sv[0];
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-ovf");

    fsp_dir_entry_t dir_out[4];
    fsp_search_entry_t srch_out[4];
    fsp_perm_info_t pinfo;
    size_t cnt = 0;

    CHECK(fsp_client_list(&cli, long_path, dir_out, 4, &cnt) == -1, "list oversized path -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "list oversized sent 0 bytes");
    CHECK(fsp_client_cd(&cli, long_path) == -1, "cd oversized path -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "cd oversized sent 0 bytes");
    CHECK(fsp_client_mkdir(&cli, long_path) == -1, "mkdir oversized path -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "mkdir oversized sent 0 bytes");
    CHECK(fsp_client_delete(&cli, long_path) == -1, "delete oversized path -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "delete oversized sent 0 bytes");
    CHECK(fsp_client_rename(&cli, long_path, "b.txt") == -1, "rename oversized path -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "rename oversized path sent 0 bytes");
    CHECK(fsp_client_rename(&cli, "/home/an/a.txt", long_tok) == -1,
          "rename oversized new_name -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "rename oversized new_name sent 0 bytes");
    CHECK(fsp_client_upload_file(&cli, local_src, long_path, NULL, NULL) == -1,
          "upload oversized remote path -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "upload oversized sent 0 bytes");
    CHECK(fsp_client_download_file(&cli, long_path, local_dst, NULL, NULL) == -1,
          "download oversized remote path -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "download oversized sent 0 bytes");
    CHECK_NO_PART_FILES(tmp_dir);
    CHECK(fsp_client_search(&cli, long_tok, "txt", srch_out, 4, &cnt) == -1,
          "search oversized keyword -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "search oversized kw sent 0 bytes");
    CHECK(fsp_client_search(&cli, "rep", long_tok, srch_out, 4, &cnt) == -1,
          "search oversized ext -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "search oversized ext sent 0 bytes");
    CHECK(fsp_client_get_perm(&cli, long_path, &pinfo) == -1, "get_perm oversized path -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "get_perm oversized sent 0 bytes");
    CHECK(fsp_client_set_perm(&cli, long_path, "0644", "PRIVATE", false) == -1,
          "set_perm oversized path -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "set_perm oversized sent 0 bytes");
    CHECK(fsp_client_grant_perm(&cli, long_path, "binh", FSP_ACCESS_READ, false) == -1,
          "grant_perm oversized path -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "grant_perm oversized path sent 0 bytes");
    CHECK(fsp_client_grant_perm(&cli, "/home/an/a.txt", long_tok, FSP_ACCESS_READ, false) == -1,
          "grant_perm oversized user -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "grant_perm oversized user sent 0 bytes");
    CHECK(fsp_client_revoke_perm(&cli, long_path, "binh", false) == -1,
          "revoke_perm oversized path -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "revoke_perm oversized path sent 0 bytes");
    CHECK(fsp_client_revoke_perm(&cli, "/home/an/a.txt", long_tok, false) == -1,
          "revoke_perm oversized user -> -1");
    CHECK(assert_no_wire_bytes(sv[1]) == 0, "revoke_perm oversized user sent 0 bytes");

    fsp_client_disconnect(&cli);
    close(sv[1]);

    /* 64-hex token must NOT be truncated to 63 chars in fsp_client_login() */
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair tok64");
    pthread_t th;
    CHECK(pthread_create(&th, NULL, peer_login_tok64, &sv[1]) == 0, "peer tok64");

    fsp_client_init(&cli);
    cli.fd = sv[0];
    cli.is_connected = true;
    CHECK(fsp_client_login(&cli, "tokuser", "pass1234") == FSP_STATUS_OK, "login tok64 -> 200");
    CHECK(strlen(cli.token) == 64u &&
              strcmp(cli.token,
                     "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef") == 0,
          "64-char hex token preserved without truncation");

    fsp_client_disconnect(&cli);
    pthread_join(th, NULL);
    close(sv[1]);

    unlink(local_src);
    rmdir(tmp_dir);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Slice M4-1 (RT-M4-06a): fsp_client_logout must fail-closed & disconnect on I/O error
 * @covers: UC03, FR-1.3, NFR-D1
 * ------------------------------------------------------------------------- */
static int test_m4_slice1_logout_broken_socket_disconnects(void) {
    int fds_before = fsp_test_count_open_fds();
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair logout broken");
    close(sv[1]); /* Peer abruptly closed */

    fsp_client_t cli;
    fsp_client_init(&cli);
    cli.fd = sv[0];
    cli.is_connected = true;
    cli.is_logged_in = true;
    snprintf(cli.token, sizeof(cli.token), "tok-broken-sock");

    int rc = fsp_client_logout(&cli);
    CHECK(rc == -1, "logout on broken socket must return -1");
    CHECK(!cli.is_connected && cli.fd == -1,
          "logout on broken socket must disconnect and close fd");
    CHECK(!cli.is_logged_in && cli.token[0] == '\0',
          "logout on broken socket must clear local session token");

    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Probe 5 / E1: fsp_client_download_folder rejects malicious manifest paths
 * @covers: UC11, FR-4.2, NFR-E1
 * ------------------------------------------------------------------------- */
typedef struct {
    int fd;
    const char *manifest_tsv;
    int manifest_count;
    int file_reqs_seen;
} malicious_manifest_peer_t;

static void *peer_malicious_manifest_server(void *arg) {
    malicious_manifest_peer_t *p = (malicious_manifest_peer_t *)arg;
    p->file_reqs_seen = 0;

    fsp_frame_t req;
    if (fsp_recv_frame(p->fd, &req) != 0)
        return NULL;
    if (strcmp(req.event, FSP_EV_FOLDER_DOWNLOAD_REQ) == 0) {
        char fields[64];
        snprintf(fields, sizeof(fields), "\"count\":%d,\"skipped\":0", p->manifest_count);
        fsp_send_response(p->fd, req.event, FSP_STATUS_OK, fields, p->manifest_tsv);
    }
    fsp_frame_free(&req);

    /* If client erroneously proceeds to download any file, count it and reply 403 */
    while (fsp_recv_frame(p->fd, &req) == 0) {
        if (strcmp(req.event, FSP_EV_FILE_DOWNLOAD_REQ) == 0) {
            p->file_reqs_seen++;
            fsp_send_error(p->fd, req.event, FSP_STATUS_FORBIDDEN, "blocked");
        }
        fsp_frame_free(&req);
    }
    return NULL;
}

static int run_malicious_manifest_case(const char *tmp_dir, const char *case_name,
                                       const char *manifest_tsv, int manifest_count,
                                       const char *outside_check_path) {
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair malicious manifest");

    malicious_manifest_peer_t peer = {sv[1], manifest_tsv, manifest_count, 0};
    pthread_t th;
    CHECK(pthread_create(&th, NULL, peer_malicious_manifest_server, &peer) == 0,
          "create malicious manifest peer");

    fsp_client_t cli;
    fsp_client_init(&cli);
    cli.fd = sv[0];
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-mal");

    char dl_root[512];
    snprintf(dl_root, sizeof(dl_root), "%s/dl_%s", tmp_dir, case_name);

    size_t skipped = 99;
    int st = fsp_client_download_folder(&cli, "/home/an/bad", dl_root, NULL, NULL, &skipped);
    fsp_client_disconnect(&cli);
    pthread_join(th, NULL);
    close(sv[1]);

    if (st != -1) {
        fprintf(stderr, "[FAIL] Probe 5 (%s): expected -1, got %d\n", case_name, st);
        return 1;
    }
    if (peer.file_reqs_seen != 0) {
        fprintf(stderr, "[FAIL] Probe 5 (%s): client sent %d FILE_DOWNLOAD_REQ on bad manifest\n",
                case_name, peer.file_reqs_seen);
        return 1;
    }
    struct stat st_out;
    if (outside_check_path && lstat(outside_check_path, &st_out) == 0) {
        fprintf(stderr, "[FAIL] Probe 5 (%s): escaped file/dir created at %s\n", case_name,
                outside_check_path);
        return 1;
    }
    if (lstat(dl_root, &st_out) == 0) {
        fprintf(stderr,
                "[FAIL] Probe 5 (%s): local target dir %s created before manifest validation\n",
                case_name, dl_root);
        return 1;
    }
    return 0;
}

/* @covers: UC11, FR-4.2, NFR-E1 */
static int test_m4_probe5_download_folder_rejects_malicious_manifest(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char tmp_dir[] = "/tmp/fsp_m4p5_dl_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "mkdtemp for Probe 5 manifest test");

    char escape_file[512], escape_dir[512];
    snprintf(escape_file, sizeof(escape_file), "%s/escape.txt", tmp_dir);
    snprintf(escape_dir, sizeof(escape_dir), "%s/escape_dir", tmp_dir);

    if (run_malicious_manifest_case(tmp_dir, "parent_file", "f\t../escape.txt\t4\n", 1,
                                    escape_file) != 0 ||
        run_malicious_manifest_case(tmp_dir, "abs_path", "f\t/etc/passwd\t4\n", 1, NULL) != 0 ||
        run_malicious_manifest_case(tmp_dir, "parent_dir", "d\t../escape_dir\n", 1, escape_dir) !=
            0 ||
        run_malicious_manifest_case(tmp_dir, "nested_dotdot", "f\tsub/../../escape.txt\t4\n", 1,
                                    escape_file) != 0 ||
        run_malicious_manifest_case(tmp_dir, "dot_segment", "f\tsub/.\t4\n", 1, NULL) != 0 ||
        run_malicious_manifest_case(tmp_dir, "mixed_atomic",
                                    "d\tgood_dir\nf\tgood_dir/ok.txt\t4\nf\t../escape.txt\t4\n", 3,
                                    escape_file) != 0) {
        rc = 1;
    }

    if (rc == 0 && fsp_test_has_part_files(tmp_dir)) {
        fprintf(stderr, "[FAIL] Probe 5: leftover .part files in %s\n", tmp_dir);
        rc = 1;
    }

    rm_rf_dir(tmp_dir);
    if (rc != 0)
        return rc;
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* ---------------------------------------------------------------------------
 * F4 / E4: fsp_client_upload_folder rejects rel_path > 511B & remote > 511B
 * @covers: UC10, FR-4.1, NFR-E4
 * ------------------------------------------------------------------------- */
static void *peer_deep_valid_upload_server(void *arg) {
    int fd = *(int *)arg;
    fsp_frame_t req;
    if (fsp_recv_frame(fd, &req) == 0) {
        if (strcmp(req.event, FSP_EV_FOLDER_UPLOAD_REQ) == 0) {
            fsp_send_response(fd, req.event, FSP_STATUS_CREATED, "\"dirs\":4", NULL);
        } else {
            fsp_send_error(fd, req.event, FSP_STATUS_BAD_REQUEST, "unexpected");
        }
        fsp_frame_free(&req);
    }
    if (fsp_recv_frame(fd, &req) == 0 && strcmp(req.event, FSP_EV_FILE_UPLOAD_REQ) == 0) {
        fsp_frame_free(&req);
        fsp_send_response(fd, FSP_EV_FILE_UPLOAD_REQ, FSP_STATUS_OK,
                          "\"transfer_id\":\"tx-deep1\",\"chunk_size\":65536,\"total_chunks\":1",
                          NULL);
        fsp_frame_t cf, fin;
        if (fsp_recv_frame(fd, &cf) == 0)
            fsp_frame_free(&cf);
        if (fsp_recv_frame(fd, &fin) == 0) {
            fsp_send_response(fd, fin.event, FSP_STATUS_CREATED, NULL, NULL);
            fsp_frame_free(&fin);
        }
    }
    return NULL;
}

/* @covers: UC10, FR-4.1, NFR-E4 */
static int test_m4_f4_upload_folder_rejects_oversized_rel_path(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char tmp_dir[] = "/tmp/fsp_m4f4_up_XXXXXX";
    int sv[2] = {-1, -1};
    fsp_client_t cli;
    fsp_client_init(&cli);

    if (mkdtemp(tmp_dir) == NULL) {
        return 1;
    }

    char up_root[256];
    snprintf(up_root, sizeof(up_root), "%s/up", tmp_dir);
    if (mkdir(up_root, 0755) != 0) {
        rc = 1;
        goto cleanup;
    }

    /* Build 5 nested dirs of 100 chars each -> rel_path = 504 bytes (<= 511) */
    char cur[1024];
    snprintf(cur, sizeof(cur), "%s", up_root);
    char seg[101];
    for (int d = 0; d < 5; ++d) {
        memset(seg, 'a' + d, 100);
        seg[100] = '\0';
        size_t len = strlen(cur);
        int n = snprintf(cur + len, sizeof(cur) - len, "/%s", seg);
        if (n < 0 || len + (size_t)n >= sizeof(cur) || mkdir(cur, 0755) != 0) {
            rc = 1;
            goto cleanup;
        }
    }

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        rc = 1;
        goto cleanup;
    }
    cli.fd = sv[0];
    sv[0] = -1;
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-f4");

    /* Case 1: File inside d5 with 7-char name -> rel_path = 504 + 1 + 7 = 512 bytes (> 511) */
    char file512[1056];
    snprintf(file512, sizeof(file512), "%s/f123456", cur);
    if (write_file_bytes(file512, "HI", 2) != 0) {
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_upload_folder(&cli, up_root, "/home/an/up", NULL, NULL) != -1 ||
        assert_no_wire_bytes(sv[1]) != 0) {
        fprintf(stderr,
                "[FAIL] F4 Case 1: 512B file rel_path must fail-closed with 0 wire bytes\n");
        rc = 1;
        goto cleanup;
    }
    unlink(file512);

    /* Case 2: Subdir inside d5 with 7-char name -> rel_path = 512 bytes (> 511) */
    char dir512[1056];
    snprintf(dir512, sizeof(dir512), "%s/dir1234", cur);
    if (mkdir(dir512, 0755) != 0) {
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_upload_folder(&cli, up_root, "/home/an/up", NULL, NULL) != -1 ||
        assert_no_wire_bytes(sv[1]) != 0) {
        fprintf(stderr, "[FAIL] F4 Case 2: 512B dir rel_path must fail-closed with 0 wire bytes\n");
        rc = 1;
        goto cleanup;
    }
    rmdir(dir512);

    /* Case 3: File with 508B rel_path (<= 511), but remote_dir + "/" + rel_path = 520B (> 511)
     * Must fail-closed BEFORE sending FOLDER_UPLOAD_REQ (0 wire bytes) */
    char file508[1056];
    snprintf(file508, sizeof(file508), "%s/a.t", cur);
    if (write_file_bytes(file508, "HI", 2) != 0) {
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_upload_folder(&cli, up_root, "/home/an/up", NULL, NULL) != -1 ||
        assert_no_wire_bytes(sv[1]) != 0) {
        fprintf(
            stderr,
            "[FAIL] F4 Case 3: combined remote path > 511B must fail-closed with 0 wire bytes\n");
        rc = 1;
        goto cleanup;
    }

    fsp_client_disconnect(&cli);
    close(sv[1]);
    sv[1] = -1;

    /* Case 4 (positive boundary): 4 nested dirs (403B) + 11B file = 415B rel_path, 427B remote */
    char ok_root[256];
    snprintf(ok_root, sizeof(ok_root), "%s/ok_up", tmp_dir);
    if (mkdir(ok_root, 0755) != 0) {
        rc = 1;
        goto cleanup;
    }
    snprintf(cur, sizeof(cur), "%s", ok_root);
    for (int d = 0; d < 4; ++d) {
        memset(seg, 'p' + d, 100);
        seg[100] = '\0';
        size_t len = strlen(cur);
        int n = snprintf(cur + len, sizeof(cur) - len, "/%s", seg);
        if (n < 0 || len + (size_t)n >= sizeof(cur) || mkdir(cur, 0755) != 0) {
            rc = 1;
            goto cleanup;
        }
    }
    char ok_file[1056];
    snprintf(ok_file, sizeof(ok_file), "%s/ok_file.txt", cur);
    if (write_file_bytes(ok_file, "OK", 2) != 0) {
        rc = 1;
        goto cleanup;
    }

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        rc = 1;
        goto cleanup;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, peer_deep_valid_upload_server, &sv[1]) != 0) {
        rc = 1;
        goto cleanup;
    }
    fsp_client_init(&cli);
    cli.fd = sv[0];
    sv[0] = -1;
    cli.is_connected = true;
    snprintf(cli.token, sizeof(cli.token), "tok-f4-ok");

    int st = fsp_client_upload_folder(&cli, ok_root, "/home/an/up", NULL, NULL);
    fsp_client_disconnect(&cli);
    pthread_join(th, NULL);
    close(sv[1]);
    sv[1] = -1;

    if (st != FSP_STATUS_CREATED && st != FSP_STATUS_OK) {
        fprintf(stderr, "[FAIL] F4 Case 4: valid 415B rel_path upload failed (st=%d)\n", st);
        rc = 1;
        goto cleanup;
    }

cleanup:
    fsp_client_disconnect(&cli);
    if (sv[0] >= 0)
        close(sv[0]);
    if (sv[1] >= 0)
        close(sv[1]);
    rm_rf_dir(tmp_dir);
    if (rc != 0)
        return rc;
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* @covers: UC02, UC04, FR-6.7, NFR-E2 */
static int test_tier3_login_group_workspace_and_cd(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char saved_cwd[512] = {0};
    char tmp_dir[] = "/tmp/fsp_m4_gw_XXXXXX";
    fsp_server_t *srv = NULL;
    pthread_t srv_th;
    int srv_running = 0;
    fsp_client_t cli_a, cli_b, cli_solo;
    fsp_client_init(&cli_a);
    fsp_client_init(&cli_b);
    fsp_client_init(&cli_solo);

    if (getcwd(saved_cwd, sizeof(saved_cwd)) == NULL || mkdtemp(tmp_dir) == NULL ||
        chdir(tmp_dir) != 0) {
        rc = 1;
        goto cleanup;
    }
    if (mkdir("storage", 0700) != 0 || mkdir("storage/server_root", 0755) != 0 ||
        fsp_user_db_init("storage/users.json") != 0 || fsp_session_init() != 0 ||
        fsp_perm_db_init("storage/permissions.json") != 0) {
        rc = 1;
        goto cleanup;
    }
    uint32_t admin_id = 0, a_id = 0, b_id = 0, solo_id = 0;
    if (fsp_user_register("admin_gw", "adminpass1", NULL, &admin_id) != 201 ||
        fsp_user_register("an_gw", "pass1234", NULL, &a_id) != 201 ||
        fsp_user_register("binh_gw", "pass1234", NULL, &b_id) != 201 ||
        fsp_user_register("solo_gw", "pass1234", NULL, &solo_id) != 201 ||
        fsp_user_set_group(b_id, a_id) != 200) {
        rc = 1;
        goto cleanup;
    }

    dispatcher_reset();
    fsp_auth_register_handlers();
    if (fsp_vfs_register_handlers() != 0 || fsp_transfer_register_handlers() != 0) {
        rc = 1;
        goto cleanup;
    }
    srv = fsp_server_create(0, 8);
    if (!srv) {
        rc = 1;
        goto cleanup;
    }
    fsp_server_set_verbose(srv, 0);
    if (pthread_create(&srv_th, NULL, run_real_server, srv) != 0) {
        rc = 1;
        goto cleanup;
    }
    srv_running = 1;
    uint16_t port = fsp_server_port(srv);

    /* Solo user gets empty group_dir */
    if (fsp_client_connect(&cli_solo, "127.0.0.1", port) != 0 ||
        fsp_client_login(&cli_solo, "solo_gw", "pass1234") != 200 ||
        strcmp(cli_solo.home_dir, "/home/solo_gw") != 0 || cli_solo.group_dir[0] != '\0') {
        fprintf(stderr, "[FAIL] solo user login workspace mismatch (home=%s group=%s)\n",
                cli_solo.home_dir, cli_solo.group_dir);
        rc = 1;
        goto cleanup;
    }

    /* Group members an_gw & binh_gw receive /groups/group_<a_id> */
    char expected_gw[64];
    snprintf(expected_gw, sizeof(expected_gw), "/groups/group_%u", a_id);
    if (fsp_client_connect(&cli_a, "127.0.0.1", port) != 0 ||
        fsp_client_login(&cli_a, "an_gw", "pass1234") != 200 ||
        strcmp(cli_a.group_dir, expected_gw) != 0) {
        fprintf(stderr, "[FAIL] an_gw group_dir mismatch (%s vs %s)\n", cli_a.group_dir,
                expected_gw);
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_connect(&cli_b, "127.0.0.1", port) != 0 ||
        fsp_client_login(&cli_b, "binh_gw", "pass1234") != 200 ||
        strcmp(cli_b.group_dir, expected_gw) != 0) {
        fprintf(stderr, "[FAIL] binh_gw group_dir mismatch (%s vs %s)\n", cli_b.group_dir,
                expected_gw);
        rc = 1;
        goto cleanup;
    }

    /* Switch into group workspace, mkdir by an_gw, list by binh_gw, 403 for solo_gw */
    char sub[128];
    snprintf(sub, sizeof(sub), "%s/team_docs", expected_gw);
    if (cli_a.user_id != a_id || cli_b.user_id != b_id || cli_solo.user_id != solo_id ||
        fsp_client_cd(&cli_a, cli_a.group_dir) != 200 || fsp_client_mkdir(&cli_a, sub) != 201 ||
        fsp_client_cd(&cli_b, sub) != 200 || fsp_client_cd(&cli_solo, expected_gw) != 403) {
        fprintf(stderr, "[FAIL] group workspace user_id/cd/mkdir/403 check failed\n");
        rc = 1;
        goto cleanup;
    }

    /* Atomic grant_perm_with_level on PRIVATE dir -> immediately SHARED & solo_gw sees
     * can_share=false while an_gw sees can_share=true */
    if (fsp_client_mkdir(&cli_a, "/home/an_gw/priv_share") != 201 ||
        fsp_client_grant_perm_with_level(&cli_a, "/home/an_gw/priv_share", "solo_gw",
                                         FSP_ACCESS_READ, "SHARED", false) != 200) {
        fprintf(stderr, "[FAIL] atomic grant_perm_with_level SHARED failed\n");
        rc = 1;
        goto cleanup;
    }
    fsp_perm_info_t pi_owner, pi_reader;
    if (fsp_client_get_perm(&cli_a, "/home/an_gw/priv_share", &pi_owner) != 200 ||
        !pi_owner.can_share || pi_owner.sharing_level != FSP_LEVEL_SHARED ||
        fsp_client_get_perm(&cli_solo, "/home/an_gw/priv_share", &pi_reader) != 200 ||
        pi_reader.can_share) {
        fprintf(stderr, "[FAIL] PERM_GET can_share/level mismatch\n");
        rc = 1;
        goto cleanup;
    }

    /* Regression: same-group binh granted Viewer (READ) via grant_perm_ex(SHARED, 0700, recursive)
     * sees child dir immediately AND CANNOT re-share to solo_gw (no 0755 GROUP_SHARE leak!) */
    if (fsp_client_mkdir(&cli_a, "/home/an_gw/docs_box") != 201 ||
        fsp_client_mkdir(&cli_a, "/home/an_gw/docs_box/inner") != 201 ||
        fsp_client_grant_perm_ex(&cli_a, "/home/an_gw/docs_box", "binh_gw", FSP_ACCESS_READ,
                                 "SHARED", 0700, true) != 200) {
        fprintf(stderr, "[FAIL] atomic grant_perm_ex SHARED 0700 recursive failed\n");
        rc = 1;
        goto cleanup;
    }
    fsp_perm_info_t pi_binh;
    if (fsp_client_cd(&cli_b, "/home/an_gw/docs_box/inner") != 200 ||
        fsp_client_get_perm(&cli_b, "/home/an_gw/docs_box", &pi_binh) != 200 || pi_binh.can_share ||
        fsp_client_grant_perm(&cli_b, "/home/an_gw/docs_box", "solo_gw", FSP_ACCESS_READ, false) !=
            403) {
        fprintf(stderr,
                "[FAIL] viewer binh must see child immediately and be denied 403 re-share\n");
        rc = 1;
        goto cleanup;
    }

    /* Slice 3: Client SDK fsp_client_copy & fsp_client_move (real server E2E) */
    if (fsp_client_mkdir(&cli_a, "/home/an_gw/src_dir") != 201 ||
        fsp_client_mkdir(&cli_a, "/home/an_gw/dst_dir") != 201) {
        fprintf(stderr, "[FAIL] mkdir src_dir/dst_dir failed\n");
        rc = 1;
        goto cleanup;
    }
    char local_tmp[160];
    snprintf(local_tmp, sizeof(local_tmp), "%s/copy_sample.txt", tmp_dir);
    if (write_file_bytes(local_tmp, "COPY-MOVE-PAYLOAD", 17) != 0 ||
        fsp_client_upload_file(&cli_a, local_tmp, "/home/an_gw/src_dir/item.txt", NULL, NULL) !=
            201) {
        fprintf(stderr, "[FAIL] upload sample file for copy/move failed\n");
        rc = 1;
        goto cleanup;
    }
    size_t copied = 0, skipped = 99;
    if (fsp_client_copy(&cli_a, "/home/an_gw/src_dir/item.txt", "/home/an_gw/dst_dir/item_cp.txt",
                        &copied, &skipped) != 201 ||
        copied != 1 || skipped != 0) {
        fprintf(stderr, "[FAIL] fsp_client_copy file failed (copied=%zu skipped=%zu)\n", copied,
                skipped);
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_copy(&cli_a, "/home/an_gw/src_dir/item.txt", "/home/an_gw/dst_dir/item_cp.txt",
                        &copied, &skipped) != 409) {
        fprintf(stderr, "[FAIL] fsp_client_copy conflict must return 409\n");
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_move(&cli_a, "/home/an_gw/src_dir/item.txt",
                        "/home/an_gw/dst_dir/item_mv.txt") != 200) {
        fprintf(stderr, "[FAIL] fsp_client_move cross-directory failed\n");
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_move(&cli_a, "/home/an_gw/dst_dir/item_mv.txt",
                        "/home/an_gw/dst_dir/item_cp.txt") != 409) {
        fprintf(stderr, "[FAIL] fsp_client_move conflict must return 409\n");
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_copy(&cli_solo, "/home/an_gw/dst_dir/item_cp.txt", "/home/solo_gw/stolen.txt",
                        &copied, &skipped) != 403 ||
        fsp_client_move(&cli_solo, "/home/an_gw/dst_dir/item_mv.txt",
                        "/home/solo_gw/stolen_mv.txt") != 403) {
        fprintf(stderr, "[FAIL] unauthorized copy/move must return 403\n");
        rc = 1;
        goto cleanup;
    }

    /* Slice 2 (conflict modes): copy_ex(RENAME) auto-suffixes, copy_ex(OVERWRITE) replaces,
     * move_ex(RENAME) auto-suffixes and returns resolved path */
    char resolved_dst[512] = {0};
    if (fsp_client_copy_ex(&cli_a, "/home/an_gw/dst_dir/item_cp.txt",
                           "/home/an_gw/dst_dir/item_cp.txt", FSP_CONFLICT_RENAME, &copied,
                           &skipped, resolved_dst, sizeof(resolved_dst)) != 201 ||
        strcmp(resolved_dst, "/home/an_gw/dst_dir/item_cp (1).txt") != 0 || copied != 1) {
        fprintf(stderr, "[FAIL] fsp_client_copy_ex(RENAME) failed (resolved=%s)\n", resolved_dst);
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_copy_ex(&cli_a, "/home/an_gw/dst_dir/item_mv.txt",
                           "/home/an_gw/dst_dir/item_cp.txt", FSP_CONFLICT_OVERWRITE, &copied,
                           &skipped, resolved_dst, sizeof(resolved_dst)) != 201 ||
        strcmp(resolved_dst, "/home/an_gw/dst_dir/item_cp.txt") != 0) {
        fprintf(stderr, "[FAIL] fsp_client_copy_ex(OVERWRITE) failed\n");
        rc = 1;
        goto cleanup;
    }
    if (fsp_client_move_ex(&cli_a, "/home/an_gw/dst_dir/item_mv.txt",
                           "/home/an_gw/dst_dir/item_cp.txt", FSP_CONFLICT_RENAME, resolved_dst,
                           sizeof(resolved_dst)) != 200 ||
        strcmp(resolved_dst, "/home/an_gw/dst_dir/item_cp (2).txt") != 0) {
        fprintf(stderr, "[FAIL] fsp_client_move_ex(RENAME) failed (resolved=%s)\n", resolved_dst);
        rc = 1;
        goto cleanup;
    }

    /* Logout clears user_id, group_dir and home_dir */
    if (fsp_client_logout(&cli_a) != 0 || cli_a.user_id != 0 || cli_a.group_dir[0] != '\0' ||
        cli_a.home_dir[0] != '\0') {
        fprintf(stderr, "[FAIL] logout did not clear workspace fields\n");
        rc = 1;
        goto cleanup;
    }
    (void)fsp_client_logout(&cli_b);
    (void)fsp_client_logout(&cli_solo);

cleanup:
    fsp_client_disconnect(&cli_a);
    fsp_client_disconnect(&cli_b);
    fsp_client_disconnect(&cli_solo);
    if (srv) {
        fsp_server_request_stop(srv);
        if (srv_running)
            pthread_join(srv_th, NULL);
        fsp_server_destroy(srv);
    }
    dispatcher_reset();
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();
    if (saved_cwd[0] != '\0' && chdir(saved_cwd) != 0)
        rc = 1;
    rm_rf_dir(tmp_dir);
    if (rc != 0)
        return rc;
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    int passed = 0;

    RUN_TEST(test_tier1_chunk_header_and_tsv_parsers, passed);
    RUN_TEST(test_tier1_tsv_parser_rejects_oversized_columns, passed);
    RUN_TEST(test_tier2_list_rename_search_wire, passed);
    RUN_TEST(test_tier2_upload_download_multi_chunk_and_probe4, passed);
    RUN_TEST(test_tier2_folder_upload_and_download, passed);
    RUN_TEST(test_tier2_folder_trailing_slash_wire_and_e2e, passed);
    RUN_TEST(test_tier3_loopback_auth_and_perm_real_server, passed);
    RUN_TEST(test_tier3_perm_share_list_and_probe3, passed);
    RUN_TEST(test_tier3_e2e_folder_transfer_and_search_an_binh_chi, passed);
    RUN_TEST(test_tier3_password_128_with_json_escapes, passed);
    RUN_TEST(test_tier3_search_100_long_paths_and_32_char_owner, passed);
    RUN_TEST(test_m4_slice1_download_unwritable_dir_no_desync, passed);
    RUN_TEST(test_m4_slice1_oversized_path_fail_closed_and_tok64, passed);
    RUN_TEST(test_m4_slice1_logout_broken_socket_disconnects, passed);
    RUN_TEST(test_m4_probe5_download_folder_rejects_malicious_manifest, passed);
    RUN_TEST(test_m4_f4_upload_folder_rejects_oversized_rel_path, passed);
    RUN_TEST(test_tier3_login_group_workspace_and_cd, passed);

    printf("\n=== ALL %d CLIENT API TESTS PASSED ===\n", passed);
    return 0;
}
