#define _XOPEN_SOURCE 700

#include <arpa/inet.h>
#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "common/fsp_crc32.h"
#include "common/fsp_json.h"
#include "common/fsp_packet.h"
#include "common/fsp_socket.h"
#include "server/fsp_auth_handler.h"
#include "server/fsp_perm.h"
#include "server/fsp_server.h"
#include "server/fsp_session.h"
#include "server/fsp_transfer.h"
#include "server/fsp_user.h"
#include "server/fsp_vfs.h"
#include "test_util.h"

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define FSP_TEST_UNDER_SANITIZER 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define FSP_TEST_UNDER_SANITIZER 1
#endif
#endif

typedef struct {
    int fd;
    char token[65];
} test_client;

static char fixture[] = "/tmp/fsp_transfer_XXXXXX", original_cwd[PATH_MAX];
static fsp_server_t* server;
static pthread_t server_thread;
static int started;
static test_client alice = {-1, ""}, bob = {-1, ""}, spare = {-1, ""};
static uint32_t alice_id, bob_id;

static void pause_ms(long ms) {
    struct timespec delay = {ms / 1000, ms % 1000 * 1000000L};
    nanosleep(&delay, NULL);
}

static void close_client(test_client* c) {
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
}

static int response(test_client* c, const char* event, int expected, char* output,
                    size_t capacity) {
    fsp_frame_t frame;
    CHECK(fsp_recv_frame(c->fd, &frame) == 0, "receive real FSP response");
    long long code = 0;
    int good = fsp_json_get_int((char*)frame.payload, "status", &code) == 0 && code == expected &&
               !strcmp(frame.event, event) &&
               frame.type == (expected < 400 ? FSP_MSG_EVENT_RESP : FSP_MSG_ERROR_RESP);
    if (!good)
        fprintf(stderr, "%s expected %d, got %s\n", event, expected, frame.payload);
    if (expected >= 400) {
        char error[256];
        good = good && fsp_json_get_str((char*)frame.payload, "error", error, sizeof(error)) == 0 &&
               error[0];
    }
    if (output) {
        if (frame.payload_len >= capacity)
            good = 0;
        else
            memcpy(output, frame.payload, frame.payload_len + 1);
    }
    fsp_frame_free(&frame);
    CHECK(good, "real response event, type, status and error text");
    return 0;
}

static int request(test_client* c, const char* event, const char* path, const char* id,
                   long long size, int expected, char* output, size_t capacity) {
    char fields[4096], json[4100];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    if (c->token[0])
        fsp_jf_str(&jf, "token", c->token);
    if (path)
        fsp_jf_str(&jf, "path", path);
    if (id)
        fsp_jf_str(&jf, "transfer_id", id);
    if (!strcmp(event, FSP_EV_FILE_UPLOAD_REQ))
        fsp_jf_int(&jf, "size", size);
    CHECK(!jf.overflow, "request fields fit");
    snprintf(json, sizeof(json), "{%s}", fields);
    CHECK(fsp_send_frame(c->fd, FSP_MSG_EVENT_REQ, event, json, (uint32_t)strlen(json)) == 0,
          "send real FSP request");
    return response(c, event, expected, output, capacity);
}

