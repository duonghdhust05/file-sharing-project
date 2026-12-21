#define _XOPEN_SOURCE 700

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "common/fsp_crc32.h"
#include "common/fsp_json.h"
#include "common/fsp_socket.h"
#include "server/fsp_auth_handler.h"
#include "server/fsp_perm.h"
#include "server/fsp_server.h"
#include "server/fsp_session.h"
#include "server/fsp_transfer.h"
#include "server/fsp_user.h"
#include "server/fsp_vfs.h"
#include "test_util.h"

typedef struct {
    int fd;
    char token[65];
} client_t;

static client_t alice = {-1, ""}, bob = {-1, ""}, spare = {-1, ""};
static uint32_t alice_id, bob_id;
static fsp_server_t* server;
static pthread_t server_thread;
static bool started;
static char fixture[] = "/tmp/fsp_folder_XXXXXX", saved_cwd[PATH_MAX];

static void close_client(client_t* c) {
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
}

static int receive_status(client_t* c, const char* event, int expected, char* out, size_t cap) {
    fsp_frame_t frame;
    CHECK(fsp_recv_frame(c->fd, &frame) == 0, "receive real response");
    long long status = 0;
    bool good = fsp_json_get_int((char*)frame.payload, "status", &status) == 0 &&
                status == expected && !strcmp(frame.event, event) &&
                frame.type == (expected < 400 ? FSP_MSG_EVENT_RESP : FSP_MSG_ERROR_RESP);
    if (!good)
        fprintf(stderr, "%s expected %d, got %s\n", event, expected, frame.payload);
    if (expected >= 400) {
        char error[256];
        good = good && fsp_json_get_str((char*)frame.payload, "error", error, sizeof(error)) == 0 &&
               error[0];
    }
    if (out) {
        if (frame.payload_len >= cap)
            good = false;
        else
            memcpy(out, frame.payload, frame.payload_len + 1);
    }
    fsp_frame_free(&frame);
    CHECK(good, "response event, type, status and meaningful error");
    return 0;
}

static int command(client_t* c, const char* event, const char* path, const char* body,
                   const char* id, long long size, int expected, char* out, size_t cap) {
    char fields[4096];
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
    size_t capacity = strlen(fields) + (body ? strlen(body) : 0) + 5;
    char* payload = malloc(capacity);
    CHECK(payload != NULL, "allocate bounded request");
    int n = snprintf(payload, capacity, "{%s}%s%s", fields, body ? "\n" : "", body ? body : "");
    int rc = fsp_send_frame(c->fd, FSP_MSG_EVENT_REQ, event, payload, (uint32_t)n);
    free(payload);
    CHECK(rc == 0, "send real FSP frame");
    return receive_status(c, event, expected, out, cap);
}

static int connect_as(client_t* c, const char* name) {
    close_client(c);
    c->fd = fsp_connect("127.0.0.1", fsp_server_port(server));
    CHECK(c->fd >= 0, "connect real TCP socket");
    struct timeval timeout = {10, 0};
    CHECK(setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0,
          "bound receive wait");
    char json[256], reply[1024];
    snprintf(json, sizeof(json), "{\"username\":\"%s\",\"password\":\"password123\"}", name);
    CHECK(fsp_send_frame(c->fd, FSP_MSG_EVENT_REQ, FSP_EV_AUTH_LOGIN, json,
                         (uint32_t)strlen(json)) == 0 &&
              receive_status(c, FSP_EV_AUTH_LOGIN, 200, reply, sizeof(reply)) == 0,
          "authenticate via real handler");
    CHECK(fsp_json_get_str(reply, "token", c->token, sizeof(c->token)) == 0, "extract real token");
    return 0;
}

static void* serve(void* arg) {
    fsp_server_run(arg);
    return NULL;
}

static int setup(void) {
    CHECK(getcwd(saved_cwd, sizeof(saved_cwd)) && mkdtemp(fixture) && chdir(fixture) == 0,
          "isolated fixture");
    CHECK(mkdir("storage", 0700) == 0 && fsp_user_db_init("storage/users.json") == 0 &&
              fsp_perm_db_init("storage/permissions.json") == 0 && fsp_session_init() == 0,
          "real databases");
    uint32_t admin;
    CHECK(fsp_user_register("admin", "password123", NULL, &admin) == 201 &&
              fsp_user_register("alice", "password123", NULL, &alice_id) == 201 &&
              fsp_user_register("bob", "password123", NULL, &bob_id) == 201 && alice_id != 1,
          "non-admin users");
    dispatcher_reset();
    fsp_auth_register_handlers();
    CHECK(fsp_vfs_register_handlers() == 0 && fsp_transfer_register_handlers() == 0,
          "production handlers");
    server = fsp_server_create(0, 32);
    CHECK(server != NULL, "ephemeral real server");
    fsp_server_set_verbose(server, 0);
    CHECK(pthread_create(&server_thread, NULL, serve, server) == 0, "accept thread");
    started = true;
    return connect_as(&alice, "alice") || connect_as(&bob, "bob");
}

/* @covers: UC10, FR-4.1, FR-4.2, NFR-E1 */
static int test_manifest_parser(void) {
    fsp_server_manifest_entry_t entries[8];
    size_t count = 99;
    CHECK(manifest_parse("d\ta\nd\ta/b\nf\ta/b/data\t65537\nf\tzero\t0\n", entries, 8, &count) ==
                  200 &&
              count == 4 && entries[0].is_dir && !strcmp(entries[2].path, "a/b/data") &&
              !entries[2].is_dir && entries[2].size == 65537 && entries[3].size == 0,
          "parse independent expected manifest");
    const struct {
        const char* text;
        fsp_status_t status;
    } bad[] = {{"d\t../escape", 403},
               {"f\t/absolute\t1", 403},
               {"d\ta/../../escape", 403},
               {"d\ta//b", 400},
               {"d\t.", 400},
               {"d\ta/", 400},
               {"d\ta\nd\ta", 400},
               {"f\ta\t1\nd\ta/b", 400},
               {"d\ta/b", 400},
               {"f\ta\t-1", 400},
               {"f\ta\t9223372036854775808", 400},
               {"f\ta\t1x", 400},
               {"f\ta\t", 400},
               {"x\ta", 400},
               {"d\ta\t0", 400},
               {"d\t", 400},
               {"d\ta\n\n", 400},
               {"f\tsecret.part\t1", 403},
               {"d\ta.part/b", 403}};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        count = 99;
        CHECK(manifest_parse(bad[i].text, entries, 8, &count) == bad[i].status && count == 0,
              "reject malformed manifest without publishing partial entries");
    }
    CHECK(manifest_parse("d\ta\nd\tb", entries, 1, &count) == 413 && count == 0, "capacity limit");
    CHECK(manifest_parse("", NULL, 0, &count) == 200 && count == 0, "empty folder");
    return 0;
}

static void encode64(void* out, uint64_t n) {
    uint32_t words[2] = {htonl((uint32_t)(n >> 32)), htonl((uint32_t)n)};
    memcpy(out, words, 8);
}

static uint64_t decode64(const void* p) {
    uint32_t words[2];
    memcpy(words, p, 8);
    return ((uint64_t)ntohl(words[0]) << 32) | ntohl(words[1]);
}

static int write_source(const char* path, size_t size, unsigned seed) {
    FILE* fp = fopen(path, "wb");
    CHECK(fp != NULL, "create real local source");
    uint8_t buffer[65536];
    for (size_t i = 0; i < sizeof(buffer); ++i)
        buffer[i] = (uint8_t)(i + seed * 17);
    int bad = 0;
    for (size_t left = size; left;) {
        size_t n = left > sizeof(buffer) ? sizeof(buffer) : left;
        if (fwrite(buffer, 1, n, fp) != n) {
            bad = 1;
            break;
        }
        left -= n;
    }
    int closed = fclose(fp);
    CHECK(!bad && !closed, "write source using bounded buffer");
    return 0;
}

static int compare_files(const char* one, const char* two) {
    FILE *a = fopen(one, "rb"), *b = fopen(two, "rb");
    int bad = !a || !b;
    uint8_t x[65536], y[65536];
    while (!bad) {
        size_t nx = fread(x, 1, sizeof(x), a), ny = fread(y, 1, sizeof(y), b);
        if (nx != ny || memcmp(x, y, nx) || ferror(a) || ferror(b)) {
            bad = 1;
            break;
        }
        if (!nx)
            break;
    }
    if (a && fclose(a))
        bad = 1;
    if (b && fclose(b))
        bad = 1;
    CHECK(!bad, "real files match byte for byte");
    return 0;
}