static int connect_client(test_client* c, const char* user) {
    close_client(c);
    c->fd = fsp_connect("127.0.0.1", fsp_server_port(server));
    CHECK(c->fd >= 0, "real TCP connection");
    struct timeval timeout = {30, 0};
    CHECK(setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
              setsockopt(c->fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0,
          "bounded test socket I/O");
    char json[256], output[1024];
    snprintf(json, sizeof(json), "{\"username\":\"%s\",\"password\":\"password123\"}", user);
    CHECK(fsp_send_frame(c->fd, FSP_MSG_EVENT_REQ, FSP_EV_AUTH_LOGIN, json,
                         (uint32_t)strlen(json)) == 0 &&
              response(c, FSP_EV_AUTH_LOGIN, 200, output, sizeof(output)) == 0,
          "authenticate using real auth handler");
    CHECK(fsp_json_get_str(output, "token", c->token, sizeof(c->token)) == 0, "real session token");
    return 0;
}

static void* run_server(void* arg) {
    fsp_server_run(arg);
    return NULL;
}

static int setup(void) {
    CHECK(getcwd(original_cwd, sizeof(original_cwd)) != NULL && mkdtemp(fixture) != NULL &&
              chdir(fixture) == 0,
          "isolated fixture, never touch project storage");
    CHECK(mkdir("storage", 0700) == 0, "create storage container");
    CHECK(fsp_user_db_init("storage/users.json") == 0 && fsp_session_init() == 0 &&
              fsp_perm_db_init("storage/permissions.json") == 0,
          "real user/session/permission databases");
    uint32_t admin;
    CHECK(fsp_user_register("admin", "password123", NULL, &admin) == 201 &&
              fsp_user_register("alice", "password123", NULL, &alice_id) == 201 &&
              fsp_user_register("bob", "password123", NULL, &bob_id) == 201 && alice_id != 1,
          "non-admin users for permission tests");
    dispatcher_reset();
    fsp_auth_register_handlers();
    CHECK(fsp_vfs_register_handlers() == 0 && fsp_transfer_register_handlers() == 0,
          "register production VFS and transfer handlers");
    server = fsp_server_create(0, 16);
    CHECK(server != NULL, "real server on ephemeral port");
    fsp_server_set_verbose(server, 0);
    CHECK(pthread_create(&server_thread, NULL, run_server, server) == 0, "start accept thread");
    started = 1;
    CHECK(connect_client(&alice, "alice") == 0 && connect_client(&bob, "bob") == 0, "log in");
    return 0;
}

static int begin(test_client* c, const char* path, uint64_t size, char id[65]) {
    char output[1024];
    CHECK(request(c, FSP_EV_FILE_UPLOAD_REQ, path, NULL, (long long)size, 200, output,
                  sizeof(output)) == 0,
          "upload begin");
    long long chunk_size = 0, total = -1;
    CHECK(fsp_json_get_str(output, "transfer_id", id, 65) == 0 && strlen(id) == 32 &&
              strspn(id, "0123456789abcdef") == 32 &&
              fsp_json_get_int(output, "chunk_size", &chunk_size) == 0 && chunk_size == 65536 &&
              fsp_json_get_int(output, "total_chunks", &total) == 0 &&
              (uint64_t)total == size / 65536 + (size % 65536 != 0),
          "negotiated 16 random bytes in hex, 64KB chunks and exact count");
    return 0;
}

/* Independent wire encoding in the test: fixed offsets from the frozen 88-byte
 * contract. Never reimplement upload validation or filesystem logic here. */
static void encode64(uint8_t* out, uint64_t value) {
    uint32_t hi = htonl((uint32_t)(value >> 32)), lo = htonl((uint32_t)value);
    memcpy(out, &hi, 4);
    memcpy(out + 4, &lo, 4);
}

static uint64_t decode64(const uint8_t* p) {
    uint32_t hi, lo;
    memcpy(&hi, p, 4);
    memcpy(&lo, p + 4, 4);
    return ((uint64_t)ntohl(hi) << 32) | ntohl(lo);
}

static uint32_t decode32(const uint8_t* p) {
    uint32_t n;
    memcpy(&n, p, 4);
    return ntohl(n);
}

static void make_chunk(uint8_t* payload, const char* id, uint64_t index, uint64_t total,
                       const void* data, uint32_t size) {
    memset(payload, 0, 88);
    memcpy(payload, id, strlen(id));
    encode64(payload + 64, index);
    encode64(payload + 72, total);
    uint32_t n = htonl(size), crc = htonl(fsp_crc32(data, size));
    memcpy(payload + 80, &n, 4);
    memcpy(payload + 84, &crc, 4);
    memcpy(payload + 88, data, size);
}

static int no_partial(const char* name) {
    char disk[PATH_MAX];
    snprintf(disk, sizeof(disk), "storage/server_root/home/alice/%s.part", name);
    CHECK(access(disk, F_OK) != 0 && errno == ENOENT, "no .part on real disk");
    snprintf(disk, sizeof(disk), "storage/server_root/home/alice/%s", name);
    CHECK(access(disk, F_OK) != 0 && errno == ENOENT, "failed upload has no final file");
    char path[FSP_PATH_MAX];
    snprintf(path, sizeof(path), "/home/alice/%s", name);
    fsp_path_meta_t meta;
    CHECK(fsp_perm_get_meta(path, &meta) != 0, "failed upload has no permission metadata");
    return 0;
}

static int create_source(const char* path, uint64_t size) {
    FILE* fp = fopen(path, "wb");
    CHECK(fp != NULL, "create source file");
    uint8_t data[65536];
    for (size_t i = 0; i < sizeof(data); ++i)
        data[i] = (uint8_t)((i * 37 + i / 251) & 255);
    int failed = 0;
    for (uint64_t done = 0; done < size;) {
        size_t n = size - done > sizeof(data) ? sizeof(data) : (size_t)(size - done);
        if (fwrite(data, 1, n, fp) != n) {
            failed = 1;
            break;
        }
        done += n;
    }
    int closed = fclose(fp);
    CHECK(!failed && closed == 0, "write source with fixed buffer");
    return 0;
}

static int compare_files(const char* first, const char* second) {
    FILE* a = fopen(first, "rb");
    FILE* b = fopen(second, "rb");
    int failed = !a || !b;
    uint8_t left[65536], right[65536];
    while (!failed) {
        size_t na = fread(left, 1, sizeof(left), a), nb = fread(right, 1, sizeof(right), b);
        if (na != nb || memcmp(left, right, na) != 0 || ferror(a) || ferror(b)) {
            failed = 1;
            break;
        }
        if (!na)
            break;
    }
    if (a && fclose(a) != 0)
        failed = 1;
    if (b && fclose(b) != 0)
        failed = 1;
    CHECK(!failed, "every byte of real source/destination matches");
    return 0;
}

static int upload_source(test_client* c, const char* name, const char* source, uint64_t size) {
    char id[65];
    CHECK(begin(c, name, size, id) == 0, "begin file upload");
    FILE* fp = fopen(source, "rb");
    CHECK(fp != NULL, "open local source");
    uint8_t data[65536], payload[88 + 65536];
    uint64_t total = size / 65536 + (size % 65536 != 0);
    int failed = 0;
    for (uint64_t i = 0; i < total; ++i) {
        size_t n = fread(data, 1, sizeof(data), fp);
        if (!n || ferror(fp)) {
            failed = 1;
            break;
        }
        make_chunk(payload, id, i, total, data, (uint32_t)n);
        if (fsp_send_frame(c->fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, (uint32_t)(88 + n)) !=
            0) {
            failed = 1;
            break;
        }
    }
    int closed = fclose(fp);
    CHECK(!failed && closed == 0, "send actual source bytes");
    CHECK(request(c, FSP_EV_FILE_UPLOAD_FINISH, NULL, id, 0, 201, NULL, 0) == 0, "finish upload");
    return 0;
}

static int download_to(test_client* c, const char* name, const char* destination, uint64_t size) {
    char output[1024], id[65];
    CHECK(request(c, FSP_EV_FILE_DOWNLOAD_REQ, name, NULL, 0, 200, output, sizeof(output)) == 0,
          "download negotiation");
    long long bytes = -1, total = -1;
    CHECK(fsp_json_get_int(output, "size", &bytes) == 0 && (uint64_t)bytes == size &&
              fsp_json_get_int(output, "total_chunks", &total) == 0 && total >= 0 &&
              fsp_json_get_str(output, "transfer_id", id, sizeof(id)) == 0,
          "download metadata matches file size");
    FILE* fp = fopen(destination, "wb");
    CHECK(fp != NULL, "create local download file");
    int failed = 0;
    uint64_t received = 0;
    for (long long i = 0; i < total; ++i) {
        fsp_frame_t frame;
        if (fsp_recv_frame(c->fd, &frame) != 0) {
            failed = 1;
            break;
        }
        int good = frame.type == FSP_MSG_FILE_CHUNK && !strcmp(frame.event, "FILE_CHUNK") &&
                   frame.payload_len >= 88 && !strncmp((char*)frame.payload, id, 64);
        if (good) {
            uint32_t n = decode32(frame.payload + 80);
            good = n > 0 && n <= 65536 && frame.payload_len == 88 + n &&
                   decode64(frame.payload + 64) == (uint64_t)i &&
                   decode64(frame.payload + 72) == (uint64_t)total &&
                   decode32(frame.payload + 84) == fsp_crc32(frame.payload + 88, n) &&
                   fwrite(frame.payload + 88, 1, n, fp) == n;
            received += n;
        }
        fsp_frame_free(&frame);
        if (!good) {
            failed = 1;
            break;
        }
    }
    int closed = fclose(fp);
    CHECK(!failed && closed == 0 && received == size,
          "download chunk headers, CRC32 and exact size");
    /* No extra chunk/ACK or finish frame may contaminate the next response. */
    return request(c, FSP_EV_DIR_PWD, NULL, NULL, 0, 200, NULL, 0);
}

static int roundtrip(test_client* c, const char* name, uint64_t size) {
    char source[128], downloaded[128], disk[PATH_MAX];
    snprintf(source, sizeof(source), "source-%s", name);
    snprintf(downloaded, sizeof(downloaded), "download-%s", name);
    CHECK(create_source(source, size) == 0 && upload_source(c, name, source, size) == 0,
          "upload source file");
    snprintf(disk, sizeof(disk), "storage/server_root/home/alice/%s", name);
    CHECK(compare_files(source, disk) == 0, "server bytes match source");
    char part[PATH_MAX];
    snprintf(part, sizeof(part), "storage/server_root/home/alice/%s.part", name);
    CHECK(access(part, F_OK) != 0 && errno == ENOENT, "successful upload removes .part");
    char path[FSP_PATH_MAX];
    snprintf(path, sizeof(path), "/home/alice/%s", name);
    fsp_path_meta_t meta;
    CHECK(fsp_perm_get_meta(path, &meta) == 0 && meta.owner_id == alice_id &&
              meta.perm_bits == 0644 && meta.sharing_level == FSP_LEVEL_PRIVATE,
          "uploaded file owner/0644/PRIVATE");
    CHECK(download_to(c, name, downloaded, size) == 0 && compare_files(source, downloaded) == 0,
          "upload/download roundtrip is byte-identical");
    return 0;
}

/* @covers: UC08, UC09, FR-3.1, FR-3.2, FR-3.4, FR-6.2, NFR-A1, NFR-A2, NFR-A3 */
static int test_roundtrips(void) {
    const uint64_t sizes[] = {0, 1024, 65535, 65536, 65537, 10u * 1024 * 1024};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        char name[64];
        snprintf(name, sizeof(name), "roundtrip%zu.bin", i);
        CHECK(roundtrip(&alice, name, sizes[i]) == 0, "file size boundary roundtrip");
    }
    return 0;
}