static int begin_file(client_t* c, const char* path, uint64_t size, char id[65]) {
    char reply[1024];
    CHECK(command(c, FSP_EV_FILE_UPLOAD_REQ, path, NULL, NULL, (long long)size, 200, reply,
                  sizeof(reply)) == 0,
          "negotiate per-file upload");
    CHECK(fsp_json_get_str(reply, "transfer_id", id, 65) == 0 && strlen(id) == 32,
          "file transfer ID");
    return 0;
}

static int upload_file(client_t* c, const char* source, const char* destination, uint64_t size) {
    char id[65];
    CHECK(begin_file(c, destination, size, id) == 0, "begin actual file upload");
    FILE* fp = fopen(source, "rb");
    CHECK(fp != NULL, "open local source");
    uint8_t payload[88 + 65536];
    uint64_t total = size / 65536 + (size % 65536 != 0);
    int bad = 0;
    for (uint64_t i = 0; i < total; ++i) {
        size_t n = fread(payload + 88, 1, 65536, fp);
        FileChunkHeader h = {0};
        memcpy(h.transfer_id, id, 33);
        encode64(&h.chunk_index, i);
        encode64(&h.total_chunks, total);
        h.chunk_size = htonl((uint32_t)n);
        h.chunk_crc = htonl(fsp_crc32(payload + 88, n));
        memcpy(payload, &h, 88);
        if (!n || ferror(fp) ||
            fsp_send_frame(c->fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, (uint32_t)(88 + n)) !=
                0) {
            bad = 1;
            break;
        }
    }
    int closed = fclose(fp);
    CHECK(!bad && !closed, "stream actual source bytes");
    return command(c, FSP_EV_FILE_UPLOAD_FINISH, NULL, NULL, id, 0, 201, NULL, 0);
}

static int download_file(client_t* c, const char* source, const char* destination, uint64_t size) {
    char reply[1024], id[65];
    CHECK(command(c, FSP_EV_FILE_DOWNLOAD_REQ, source, NULL, NULL, 0, 200, reply, sizeof(reply)) ==
                  0 &&
              fsp_json_get_str(reply, "transfer_id", id, sizeof(id)) == 0,
          "download negotiation");
    long long advertised = -1, total = -1;
    CHECK(fsp_json_get_int(reply, "size", &advertised) == 0 && (uint64_t)advertised == size &&
              fsp_json_get_int(reply, "total_chunks", &total) == 0 &&
              (uint64_t)total == size / 65536 + (size % 65536 != 0),
          "correct advertised size/count");
    FILE* fp = fopen(destination, "wb");
    CHECK(fp != NULL, "create real downloaded file");
    int bad = 0;
    uint64_t received = 0;
    for (long long i = 0; i < total; ++i) {
        fsp_frame_t frame;
        if (fsp_recv_frame(c->fd, &frame)) {
            bad = 1;
            break;
        }
        bool good = frame.type == FSP_MSG_FILE_CHUNK && frame.payload_len >= 88;
        if (good) {
            FileChunkHeader h;
            memcpy(&h, frame.payload, 88);
            uint32_t n = ntohl(h.chunk_size);
            good = !strncmp(h.transfer_id, id, sizeof(h.transfer_id)) &&
                   decode64(&h.chunk_index) == (uint64_t)i &&
                   decode64(&h.total_chunks) == (uint64_t)total && n > 0 && n <= 65536 &&
                   frame.payload_len == 88 + n &&
                   fsp_crc32(frame.payload + 88, n) == ntohl(h.chunk_crc) &&
                   fwrite(frame.payload + 88, 1, n, fp) == n;
            received += n;
        }
        fsp_frame_free(&frame);
        if (!good) {
            bad = 1;
            break;
        }
    }
    int closed = fclose(fp);
    CHECK(!bad && !closed && received == size, "downloaded chunk CRC/order/bytes");
    return 0;
}

/* @covers: UC10, UC11, FR-4.1, FR-4.2, FR-4.4, FR-6.2, NFR-A1 */
static int test_tree_roundtrip(void) {
    CHECK(mkdir("local", 0700) == 0 && mkdir("local/empty", 0700) == 0 &&
              mkdir("local/level1", 0700) == 0 && mkdir("local/level1/level2", 0700) == 0,
          "real three-level local tree including empty directory");
    char manifest[4096] = "d\tempty\nd\tlevel1\nd\tlevel1/level2\n";
    size_t used = strlen(manifest);
    for (int i = 0; i < 20; ++i) {
        size_t size = i == 19 ? 65537u : (size_t)i * 1024;
        char path[256];
        snprintf(path, sizeof(path), "local/level1/level2/f%02d.bin", i);
        CHECK(write_source(path, size, (unsigned)i) == 0, "create local source file");
        int n = snprintf(manifest + used, sizeof(manifest) - used,
                         "f\tlevel1/level2/f%02d.bin\t%zu\n", i, size);
        CHECK(n > 0 && (size_t)n < sizeof(manifest) - used, "fixture manifest fits");
        used += (size_t)n;
    }
    char reply[8192];
    CHECK(command(&alice, FSP_EV_FOLDER_UPLOAD_REQ, "tree", manifest, NULL, 0, 201, reply,
                  sizeof(reply)) == 0,
          "create complete directory tree before any file upload");
    long long directories;
    CHECK(fsp_json_get_int(reply, "dirs", &directories) == 0 && directories == 4,
          "root plus three descendant directories");
    CHECK(access("storage/server_root/home/alice/tree/level1/level2", F_OK) == 0 &&
              access("storage/server_root/home/alice/tree/level1/level2/f00.bin", F_OK) != 0,
          "phase one creates directories, not placeholder files");
    for (int i = 0; i < 20; ++i) {
        uint64_t size = i == 19 ? 65537u : (uint64_t)i * 1024;
        char source[256], remote[256], disk[512];
        snprintf(source, sizeof(source), "local/level1/level2/f%02d.bin", i);
        snprintf(remote, sizeof(remote), "/home/alice/tree/level1/level2/f%02d.bin", i);
        snprintf(disk, sizeof(disk), "storage/server_root%s", remote);
        CHECK(upload_file(&alice, source, remote, size) == 0 && compare_files(source, disk) == 0,
              "upload each manifest file with real M3.3 handlers");
        fsp_path_meta_t meta;
        CHECK(fsp_perm_get_meta(remote, &meta) == 0 && meta.owner_id == alice_id &&
                  meta.perm_bits == 0644 && meta.sharing_level == FSP_LEVEL_PRIVATE,
              "all 20 files have private creator metadata");
    }
    const char* dirs[] = {"tree", "tree/empty", "tree/level1", "tree/level1/level2"};
    for (size_t i = 0; i < 4; ++i) {
        char path[256];
        snprintf(path, sizeof(path), "/home/alice/%s", dirs[i]);
        fsp_path_meta_t meta;
        CHECK(fsp_perm_get_meta(path, &meta) == 0 && meta.perm_bits == 0755 &&
                  meta.sharing_level == FSP_LEVEL_PRIVATE && meta.owner_id == alice_id,
              "every directory has private creator metadata");
    }
    CHECK(command(&alice, FSP_EV_FOLDER_DOWNLOAD_REQ, "tree", NULL, NULL, 0, 200, reply,
                  sizeof(reply)) == 0,
          "download real recursive manifest");
    long long count, skipped;
    CHECK(fsp_json_get_int(reply, "count", &count) == 0 && count == 23 &&
              fsp_json_get_int(reply, "skipped", &skipped) == 0 && skipped == 0,
          "exact manifest count: 3 directories and 20 files");
    fsp_server_manifest_entry_t entries[32];
    size_t nentries;
    const char* body = strchr(reply, '\n');
    CHECK(body && manifest_parse(body + 1, entries, 32, &nentries) == 200 && nentries == 23,
          "parent-first returned manifest parses");
    CHECK(mkdir("download", 0700) == 0, "local download root");
    for (size_t i = 0; i < nentries; ++i) {
        char local[1024], remote[1024], source[1024];
        snprintf(local, sizeof(local), "download/%s", entries[i].path);
        snprintf(remote, sizeof(remote), "/home/alice/tree/%s", entries[i].path);
        snprintf(source, sizeof(source), "local/%s", entries[i].path);
        if (entries[i].is_dir)
            CHECK(mkdir(local, 0700) == 0, "reconstruct empty and nested directories");
        else
            CHECK(download_file(&alice, remote, local, entries[i].size) == 0 &&
                      compare_files(source, local) == 0,
                  "download each file matches original byte for byte");
    }
    CHECK(
        access("download/empty", F_OK) == 0 && access("download/level1/level2/f19.bin", F_OK) == 0,
        "complete reconstructed tree");
    return 0;
}