/* @covers: UC08, FR-3.1, FR-3.3, FR-3.4, NFR-A2, NFR-A3, NFR-D1 */
static int test_corrupted_chunks(void) {
    int fds_before = fsp_test_count_open_fds();
    uint8_t data[65537], payload[88 + 65537];
    memset(data, 0xA5, sizeof(data));
    for (int kind = 0; kind < 10; ++kind) {
        char id[65], name[64];
        snprintf(name, sizeof(name), "bad%d.bin", kind);
        CHECK(begin(&alice, name, 65536, id) == 0, "begin adversarial upload");
        make_chunk(payload, id, 0, 1, data, 65536);
        uint32_t length = 88 + 65536;
        if (kind == 0)
            payload[88 + 100] ^= 1; /* inner CRC fails; outer frame CRC remains valid */
        else if (kind == 1)
            encode64(payload + 64, 1); /* wrong order */
        else if (kind == 2)
            encode64(payload + 72, 2); /* wrong total */
        else if (kind == 3)
            payload[0] ^= 1; /* wrong transfer ID */
        else if (kind == 4)
            length = 87; /* truncated header */
        else if (kind == 5)
            --length; /* short data */
        else if (kind == 6) {
            make_chunk(payload, id, 0, 1, data, 65537); /* oversized chunk */
            ++length;
        } else if (kind == 7) {
            uint32_t zero = 0;
            memcpy(payload + 80, &zero, 4);
            length = 88;
        } else if (kind == 8) {
            make_chunk(payload, id, 0, 1, data, 1024); /* early short chunk */
            length = 88 + 1024;
        } else {
            encode64(payload + 64, UINT64_C(1) << 32); /* high word is not ignored */
        }
        CHECK(fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, length) == 0 &&
                  response(&alice, "FILE_CHUNK", 400, NULL, 0) == 0,
              "real handler rejects malformed chunk");
        CHECK(no_partial(name) == 0, "bad chunk cancels and removes upload");
        CHECK(request(&alice, FSP_EV_DIR_PWD, NULL, NULL, 0, 200, NULL, 0) == 0,
              "connection remains usable after failed transfer");
    }
    CHECK_NO_PART_FILES("storage/server_root/home/alice");
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* @covers: UC08, FR-3.4, FR-3.5, NFR-A3 */
static int test_finish_and_no_overwrite(void) {
    char id[65];
    CHECK(begin(&alice, "incomplete", 65537, id) == 0 &&
              request(&alice, FSP_EV_FILE_UPLOAD_FINISH, NULL, id, 0, 400, NULL, 0) == 0 &&
              no_partial("incomplete") == 0,
          "finish before receiving all bytes cancels upload");
    CHECK(begin(&alice, "wrongfinish", 0, id) == 0 &&
              request(&alice, FSP_EV_FILE_UPLOAD_FINISH, NULL, "wrong", 0, 400, NULL, 0) == 0 &&
              no_partial("wrongfinish") == 0,
          "finish ID mismatch cancels upload");
    CHECK(request(&alice, FSP_EV_FILE_UPLOAD_REQ, "roundtrip1.bin", NULL, 10, 409, NULL, 0) == 0 &&
              compare_files("source-roundtrip1.bin",
                            "storage/server_root/home/alice/roundtrip1.bin") == 0,
          "existing name never overwritten");
    CHECK(begin(&alice, "appeared", 0, id) == 0, "reserve target before external creation");
    CHECK(create_source("storage/server_root/home/alice/appeared", 123) == 0,
          "real competing process creates final path");
    CHECK(request(&alice, FSP_EV_FILE_UPLOAD_FINISH, NULL, id, 0, 409, NULL, 0) == 0,
          "atomic publication refuses newly appeared destination");
    struct stat st;
    CHECK(stat("storage/server_root/home/alice/appeared", &st) == 0 && st.st_size == 123 &&
              access("storage/server_root/home/alice/appeared.part", F_OK) != 0,
          "competing file preserved and .part cleaned");
    CHECK(begin(&alice, "busy", 0, id) == 0 &&
              request(&alice, FSP_EV_FILE_UPLOAD_REQ, "another", NULL, 0, 409, NULL, 0) == 0 &&
              request(&alice, FSP_EV_FILE_UPLOAD_FINISH, NULL, id, 0, 201, NULL, 0) == 0,
          "second upload on same connection cannot replace active state");
    CHECK(create_source("storage/server_root/home/alice/protected.part", 9) == 0 &&
              request(&alice, FSP_EV_FILE_UPLOAD_REQ, "protected", NULL, 0, 409, NULL, 0) == 0 &&
              stat("storage/server_root/home/alice/protected.part", &st) == 0 && st.st_size == 9,
          "a preexisting partial file is never overwritten or cleaned as another upload's file");
    CHECK(unlink("storage/server_root/home/alice/protected.part") == 0,
          "remove fixture partial file");
    CHECK_NO_PART_FILES("storage/server_root/home/alice");
    return 0;
}