/* @covers: UC10, UC11, FR-4.2, FR-4.3, FR-6.1, NFR-E1, NFR-E2 */
static int test_tokens_errors_and_empty(void) {
    const char* events[] = {FSP_EV_FOLDER_UPLOAD_REQ, FSP_EV_FOLDER_DOWNLOAD_REQ};
    char saved[65];
    snprintf(saved, sizeof(saved), "%s", alice.token);
    for (size_t i = 0; i < 2; ++i) {
        alice.token[0] = '\0';
        CHECK(command(&alice, events[i], "bad", "", NULL, 0, 401, NULL, 0) == 0, "missing token");
        snprintf(alice.token, sizeof(alice.token), "forged");
        CHECK(command(&alice, events[i], "bad", NULL, NULL, 0, 401, NULL, 0) == 0, "forged token");
        snprintf(alice.token, sizeof(alice.token), "%s", saved);
    }
    CHECK(
        command(&bob, FSP_EV_FOLDER_UPLOAD_REQ, "/home/alice/no", "", NULL, 0, 403, NULL, 0) == 0 &&
            command(&bob, FSP_EV_FOLDER_DOWNLOAD_REQ, "/home/alice/tree", NULL, NULL, 0, 403, NULL,
                    0) == 0,
        "private parent WRITE and private root READ enforced");
    CHECK(command(&alice, FSP_EV_FOLDER_UPLOAD_REQ, "tree", "", NULL, 0, 409, NULL, 0) == 0 &&
              command(&alice, FSP_EV_FOLDER_DOWNLOAD_REQ, "missing", NULL, NULL, 0, 404, NULL, 0) ==
                  0,
          "existing target and missing source");
    const char* bad[] = {"d\t../outside", "d\t/absolute", "d\ta\nf\ta/../../evil\t1"};
    for (size_t i = 0; i < 3; ++i) {
        CHECK(command(&alice, FSP_EV_FOLDER_UPLOAD_REQ, "invalid", bad[i], NULL, 0, 403, NULL, 0) ==
                      0 &&
                  access("storage/server_root/home/alice/invalid", F_OK) != 0,
              "entire invalid manifest rejected before creating anything");
    }
    CHECK(command(&alice, FSP_EV_FOLDER_UPLOAD_REQ, "../../../../escape", "", NULL, 0, 403, NULL,
                  0) == 0,
          "destination traversal");
    CHECK(
        mkdir("outside", 0700) == 0 && symlink("../../outside", "storage/server_root/escape") == 0,
        "outside symlink fixture");
    CHECK(
        command(&alice, FSP_EV_FOLDER_UPLOAD_REQ, "/escape/new", "", NULL, 0, 403, NULL, 0) == 0 &&
            command(&alice, FSP_EV_FOLDER_DOWNLOAD_REQ, "/escape", NULL, NULL, 0, 403, NULL, 0) ==
                0 &&
            access("outside/new", F_OK) != 0,
        "both directions reject symlink escape");
    char reply[1024];
    CHECK(command(&alice, FSP_EV_FOLDER_UPLOAD_REQ, "empty", "", NULL, 0, 201, NULL, 0) == 0 &&
              command(&alice, FSP_EV_FOLDER_DOWNLOAD_REQ, "empty", NULL, NULL, 0, 200, reply,
                      sizeof(reply)) == 0,
          "empty folder in both directions");
    long long count;
    CHECK(fsp_json_get_int(reply, "count", &count) == 0 && count == 0, "empty manifest count");
    CHECK(connect_as(&spare, "alice") == 0 &&
              command(&spare, FSP_EV_AUTH_LOGOUT, NULL, NULL, NULL, 0, 200, NULL, 0) == 0,
          "logout real session");
    for (size_t i = 0; i < 2; ++i)
        CHECK(command(&spare, events[i], "loggedout", NULL, NULL, 0, 401, NULL, 0) == 0,
              "logged-out token");
    close_client(&spare);
    return 0;
}