/* @covers: UC08, UC09, FR-3.1, FR-3.3, FR-3.4, NFR-A3 */
static int test_pending_and_duplicate_chunk(void) {
    char id[65], listing[4096];
    uint8_t data[1024] = {0}, payload[88 + 1024];
    CHECK(begin(&alice, "pending.bin", sizeof(data), id) == 0, "start pending upload");
    make_chunk(payload, id, 0, 1, data, sizeof(data));
    CHECK(
        fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, sizeof(payload)) == 0 &&
            request(&alice, FSP_EV_FILE_DOWNLOAD_REQ, "pending.bin", NULL, 0, 404, NULL, 0) == 0 &&
            request(&alice, FSP_EV_DIR_LIST, NULL, NULL, 0, 200, listing, sizeof(listing)) == 0,
        "valid chunk has no ACK and incomplete upload is not downloadable");
    CHECK(strstr(listing, "pending.bin") == NULL &&
              access("storage/server_root/home/alice/pending.bin.part", F_OK) == 0,
          "partial upload is hidden from directory listings");
    CHECK(
        fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, sizeof(payload)) == 0 &&
            response(&alice, "FILE_CHUNK", 400, NULL, 0) == 0 && no_partial("pending.bin") == 0,
        "duplicate/extra chunk aborts even after all expected data arrived");
    return 0;
}

/* @covers: UC08, UC09, FR-1.4, FR-6.1, NFR-E1, NFR-E2 */
static int test_auth_permissions_and_paths(void) {
    char saved[65];
    snprintf(saved, sizeof(saved), "%s", alice.token);
    const char* events[] = {FSP_EV_FILE_UPLOAD_REQ, FSP_EV_FILE_UPLOAD_FINISH,
                            FSP_EV_FILE_DOWNLOAD_REQ};
    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); ++i) {
        alice.token[0] = '\0';
        CHECK(request(&alice, events[i], "file", "fake", 1, 401, NULL, 0) == 0, "missing token");
        snprintf(alice.token, sizeof(alice.token), "forged");
        CHECK(request(&alice, events[i], "file", "fake", 1, 401, NULL, 0) == 0, "forged token");
        snprintf(alice.token, sizeof(alice.token), "%s", saved);
    }
    CHECK(fsp_perm_chmod(alice_id, "/home/alice/roundtrip1.bin", 0666) == 200, "PRIVATE 0666");
    CHECK(
        request(&bob, FSP_EV_FILE_DOWNLOAD_REQ, "/home/alice/roundtrip1.bin", NULL, 0, 403, NULL,
                0) == 0 &&
            request(&bob, FSP_EV_FILE_UPLOAD_REQ, "/home/alice/denied", NULL, 1, 403, NULL, 0) == 0,
        "outsider cannot read PRIVATE 0666 or write private directory");
    CHECK(fsp_perm_set_level(alice_id, "/home/alice/roundtrip1.bin", FSP_LEVEL_PUBLIC) == 200 &&
              download_to(&bob, "/home/alice/roundtrip1.bin", "bob-download", 1024) == 0 &&
              compare_files("source-roundtrip1.bin", "bob-download") == 0,
          "public file in private parent is downloadable");
    CHECK(request(&alice, FSP_EV_FILE_UPLOAD_REQ, "../../../../etc/passwd", NULL, 1, 403, NULL,
                  0) == 0 &&
              request(&alice, FSP_EV_FILE_DOWNLOAD_REQ, "../../../../etc/passwd", NULL, 0, 403,
                      NULL, 0) == 0,
          "both directions reject traversal");
    CHECK(
        mkdir("outside", 0700) == 0 && symlink("../../outside", "storage/server_root/escape") == 0,
        "real outside symlink");
    CHECK(request(&alice, FSP_EV_FILE_UPLOAD_REQ, "/escape/new", NULL, 1, 403, NULL, 0) == 0 &&
              access("outside/new.part", F_OK) != 0,
          "outside symlink cannot receive data");
    CHECK(request(&alice, FSP_EV_FILE_DOWNLOAD_REQ, "missing", NULL, 0, 404, NULL, 0) == 0 &&
              request(&alice, FSP_EV_FILE_DOWNLOAD_REQ, "roundtrip1.bin.part", NULL, 0, 404, NULL,
                      0) == 0 &&
              request(&alice, FSP_EV_FILE_UPLOAD_REQ, "negative", NULL, -1, 400, NULL, 0) == 0,
          "missing file and invalid size");
    return 0;
}

/* @covers: UC08, FR-3.4, FR-6.1, NFR-A5, NFR-D1, NFR-E2 */
static int test_revocation_and_database_failure(void) {
    char id[65];
    CHECK(begin(&alice, "revoked", 0, id) == 0 &&
              fsp_perm_chmod(alice_id, "/home/alice", 0555) == 200,
          "revoke parent WRITE during upload");
    int failed = request(&alice, FSP_EV_FILE_UPLOAD_FINISH, NULL, id, 0, 403, NULL, 0);
    int restored = fsp_perm_chmod(alice_id, "/home/alice", 0755);
    CHECK(!failed && restored == 200 && no_partial("revoked") == 0, "finish rechecks permissions");
    CHECK(begin(&alice, "revoked-chunk", 1, id) == 0 &&
              fsp_perm_chmod(alice_id, "/home/alice", 0555) == 200,
          "revoke WRITE before receiving chunk");
    uint8_t data = 9, payload[89];
    make_chunk(payload, id, 0, 1, &data, 1);
    failed =
        fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, sizeof(payload)) != 0 ||
        response(&alice, "FILE_CHUNK", 403, NULL, 0);
    restored = fsp_perm_chmod(alice_id, "/home/alice", 0755);
    CHECK(!failed && restored == 200 && no_partial("revoked-chunk") == 0,
          "chunks recheck permissions and cancel revoked uploads");
    CHECK(
        begin(&alice, "db-failure", 0, id) == 0 && mkdir("storage/permissions.json.tmp", 0700) == 0,
        "block real permission DB save");
    failed = request(&alice, FSP_EV_FILE_UPLOAD_FINISH, NULL, id, 0, 500, NULL, 0);
    restored = rmdir("storage/permissions.json.tmp");
    CHECK(!failed && restored == 0 && no_partial("db-failure") == 0,
          "DB save failure cannot expose an unregistered completed file");
    return 0;
}

/* @covers: UC06, UC07, UC08, FR-3.5, NFR-C2 */
static int test_vfs_conflicts(void) {
    char id[65];
    CHECK(request(&alice, FSP_EV_DIR_MKDIR, "folder", NULL, 0, 201, NULL, 0) == 0 &&
              begin(&alice, "folder/upload", 0, id) == 0,
          "active upload in a directory");
    CHECK(connect_client(&spare, "alice") == 0, "second connection of same user");
    CHECK(request(&spare, FSP_EV_FILE_UPLOAD_REQ, "folder/upload", NULL, 0, 409, NULL, 0) == 0 &&
              request(&spare, FSP_EV_DIR_MKDIR, "folder/upload", NULL, 0, 409, NULL, 0) == 0 &&
              request(&spare, FSP_EV_FS_DELETE, "folder", NULL, 0, 409, NULL, 0) == 0,
          "target and ancestors remain reserved");
    const char* json_format = "{\"token\":\"%s\",\"path\":\"folder\",\"new_name\":\"moved\"}";
    char json[256];
    snprintf(json, sizeof(json), json_format, spare.token);
    CHECK(fsp_send_frame(spare.fd, FSP_MSG_EVENT_REQ, FSP_EV_FS_RENAME, json,
                         (uint32_t)strlen(json)) == 0 &&
              response(&spare, FSP_EV_FS_RENAME, 409, NULL, 0) == 0,
          "cannot rename active upload ancestor");
    CHECK(request(&alice, FSP_EV_FILE_UPLOAD_FINISH, NULL, id, 0, 201, NULL, 0) == 0,
          "original upload still finishes");
    close_client(&spare);
    return 0;
}

static int wait_clean(const char* name) {
    char disk[PATH_MAX];
    snprintf(disk, sizeof(disk), "storage/server_root/home/alice/%s.part", name);
    for (int i = 0; i < 300; ++i) {
        if (access(disk, F_OK) != 0 && errno == ENOENT)
            return no_partial(name);
        pause_ms(10);
    }
    fprintf(stderr, "[FAIL] orphan partial file: %s\n", disk);
    return 1;
}

/* @covers: UC03, UC08, FR-1.5, FR-3.3, FR-3.4, NFR-A3, NFR-D1 */
static int test_disconnect_logout_and_outer_crc(void) {
    char id[65];
    CHECK(connect_client(&spare, "alice") == 0 && begin(&spare, "disconnect", 1024, id) == 0,
          "begin upload to disconnect");
    close_client(&spare);
    CHECK(wait_clean("disconnect") == 0, "disconnect cleans incomplete upload");
    CHECK(connect_client(&spare, "alice") == 0 && begin(&spare, "logout", 1024, id) == 0 &&
              request(&spare, FSP_EV_AUTH_LOGOUT, NULL, NULL, 0, 200, NULL, 0) == 0 &&
              no_partial("logout") == 0,
          "logout immediately cleans upload");
    CHECK(request(&spare, FSP_EV_FILE_UPLOAD_REQ, "loggedout", NULL, 0, 401, NULL, 0) == 0,
          "logged-out token cannot upload");
    CHECK(connect_client(&spare, "alice") == 0 && begin(&spare, "invalidated", 0, id) == 0 &&
              fsp_session_destroy(spare.token) == 0 &&
              request(&spare, FSP_EV_FILE_UPLOAD_FINISH, NULL, id, 0, 401, NULL, 0) == 0 &&
              no_partial("invalidated") == 0,
          "invalidated session cannot finish an active upload");
    CHECK(connect_client(&spare, "alice") == 0 && begin(&spare, "frame-crc", 1, id) == 0,
          "begin upload for outer CRC corruption");
    uint8_t data = 7, payload[89], wire[42 + 89];
    make_chunk(payload, id, 0, 1, &data, 1);
    CHECK(fsp_pack_frame(FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, sizeof(payload), wire,
                         sizeof(wire)) == (int)sizeof(wire),
          "pack real frame");
    wire[sizeof(wire) - 1] ^= 1;
    CHECK(send_exact(spare.fd, wire, sizeof(wire)) == 0, "send frame with corrupted outer CRC");
    fsp_frame_t response_frame;
    int rc = fsp_recv_frame(spare.fd, &response_frame);
    if (rc == 0)
        fsp_frame_free(&response_frame);
    CHECK(rc == -1, "bad outer CRC closes connection");
    close_client(&spare);
    CHECK(wait_clean("frame-crc") == 0 &&
              request(&alice, FSP_EV_DIR_PWD, NULL, NULL, 0, 200, NULL, 0) == 0,
          "packet-layer error cleans .part and other clients remain functional");
    CHECK_NO_PART_FILES("storage/server_root/home/alice");
    return 0;
}

typedef struct {
    int index, result;
} transfer_job;

static pthread_mutex_t gate_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate_condition = PTHREAD_COND_INITIALIZER;
static int ready, go;