/* @covers: UC11, FR-4.3, FR-6.1, NFR-E1, NFR-E2 */
static int test_filtered_manifest(void) {
    CHECK(fsp_perm_set_recursive(alice_id, "/home/alice/tree", 0755, FSP_LEVEL_PUBLIC, true) == 200,
          "make tree readable");
    const char* secret = "/home/alice/tree/level1/level2/f00.bin";
    CHECK(fsp_perm_set_level(alice_id, secret, FSP_LEVEL_PRIVATE) == 200 &&
              fsp_perm_chmod(alice_id, secret, 0666) == 200 &&
              fsp_perm_set_level(alice_id, "/home/alice/tree/empty", FSP_LEVEL_PRIVATE) == 200,
          "private file 0666 and private subtree");
    CHECK(symlink("f01.bin", "storage/server_root/home/alice/tree/level1/level2/link") == 0 &&
              write_source("storage/server_root/home/alice/tree/unfinished.part", 1, 0) == 0,
          "symlink and .part fixtures");
    char reply[8192];
    CHECK(command(&bob, FSP_EV_FOLDER_DOWNLOAD_REQ, "/home/alice/tree", NULL, NULL, 0, 200, reply,
                  sizeof(reply)) == 0,
          "shared root with mixed child permissions");
    long long count, skipped;
    CHECK(fsp_json_get_int(reply, "count", &count) == 0 && count == 21 &&
              fsp_json_get_int(reply, "skipped", &skipped) == 0 && skipped == 2 &&
              !strstr(reply, "f00.bin") && !strstr(reply, "empty") && !strstr(reply, "link") &&
              !strstr(reply, ".part") && strstr(reply, "f01.bin"),
          "no private names, correct skipped count");
    CHECK(command(&bob, FSP_EV_FILE_DOWNLOAD_REQ, secret, NULL, NULL, 0, 403, NULL, 0) == 0,
          "direct download also refuses PRIVATE 0666");
    CHECK(unlink("storage/server_root/home/alice/tree/unfinished.part") == 0,
          "remove fixture partial file");
    return 0;
}

/* @covers: UC10, FR-4.2, FR-6.2, NFR-A3, NFR-D1 */
static int test_phase_one_rollback(void) {
    char body[1024] = "d\tcreated\nd\t";
    size_t prefix = strlen(body);
    memset(body + prefix, 'x', 300);
    body[prefix + 300] = '\0'; /* exceeds NAME_MAX, after a valid first directory */
    CHECK(command(&alice, FSP_EV_FOLDER_UPLOAD_REQ, "rollback", body, NULL, 0, 400, NULL, 0) == 0 &&
              access("storage/server_root/home/alice/rollback", F_OK) != 0,
          "filesystem failure rolls back all earlier directories");
    fsp_path_meta_t meta;
    CHECK(fsp_perm_get_meta("/home/alice/rollback", &meta) != 0 &&
              fsp_perm_get_meta("/home/alice/rollback/created", &meta) != 0,
          "rollback removes metadata");
    CHECK(mkdir("storage/permissions.json.tmp", 0700) == 0, "block actual DB save");
    int failed =
        command(&alice, FSP_EV_FOLDER_UPLOAD_REQ, "dbfail", "d\tchild", NULL, 0, 500, NULL, 0);
    int restored = rmdir("storage/permissions.json.tmp");
    CHECK(!failed && !restored && access("storage/server_root/home/alice/dbfail", F_OK) != 0 &&
              fsp_perm_get_meta("/home/alice/dbfail", &meta) != 0,
          "DB failure leaves no incomplete root");
    return 0;
}

/* @covers: UC10, FR-4.2, FR-3.3, FR-3.4, NFR-A2, NFR-A3, NFR-D1 */
static int test_folder_file_failures(void) {
    CHECK(
        command(&alice, FSP_EV_FOLDER_UPLOAD_REQ, "fault", "f\tgood\t1024\nf\tbroken\t1", NULL, 0,
                201, NULL, 0) == 0 &&
            upload_file(&alice, "local/level1/level2/f01.bin", "/home/alice/fault/good", 1024) == 0,
        "completed sibling before failure");
    char id[65];
    CHECK(begin_file(&alice, "fault/broken", 1, id) == 0, "begin file in folder");
    uint8_t payload[89] = {0};
    FileChunkHeader header = {0};
    memcpy(header.transfer_id, id, 33);
    encode64(&header.total_chunks, 1);
    header.chunk_size = htonl(1);
    uint8_t original = 42;
    header.chunk_crc = htonl(fsp_crc32(&original, 1));
    memcpy(payload, &header, 88);
    payload[88] = original ^ 1;
    CHECK(
        fsp_send_frame(alice.fd, FSP_MSG_FILE_CHUNK, "FILE_CHUNK", payload, sizeof(payload)) == 0 &&
            receive_status(&alice, "FILE_CHUNK", 400, NULL, 0) == 0 &&
            access("storage/server_root/home/alice/fault/broken.part", F_OK) != 0 &&
            access("storage/server_root/home/alice/fault/broken", F_OK) != 0 &&
            access("storage/server_root/home/alice/fault/good", F_OK) == 0,
        "bad CRC cleans failed file but preserves completed sibling");
    CHECK(connect_as(&spare, "alice") == 0 && begin_file(&spare, "fault/disconnect", 1, id) == 0,
          "begin another folder file then disconnect");
    close_client(&spare);
    for (int i = 0; i < 100; ++i) {
        if (access("storage/server_root/home/alice/fault/disconnect.part", F_OK) != 0)
            return 0;
        struct timespec delay = {0, 10000000};
        nanosleep(&delay, NULL);
    }
    fprintf(stderr, "[FAIL] orphan .part after disconnect\n");
    return 1;
}