static void* transfer_worker(void* arg) {
    transfer_job* job = arg;
    test_client c = {-1, ""};
    job->result = connect_client(&c, "alice");
    pthread_mutex_lock(&gate_lock);
    ++ready;
    pthread_cond_broadcast(&gate_condition);
    while (!go)
        pthread_cond_wait(&gate_condition, &gate_lock);
    pthread_mutex_unlock(&gate_lock);
    char name[64];
    snprintf(name, sizeof(name), "concurrent%d.bin", job->index);
    if (!job->result)
        job->result = roundtrip(&c, name, 1024 * 1024 + (uint64_t)job->index);
    close_client(&c);
    return NULL;
}

/* @covers: UC08, UC09, FR-3.1, FR-3.2, NFR-A1, NFR-C1, NFR-C2, NFR-C3 */
static int test_concurrent_transfers(void) {
    pthread_t threads[5];
    transfer_job jobs[5] = {{0}};
    int count = 0;
    for (; count < 5; ++count) {
        jobs[count].index = count;
        if (pthread_create(&threads[count], NULL, transfer_worker, &jobs[count]) != 0)
            break;
    }
    pthread_mutex_lock(&gate_lock);
    while (ready < count)
        pthread_cond_wait(&gate_condition, &gate_lock);
    int overlapping = fsp_server_active_clients(server) >= 7;
    go = 1;
    pthread_cond_broadcast(&gate_condition);
    pthread_mutex_unlock(&gate_lock);
    for (int i = 0; i < count; ++i)
        pthread_join(threads[i], NULL);
    CHECK(count == 5 && overlapping, "five authenticated connections truly overlap");
    for (int i = 0; i < 5; ++i)
        CHECK(jobs[i].result == 0, "all five transfers are byte-identical and independent");
    return 0;
}

/* @covers: UC08, UC09, FR-3.1, FR-3.3, FR-3.4, FR-6.1, NFR-A2, NFR-A3, NFR-D1, NFR-E1, NFR-E2 */
static int test_adversarial_multichunk_and_download_edges(void) {
    char id[65], output[1024];
    uint8_t* data = calloc(1, 65536);
    uint8_t* payload = calloc(1, 88 + 65536);
    uint8_t* wire = calloc(1, 42 + 88 + 65536);
    CHECK(data != NULL && payload != NULL && wire != NULL, "allocate test chunk buffers");
    memset(data, 0x5A, 65536);

    /* (a) Multi-chunk mid-stream CRC32 corruption on chunk 2 of 4 */
    if (begin(&alice, "midcrc.bin", 4u * 65536u, id) != 0) {
        free(data);
        free(payload);
        free(wire);
        return 1;
    }
    for (uint64_t idx = 0; idx < 2; ++idx) {
        make_chunk(payload, id, idx, 4, data, 65536);
        if (fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88 + 65536) != 0) {
            free(data);
            free(payload);
            free(wire);
            return 1;
        }
    }
    make_chunk(payload, id, 2, 4, data, 65536);
    payload[88 + 42] ^= 1;
    int bad_crc_ok =
        (fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88 + 65536) == 0 &&
         response(&alice, "FILE_CHUNK", 400, NULL, 0) == 0);

    /* (b) Mid-transfer TCP disconnect after writing chunk 0 + truncated chunk 1 frame */
    int midcut_ok =
        (connect_client(&spare, "alice") == 0 && begin(&spare, "midcut.bin", 3u * 65536u, id) == 0);
    if (midcut_ok) {
        make_chunk(payload, id, 0, 3, data, 65536);
        midcut_ok =
            (fsp_send_frame(spare.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88 + 65536) == 0);
    }
    if (midcut_ok) {
        make_chunk(payload, id, 1, 3, data, 65536);
        int packed = fsp_pack_frame(FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88 + 65536, wire,
                                    42 + 88 + 65536);
        midcut_ok = (packed == 42 + 88 + 65536 && send_exact(spare.fd, wire, 42 + 10) == 0);
    }
    close_client(&spare);
    free(data);
    free(payload);
    free(wire);

    CHECK(bad_crc_ok, "chunk 2/4 1-bit flip rejected with 400");
    CHECK(no_partial("midcrc.bin") == 0, "mid-stream CRC failure removes .part");
    CHECK(midcut_ok, "send partial chunks then abruptly cut TCP");
    CHECK(wait_clean("midcut.bin") == 0, "mid-stream TCP disconnect cleans .part");
    CHECK(request(&alice, FSP_EV_DIR_PWD, NULL, NULL, 0, 200, NULL, 0) == 0,
          "other clients remain unaffected after mid-stream cut");
    CHECK_NO_PART_FILES("storage/server_root/home/alice");

    /* (c) .part upload target and existing .part download both forbidden */
    CHECK(request(&alice, FSP_EV_FILE_UPLOAD_REQ, "evil.part", NULL, 10, 403, NULL, 0) == 0,
          "cannot upload target ending with .part");
    CHECK(create_source("storage/server_root/home/alice/live.part", 16) == 0 &&
              fsp_perm_register("/home/alice/live.part", alice_id, 0644, FSP_LEVEL_PRIVATE) == 201,
          "create tracked .part file");
    int dl_part_rc = request(&alice, FSP_EV_FILE_DOWNLOAD_REQ, "live.part", NULL, 0, 403, NULL, 0);
    int rm_part_disk = unlink("storage/server_root/home/alice/live.part");
    int rm_part_perm = fsp_perm_remove("/home/alice/live.part");
    CHECK(dl_part_rc == 0 && rm_part_disk == 0 && rm_part_perm == 0,
          "existing .part file download returns 403");
    CHECK_NO_PART_FILES("storage/server_root/home/alice");

    /* (d) Download on directory (400) and inside symlink (403) */
    CHECK(request(&alice, FSP_EV_FILE_DOWNLOAD_REQ, "/home/alice", NULL, 0, 400, NULL, 0) == 0,
          "cannot download a directory");
    CHECK(symlink("roundtrip1.bin", "storage/server_root/home/alice/symfile") == 0 &&
              fsp_perm_register("/home/alice/symfile", alice_id, 0644, FSP_LEVEL_PRIVATE) == 201,
          "create tracked symlink");
    int dl_sym_rc = request(&alice, FSP_EV_FILE_DOWNLOAD_REQ, "symfile", NULL, 0, 403, NULL, 0);
    int rm_sym_disk = unlink("storage/server_root/home/alice/symfile");
    int rm_sym_perm = fsp_perm_remove("/home/alice/symfile");
    CHECK(dl_sym_rc == 0 && rm_sym_disk == 0 && rm_sym_perm == 0,
          "download refuses symlink target");

    /* (e) Mid-download permission revocation stops stream with 403 */
    CHECK(fsp_perm_set_level(alice_id, "/home/alice/roundtrip5.bin", FSP_LEVEL_PUBLIC) == 200,
          "temporarily publish 10 MB file");
    CHECK(connect_client(&spare, "bob") == 0, "bob connects for download revocation test");
    int rcvbuf = 16384;
    CHECK(setsockopt(spare.fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf)) == 0,
          "shrink socket receive buffer");
    CHECK(request(&spare, FSP_EV_FILE_DOWNLOAD_REQ, "/home/alice/roundtrip5.bin", NULL, 0, 200,
                  output, sizeof(output)) == 0,
          "bob starts downloading 10 MB public file");
    fsp_frame_t frame;
    CHECK(fsp_recv_frame(spare.fd, &frame) == 0 && frame.type == FSP_MSG_FILE_CHUNK,
          "bob receives first chunk");
    fsp_frame_free(&frame);
    CHECK(fsp_perm_set_level(alice_id, "/home/alice/roundtrip5.bin", FSP_LEVEL_PRIVATE) == 200,
          "alice revokes PUBLIC access mid-download");
    int revoked_seen = 0;
    for (int i = 0; i < 160; ++i) {
        if (fsp_recv_frame(spare.fd, &frame) != 0)
            break;
        if (frame.type == FSP_MSG_ERROR_RESP) {
            long long code = 0;
            if (fsp_json_get_int((const char*)frame.payload, "status", &code) == 0 && code == 403)
                revoked_seen = 1;
            fsp_frame_free(&frame);
            break;
        }
        CHECK(frame.type == FSP_MSG_FILE_CHUNK, "only chunk or 403 error expected");
        fsp_frame_free(&frame);
    }
    close_client(&spare);
    CHECK(revoked_seen == 1, "mid-download permission revocation stops stream with 403");
    return 0;
}