/* @covers: UC11, FR-4.1, NFR-B2 */
static int test_manifest_bounds(void) {
    char tiny[4] = "old";
    size_t count = 99, skipped = 99;
    CHECK(manifest_build(alice_id, "/", "/home/alice/tree", tiny, sizeof(tiny), &count, &skipped) ==
                  413 &&
              tiny[0] == '\0' && count == 0 && skipped == 0,
          "bounded output, no truncated success");
    char* many = calloc(32768, 1);
    fsp_server_manifest_entry_t* entries = calloc(FSP_MANIFEST_MAX_ENTRIES, sizeof(*entries));
    CHECK(many && entries, "allocate bounded test data");
    size_t used = 0;
    for (size_t i = 0; i <= FSP_MANIFEST_MAX_ENTRIES; ++i)
        used += (size_t)snprintf(many + used, 32768 - used, "d\td%zu\n", i);
    fsp_status_t status = manifest_parse(many, entries, FSP_MANIFEST_MAX_ENTRIES, &count);
    free(entries);
    free(many);
    CHECK(status == 413 && count == 0, "reject over 1024 entries");
    return 0;
}

typedef struct {
    int index, result;
} job_t;
static pthread_mutex_t gate_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate_condition = PTHREAD_COND_INITIALIZER;
static size_t ready;
static bool go;

static void* folder_worker(void* arg) {
    job_t* job = arg;
    client_t c = {-1, ""};
    job->result = connect_as(&c, "alice");
    pthread_mutex_lock(&gate_lock);
    ++ready;
    pthread_cond_broadcast(&gate_condition);
    while (!go)
        pthread_cond_wait(&gate_condition, &gate_lock);
    pthread_mutex_unlock(&gate_lock);
    char root[128], remote[256], downloaded[128], reply[1024];
    snprintf(root, sizeof(root), "/home/alice/client%d", job->index);
    snprintf(remote, sizeof(remote), "%s/sub/file", root);
    snprintf(downloaded, sizeof(downloaded), "concurrent-download%d", job->index);
    if (!job->result)
        job->result = command(&c, FSP_EV_FOLDER_UPLOAD_REQ, root, "d\tsub\nf\tsub/file\t1024", NULL,
                              0, 201, NULL, 0) ||
                      upload_file(&c, "local/level1/level2/f01.bin", remote, 1024) ||
                      command(&c, FSP_EV_FOLDER_DOWNLOAD_REQ, root, NULL, NULL, 0, 200, reply,
                              sizeof(reply)) ||
                      download_file(&c, remote, downloaded, 1024) ||
                      compare_files("local/level1/level2/f01.bin", downloaded);
    close_client(&c);
    return NULL;
}

/* @covers: UC10, UC11, FR-4.4, NFR-C1, NFR-C3 */
static int test_five_clients(void) {
    pthread_t threads[5];
    job_t jobs[5] = {{0}};
    size_t count = 0;
    for (; count < 5; ++count) {
        jobs[count].index = (int)count;
        if (pthread_create(&threads[count], NULL, folder_worker, &jobs[count]))
            break;
    }
    pthread_mutex_lock(&gate_lock);
    while (ready < count)
        pthread_cond_wait(&gate_condition, &gate_lock);
    bool overlapping = fsp_server_active_clients(server) >= 7;
    go = true;
    pthread_cond_broadcast(&gate_condition);
    pthread_mutex_unlock(&gate_lock);
    for (size_t i = 0; i < count; ++i)
        pthread_join(threads[i], NULL);
    CHECK(count == 5 && overlapping, "five authenticated connections truly overlap");
    for (size_t i = 0; i < count; ++i)
        CHECK(jobs[i].result == 0, "five independent folder roundtrips");
    return 0;
}