/* @covers: UC08, FR-3.1, NFR-A2, NFR-A3, NFR-G1, NFR-G6 */
static int test_nfr_g6_chunk_boundary_fuzz(void) {
    char id[65];
    uint8_t* data = calloc(1, 65536);
    uint8_t* payload = calloc(1, 88 + 65537);
    CHECK(data != NULL && payload != NULL, "allocate fuzz buffers");
    memset(data, 0x33, 65536);

    /* 1. Chunk sai thứ tự (gửi chunk_index=1 trước chunk_index=0) -> 400 + xóa .part */
    CHECK(begin(&alice, "fuzz_ooo.bin", 2u * 65536u, id) == 0, "begin out-of-order upload");
    make_chunk(payload, id, 1, 2, data, 65536);
    CHECK(fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88 + 65536) == 0 &&
              response(&alice, "FILE_CHUNK", 400, NULL, 0) == 0 && no_partial("fuzz_ooo.bin") == 0,
          "out-of-order chunk_index rejected 400 and unlinks .part");

    /* 2. Chunk trùng lặp (gửi chunk_index=0 hai lần liên tiếp) -> 400 + xóa .part */
    CHECK(begin(&alice, "fuzz_dup.bin", 2u * 65536u, id) == 0, "begin duplicate-chunk upload");
    make_chunk(payload, id, 0, 2, data, 65536);
    CHECK(fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88 + 65536) == 0,
          "send valid chunk 0");
    CHECK(fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88 + 65536) == 0 &&
              response(&alice, "FILE_CHUNK", 400, NULL, 0) == 0 && no_partial("fuzz_dup.bin") == 0,
          "duplicate chunk_index rejected 400 and unlinks .part");

    /* 3. chunk_size == 0 -> 400 + xóa .part */
    CHECK(begin(&alice, "fuzz_zero.bin", 16u, id) == 0, "begin zero-size chunk upload");
    make_chunk(payload, id, 0, 1, data, 0);
    CHECK(fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88) == 0 &&
              response(&alice, "FILE_CHUNK", 400, NULL, 0) == 0 && no_partial("fuzz_zero.bin") == 0,
          "chunk_size=0 rejected 400 and unlinks .part");

    /* 4. chunk_size == 65537 (> 64 KB) -> 400 + xóa .part */
    CHECK(begin(&alice, "fuzz_over64k.bin", 2u * 65536u, id) == 0, "begin >64KB chunk upload");
    make_chunk(payload, id, 0, 2, data, 65536);
    uint32_t over = htonl(65537u);
    memcpy(payload + 80, &over, 4);
    CHECK(fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88 + 65537) == 0 &&
              response(&alice, "FILE_CHUNK", 400, NULL, 0) == 0 &&
              no_partial("fuzz_over64k.bin") == 0,
          "chunk_size=65537 rejected 400 and unlinks .part");

    /* 5. payload_len lệch 88 + chunk_size (thiếu byte & dư byte) -> 400 + xóa .part */
    CHECK(begin(&alice, "fuzz_short.bin", 16u, id) == 0, "begin short payload_len upload");
    make_chunk(payload, id, 0, 1, data, 16);
    CHECK(fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88 + 10) == 0 &&
              response(&alice, "FILE_CHUNK", 400, NULL, 0) == 0 &&
              no_partial("fuzz_short.bin") == 0,
          "short payload_len (< 88 + chunk_size) rejected 400 and unlinks .part");

    CHECK(begin(&alice, "fuzz_extra.bin", 16u, id) == 0, "begin extra payload_len upload");
    make_chunk(payload, id, 0, 1, data, 16);
    payload[88 + 16] = 0xFF;
    CHECK(fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88 + 17) == 0 &&
              response(&alice, "FILE_CHUNK", 400, NULL, 0) == 0 &&
              no_partial("fuzz_extra.bin") == 0,
          "trailing payload_len (> 88 + chunk_size) rejected 400 and unlinks .part");

    /* 6. Sai transfer_id & header chunk cắt cụt < 88B -> 400 + xóa .part */
    CHECK(begin(&alice, "fuzz_badid.bin", 16u, id) == 0, "begin bad transfer_id upload");
    char wrong_id[65];
    snprintf(wrong_id, sizeof(wrong_id), "%s", id);
    wrong_id[0] = (wrong_id[0] == 'a') ? 'b' : 'a';
    make_chunk(payload, wrong_id, 0, 1, data, 16);
    CHECK(fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 88 + 16) == 0 &&
              response(&alice, "FILE_CHUNK", 400, NULL, 0) == 0 &&
              no_partial("fuzz_badid.bin") == 0,
          "wrong transfer_id rejected 400 and unlinks .part");

    CHECK(begin(&alice, "fuzz_trunchdr.bin", 16u, id) == 0, "begin truncated chunk hdr upload");
    CHECK(fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, 40) == 0 &&
              response(&alice, "FILE_CHUNK", 400, NULL, 0) == 0 &&
              no_partial("fuzz_trunchdr.bin") == 0,
          "truncated <88B chunk header rejected 400 and unlinks .part");

    free(data);
    free(payload);
    CHECK_NO_PART_FILES("storage/server_root/home/alice");
    return 0;
}