/* @covers: UC10, FR-4.2, NFR-A4 */
static int test_sticky_and_split_frames(void) {
    char json[256], pwd[128];
    snprintf(json, sizeof(json), "{\"token\":\"%s\",\"path\":\"packed\"}\nd\tchild", alice.token);
    snprintf(pwd, sizeof(pwd), "{\"token\":\"%s\"}", alice.token);
    uint8_t wire[1024];
    int first = fsp_pack_frame(FSP_MSG_EVENT_REQ, FSP_EV_FOLDER_UPLOAD_REQ, json,
                               (uint32_t)strlen(json), wire, sizeof(wire));
    CHECK(first > 0, "pack multiline folder request");
    int second = fsp_pack_frame(FSP_MSG_EVENT_REQ, FSP_EV_DIR_PWD, pwd, (uint32_t)strlen(pwd),
                                wire + first, sizeof(wire) - (size_t)first);
    CHECK(second > 0 && send_exact(alice.fd, wire, (size_t)(first + second)) == 0 &&
              receive_status(&alice, FSP_EV_FOLDER_UPLOAD_REQ, 201, NULL, 0) == 0 &&
              receive_status(&alice, FSP_EV_DIR_PWD, 200, NULL, 0) == 0,
          "two frames in a single buffer remain separate");
    snprintf(json, sizeof(json), "{\"token\":\"%s\",\"path\":\"split\"}\nd\tchild", alice.token);
    int n = fsp_pack_frame(FSP_MSG_EVENT_REQ, FSP_EV_FOLDER_UPLOAD_REQ, json,
                           (uint32_t)strlen(json), wire, sizeof(wire));
    CHECK(n > 0, "pack split request");
    for (int i = 0; i < n; ++i)
        CHECK(send_exact(alice.fd, wire + i, 1) == 0, "deliver frame one byte at a time");
    CHECK(receive_status(&alice, FSP_EV_FOLDER_UPLOAD_REQ, 201, NULL, 0) == 0 &&
              access("storage/server_root/home/alice/split/child", F_OK) == 0 &&
              access("storage/server_root/home/alice/packed/child", F_OK) == 0,
          "both manifests created the actual intended directory");
    return 0;
}

static int fd_count(void) {
    DIR* d = opendir("/proc/self/fd");
    if (!d)
        return -1;
    int n = 0;
    struct dirent* e;
    while ((e = readdir(d)))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
            ++n;
    closedir(d);
    return n;
}

static int no_parts(const char* path, const struct stat* st, int type, struct FTW* info) {
    (void)st;
    (void)info;
    size_t n = strlen(path);
    return type == FTW_F && n >= 5 && !strcmp(path + n - 5, ".part") ? 1 : 0;
}

static int run_tests(void) {
    int (*tests[])(void) = {
        test_manifest_parser,   test_tree_roundtrip,     test_tokens_errors_and_empty,
        test_filtered_manifest, test_phase_one_rollback, test_folder_file_failures,
        test_manifest_bounds,   test_five_clients,       test_sticky_and_split_frames};
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        int before = fd_count();
        printf("[TEST] folder group %zu\n", i + 1);
        fflush(stdout);
        CHECK(tests[i]() == 0, "folder test group");
        for (int attempt = 0; before >= 0 && fd_count() != before && attempt < 100; ++attempt) {
            struct timespec delay = {0, 10000000};
            nanosleep(&delay, NULL);
        }
        CHECK(before < 0 || fd_count() == before, "no socket/file descriptor leak");
        CHECK(nftw("storage/server_root", no_parts, 16, FTW_PHYS) == 0,
              "no leftover .part anywhere in tree");
    }
    return 0;
}

static int remove_entry(const char* path, const struct stat* st, int type, struct FTW* info) {
    (void)st;
    (void)type;
    (void)info;
    return remove(path);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    int result = setup();
    if (!result)
        result = run_tests();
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
    if (saved_cwd[0] && chdir(saved_cwd))
        result = 1;
    if (!strstr(fixture, "XXXXXX") && nftw(fixture, remove_entry, 16, FTW_DEPTH | FTW_PHYS))
        result = 1;
    return result;
}