/* @covers: UC08, UC09, UC13, FR-6.7, NFR-E2 */
static int test_group_workspace_upload_inheritance(void) {
    CHECK(fsp_user_set_group(FSP_ADMIN_USER_ID, bob_id, alice_id) == 200,
          "move bob into alice group");
    char gpath[FSP_PATH_MAX] = {0};
    CHECK(fsp_vfs_prepare_group_workspace(alice_id, gpath) == 200 && gpath[0] != '\0',
          "prepare group workspace for alice/bob");

    char remote_file[FSP_PATH_MAX] = {0};
    snprintf(remote_file, sizeof(remote_file), "/groups/group_%u/team_doc.bin", alice_id);
    CHECK(create_source("gw_src.bin", 4096) == 0, "create source for group upload");
    CHECK(upload_source(&alice, remote_file, "gw_src.bin", 4096) == 0,
          "alice uploads into group workspace");

    fsp_path_meta_t meta;
    CHECK(fsp_perm_get_meta(remote_file, &meta) == 0 && meta.group_id == alice_id &&
              meta.sharing_level == FSP_LEVEL_SHARED && (meta.perm_bits & 0070u) == 0070u,
          "uploaded file inherits group workspace group_id, SHARED, and group bits");

    CHECK(download_to(&bob, remote_file, "gw_dst.bin", 4096) == 0 &&
              compare_files("gw_src.bin", "gw_dst.bin") == 0,
          "bob immediately downloads alice's uploaded file in group workspace");

    /* Outsider is denied 403 */
    uint32_t outsider_id = 0;
    CHECK(fsp_user_register("outsider_gw", "password123", NULL, &outsider_id) == 201,
          "register outsider");
    test_client outsider = {.fd = -1};
    CHECK(connect_client(&outsider, "outsider_gw") == 0, "login outsider");
    CHECK(request(&outsider, FSP_EV_FILE_DOWNLOAD_REQ, remote_file, NULL, 0, 403, NULL, 0) == 0,
          "outsider denied 403 downloading from group workspace");
    CHECK(request(&outsider, FSP_EV_AUTH_LOGOUT, NULL, NULL, 0, 200, NULL, 0) == 0,
          "logout outsider");
    close_client(&outsider);

    CHECK(fsp_user_set_group(FSP_ADMIN_USER_ID, bob_id, bob_id) == 200, "restore bob group");
    unlink("gw_src.bin");
    unlink("gw_dst.bin");
    return 0;
}

static int run_tests(int large) {
    if (large) {
        struct rusage before, after;
        CHECK(roundtrip(&alice, "warmup.bin", 10u * 1024 * 1024) == 0, "10 MB memory baseline");
        CHECK(getrusage(RUSAGE_SELF, &before) == 0, "measure baseline RSS");
        CHECK(roundtrip(&alice, "large.bin", 500u * 1024 * 1024) == 0, "500 MB real roundtrip");
        CHECK(getrusage(RUSAGE_SELF, &after) == 0, "measure large-file RSS");
        printf("[RSS] 10 MB file: %ld KiB; 500 MB file: %ld KiB (server and client combined)\n",
               before.ru_maxrss, after.ru_maxrss);
#ifndef FSP_TEST_UNDER_SANITIZER
        CHECK(after.ru_maxrss - before.ru_maxrss < 16384,
              "500 MB roundtrip keeps RSS O(1) (< 16 MiB delta)");
#endif
        CHECK_NO_PART_FILES("storage/server_root/home/alice");
        return 0;
    }
    int count = 0;
    RUN_TEST(test_roundtrips, count);
    RUN_TEST(test_corrupted_chunks, count);
    RUN_TEST(test_finish_and_no_overwrite, count);
    RUN_TEST(test_pending_and_duplicate_chunk, count);
    RUN_TEST(test_auth_permissions_and_paths, count);
    RUN_TEST(test_revocation_and_database_failure, count);
    RUN_TEST(test_vfs_conflicts, count);
    RUN_TEST(test_disconnect_logout_and_outer_crc, count);
    RUN_TEST(test_concurrent_transfers, count);
    RUN_TEST(test_adversarial_multichunk_and_download_edges, count);
    RUN_TEST(test_nfr_g6_chunk_boundary_fuzz, count);
    RUN_TEST(test_group_workspace_upload_inheritance, count);
    CHECK_NO_PART_FILES("storage/server_root/home/alice");
    printf("M3.3: %d integration test groups passed\n", count);
    return 0;
}

static int remove_entry(const char* path, const struct stat* st, int type, struct FTW* info) {
    (void)st;
    (void)type;
    (void)info;
    return remove(path);
}

int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    int fds_before = fsp_test_count_open_fds();
    int result = setup();
    if (!result)
        result = run_tests(argc == 2 && !strcmp(argv[1], "--large"));
    close_client(&alice);
    close_client(&bob);
    close_client(&spare);
    if (server) {
        fsp_server_request_stop(server);
        if (started)
            pthread_join(server_thread, NULL);
        fsp_server_destroy(server);
    }
    dispatcher_reset();
    fsp_session_destroy_all();
    fsp_user_db_destroy();
    fsp_perm_db_destroy();
    if (original_cwd[0] && chdir(original_cwd) != 0)
        result = 1;
    if (!strstr(fixture, "XXXXXX") && nftw(fixture, remove_entry, 16, FTW_DEPTH | FTW_PHYS) != 0)
        result = 1;
    CHECK_NO_FD_LEAK(fds_before);
    return result;
}
