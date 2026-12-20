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
#include "server/fsp_search.h"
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

static client_t alice = {-1, ""}, bob = {-1, ""}, guest = {-1, ""};
static uint32_t admin_id, alice_id, bob_id, guest_id;
static fsp_server_t* server;
static pthread_t server_thread;
static bool started;
static char fixture[] = "/tmp/fsp_search_XXXXXX", saved_cwd[PATH_MAX];
static const char* private_path = "/home/alice/private/Report.PDF";
static const char* public_path = "/home/alice/private/Shared_Report.pDf";
static const char* team_path = "/home/alice/private/Team_Report.txt";
static const char* public_bytes = "shared-content\n";

static void close_client(client_t* c) {
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
}

static int receive_status(client_t* c, const char* event, int expected, char* out, size_t cap) {
    fsp_frame_t frame;
    CHECK(fsp_recv_frame(c->fd, &frame) == 0, "receive real response frame");
    long long status = -1;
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
    CHECK(good, "response type, event, status and useful error text");
    return 0;
}

static int exchange(client_t* c, const char* event, const char* json, int expected, char* out,
                    size_t cap) {
    CHECK(fsp_send_frame(c->fd, FSP_MSG_EVENT_REQ, event, json, (uint32_t)strlen(json)) == 0,
          "send real framed request");
    return receive_status(c, event, expected, out, cap);
}

static int query(client_t* c, const char* keyword, const char* ext, int expected, char* out,
                 size_t cap) {
    char fields[8192], json[8200];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    if (c->token[0])
        fsp_jf_str(&jf, "token", c->token);
    if (keyword)
        fsp_jf_str(&jf, "keyword", keyword);
    if (ext)
        fsp_jf_str(&jf, "ext", ext);
    CHECK(!jf.overflow, "query fields fit");
    snprintf(json, sizeof(json), "{%s}", fields);
    return exchange(c, FSP_EV_SEARCH_QUERY, json, expected, out, cap);
}

static int connect_as(client_t* c, const char* name) {
    close_client(c);
    c->fd = fsp_connect("127.0.0.1", fsp_server_port(server));
    CHECK(c->fd >= 0, "real TCP connection");
    struct timeval timeout = {10, 0};
    CHECK(setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0,
          "bounded socket receive");
    char json[256], reply[1024];
    snprintf(json, sizeof(json), "{\"username\":\"%s\",\"password\":\"password123\"}", name);
    CHECK(exchange(c, FSP_EV_AUTH_LOGIN, json, 200, reply, sizeof(reply)) == 0 &&
              fsp_json_get_str(reply, "token", c->token, sizeof(c->token)) == 0,
          "real login");
    return 0;
}

static int create_entry(const char* path, bool dir, uint32_t owner, uint16_t bits,
                        fsp_sharing_level_t level, const char* bytes) {
    char disk[PATH_MAX];
    int n = snprintf(disk, sizeof(disk), "storage/server_root%s", path);
    CHECK(n > 0 && (size_t)n < sizeof(disk), "fixture path fits");
    if (dir) {
        CHECK(mkdir(disk, 0700) == 0, "create actual directory");
    } else {
        FILE* fp = fopen(disk, "wb");
        CHECK(fp != NULL, "create actual file");
        size_t length = strlen(bytes);
        int bad = fwrite(bytes, 1, length, fp) != length;
        int closed = fclose(fp);
        CHECK(!bad && !closed, "write and close actual fixture bytes");
    }
    return owner ? (fsp_perm_register(path, owner, bits, level) != 201) : 0;
}

static void* serve(void* arg) {
    fsp_server_run(arg);
    return NULL;
}

static int setup(void) {
    CHECK(getcwd(saved_cwd, sizeof(saved_cwd)) && mkdtemp(fixture) && chdir(fixture) == 0,
          "isolated temp storage");
    CHECK(mkdir("storage", 0700) == 0 && fsp_user_db_init("storage/users.json") == 0 &&
              fsp_perm_db_init("storage/permissions.json") == 0 && fsp_session_init() == 0,
          "initialize actual user/session/permission modules");
    CHECK(fsp_user_register("admin", "password123", NULL, &admin_id) == 201 &&
              fsp_user_register("alice", "password123", NULL, &alice_id) == 201 &&
              fsp_user_register("bob", "password123", NULL, &bob_id) == 201 &&
              fsp_user_register("guest", "password123", NULL, &guest_id) == 201 && alice_id != 1,
          "non-admin users for access tests");
    char home[FSP_PATH_MAX];
    CHECK(fsp_vfs_prepare_home(alice_id, home) == 200 &&
              fsp_vfs_prepare_home(bob_id, home) == 200 &&
              fsp_vfs_prepare_home(guest_id, home) == 200,
          "actual homes and default permissions");
    CHECK(
        create_entry("/home/alice/private", true, alice_id, 0755, FSP_LEVEL_PRIVATE, "") == 0 &&
            create_entry(private_path, false, alice_id, 0666, FSP_LEVEL_PRIVATE, "private\n") ==
                0 &&
            create_entry(public_path, false, alice_id, 0644, FSP_LEVEL_PUBLIC, public_bytes) == 0 &&
            create_entry(team_path, false, alice_id, 0644, FSP_LEVEL_SHARED, "team\n") == 0 &&
            fsp_perm_grant(alice_id, team_path, bob_id, FSP_ACCESS_READ) == 200,
        "private, public and ACL-shared files in a private parent");
    CHECK(create_entry("/home/bob/Own_Report.txt", false, bob_id, 0644, FSP_LEVEL_PRIVATE,
                       "bob\n") == 0 &&
              create_entry("/home/alice/private/archive.Report.TAR.GZ", false, alice_id, 0644,
                           FSP_LEVEL_PUBLIC, "archive") == 0 &&
              create_entry("/home/alice/private/literal.*.txt", false, alice_id, 0644,
                           FSP_LEVEL_PUBLIC, "literal") == 0 &&
              create_entry("/home/alice/private/notpdf", false, alice_id, 0644, FSP_LEVEL_PUBLIC,
                           "suffix") == 0,
          "name and extension fixtures");
    CHECK(create_entry("/home/alice/private/ReportDirectory", true, alice_id, 0755,
                       FSP_LEVEL_PUBLIC, "") == 0 &&
              create_entry("/home/alice/private/Orphan_Report.txt", false, 0, 0644,
                           FSP_LEVEL_PUBLIC, "orphan") == 0 &&
              create_entry("/home/alice/private/Report.txt.part", false, alice_id, 0644,
                           FSP_LEVEL_PUBLIC, "partial") == 0 &&
              create_entry("/home/alice/private/Reserved.part", true, alice_id, 0755,
                           FSP_LEVEL_PUBLIC, "") == 0 &&
              create_entry("/home/alice/private/Reserved.part/Report.txt", false, alice_id, 0644,
                           FSP_LEVEL_PUBLIC, "partial subtree") == 0 &&
              create_entry("/home/alice/private/Bad\tReport.txt", false, alice_id, 0644,
                           FSP_LEVEL_PUBLIC, "unsafe TSV") == 0,
          "entries excluded from search");
    CHECK(mkdir("outside", 0700) == 0, "outside sandbox directory");
    FILE* outside = fopen("outside/Outside_Report.txt", "wb");
    CHECK(outside != NULL && fclose(outside) == 0, "outside sentinel file");
    char outside_dir[PATH_MAX], outside_file[PATH_MAX];
    int n = snprintf(outside_dir, sizeof(outside_dir), "%s/outside", fixture);
    CHECK(n > 0 && (size_t)n < sizeof(outside_dir), "outside directory path fits");
    n = snprintf(outside_file, sizeof(outside_file), "%s/outside/Outside_Report.txt", fixture);
    CHECK(n > 0 && (size_t)n < sizeof(outside_file), "outside file path fits");
    CHECK(
        symlink(outside_dir, "storage/server_root/escape") == 0 &&
            symlink(outside_file,
                    "storage/server_root/home/alice/private/Outside_Link_Report.txt") == 0 &&
            symlink("Report.PDF", "storage/server_root/home/alice/private/Link_Report.pdf") == 0 &&
            symlink(".", "storage/server_root/home/alice/private/loop") == 0 &&
            fsp_perm_register("/escape/Outside_Report.txt", alice_id, 0644, FSP_LEVEL_PUBLIC) ==
                201 &&
            fsp_perm_register("/home/alice/private/Link_Report.pdf", alice_id, 0644,
                              FSP_LEVEL_PUBLIC) == 201,
        "real symlinks, including a potential alias permission bypass and cycle");
    CHECK(mkfifo("storage/server_root/home/alice/private/Pipe_Report.txt", 0600) == 0 &&
              fsp_perm_register("/home/alice/private/Pipe_Report.txt", alice_id, 0644,
                                FSP_LEVEL_PUBLIC) == 201,
          "nonregular file must not be opened/read");
    dispatcher_reset();
    fsp_auth_register_handlers();
    CHECK(fsp_vfs_register_handlers() == 0 && fsp_transfer_register_handlers() == 0 &&
              fsp_search_register_handlers() == 0 && dispatcher_has(FSP_EV_SEARCH_QUERY),
          "register real production handlers");
    server = fsp_server_create(0, 32);
    CHECK(server != NULL, "real server on ephemeral port");
    fsp_server_set_verbose(server, 0);
    CHECK(pthread_create(&server_thread, NULL, serve, server) == 0, "accept thread");
    started = true;
    return connect_as(&alice, "alice") || connect_as(&bob, "bob") || connect_as(&guest, "guest");
}

/* @covers: UC12, FR-5.1, FR-5.2, FR-5.3, FR-6.1, NFR-E2 */
static int test_matching_and_permissions(void) {
    fsp_search_result_t results[100];
    size_t count = 99;
    CHECK(search_by_name(alice_id, "rEpOrT", ".pDf", results, 100, &count) == 200 && count == 2,
          "case-insensitive substring and extension");
    for (size_t i = 0; i < count; ++i) {
        CHECK(!strcmp(results[i].path, private_path) || !strcmp(results[i].path, public_path),
              "only the two expected regular PDF files");
        struct stat st;
        char disk[PATH_MAX];
        int n = snprintf(disk, sizeof(disk), "storage/server_root%.*s", FSP_PATH_MAX - 1,
                         results[i].path);
        CHECK(n > 0 && (size_t)n < sizeof(disk), "returned disk path fits");
        CHECK(stat(disk, &st) == 0 && results[i].size == (uint64_t)st.st_size &&
                  results[i].owner_id == alice_id,
              "size and owner match actual disk and M2 data");
    }
    CHECK(search_by_name(bob_id, "report", "pdf", results, 100, &count) == 200 && count == 1 &&
              !strcmp(results[0].path, public_path),
          "shared file is found through private parents");
    CHECK(search_by_name(alice_id, "private", NULL, results, 100, &count) == 200 && count == 0,
          "match file basename, not parent directory name or file contents");
    CHECK(search_by_name(alice_id, "report", ".tar.gz", results, 100, &count) == 200 &&
              count == 1 && strstr(results[0].path, "archive.Report.TAR.GZ"),
          "multi-part case-insensitive extension");
    CHECK(search_by_name(alice_id, "not", "pdf", results, 100, &count) == 200 && count == 0,
          "extension filter requires a dot boundary");
    CHECK(search_by_name(alice_id, ".*", NULL, results, 100, &count) == 200 && count == 1 &&
              strstr(results[0].path, "literal.*.txt"),
          "keyword is literal text, not a regular expression");
    const uint32_t users[] = {alice_id, bob_id, guest_id, admin_id};
    const size_t expected[] = {4, 4, 2, 2}; /* first user id=1 has no Admin override */
    for (size_t i = 0; i < 4; ++i)
        CHECK(search_by_name(users[i], "report", "", results, 100, &count) == 200 &&
                  count == expected[i],
              "owner, PRIVATE, PUBLIC, ACL and unregistered-file filtering");
    CHECK(search_by_name(bob_id, "Report", ".txt", results, 100, &count) == 200 && count == 2,
          "Bob sees ACL shared file plus his own private file");
    CHECK(fsp_perm_revoke(alice_id, team_path, bob_id) == 200 &&
              search_by_name(bob_id, "Report", ".txt", results, 100, &count) == 200 && count == 1 &&
              !strcmp(results[0].path, "/home/bob/Own_Report.txt") &&
              fsp_perm_grant(alice_id, team_path, bob_id, FSP_ACCESS_READ) == 200,
          "revoked permission disappears from the next search");
    return 0;
}

/* @covers: UC12, FR-5.1, FR-5.3, NFR-E1, NFR-E2 */
static int test_bounds_and_failures(void) {
    struct {
        uint64_t before;
        fsp_search_result_t result[1];
        uint64_t after;
    } guarded = {12345, {{"", 0, 0}}, 67890};
    size_t count = 99;
    CHECK(search_by_name(alice_id, "report", NULL, guarded.result, 1, &count) == 200 &&
              count == 1 && guarded.before == 12345 && guarded.after == 67890,
          "caller capacity and canaries");
    CHECK(search_by_name(alice_id, "report", NULL, NULL, 0, &count) == 200 && count == 0,
          "zero capacity");
    CHECK(
        search_by_name(UINT32_MAX, "report", NULL, guarded.result, 1, &count) == 403 && count == 0,
        "unknown user fails closed");
    CHECK(search_by_name(alice_id, "", NULL, guarded.result, 1, &count) == 400 && count == 0 &&
              search_by_name(alice_id, NULL, NULL, guarded.result, 1, &count) == 400 &&
              search_by_name(alice_id, "report", NULL, NULL, 1, &count) == 400 &&
              search_by_name(alice_id, "report", NULL, guarded.result, 1, NULL) == 400,
          "invalid arguments");
    char too_long[FSP_PATH_MAX + 1];
    memset(too_long, 'x', sizeof(too_long) - 1);
    too_long[sizeof(too_long) - 1] = '\0';
    CHECK(search_by_name(alice_id, too_long, NULL, guarded.result, 1, &count) == 400 &&
              search_by_name(alice_id, "report", too_long, guarded.result, 1, &count) == 400 &&
              search_by_name(alice_id, "bad\tquery", NULL, guarded.result, 1, &count) == 400,
          "input length and TSV control-byte limits");
    CHECK(search_by_name(alice_id, "../../../../etc/passwd", NULL, guarded.result, 1, &count) ==
                  200 &&
              count == 0,
          "search text never becomes a filesystem path");
    CHECK(mkdir("storage/server_root/no_read", 0000) == 0, "real directory read failure");
    /* Use a nonmatching query to force a full walk instead of the result cap. */
    fsp_status_t status =
        search_by_name(alice_id, "no-match-anywhere", NULL, guarded.result, 1, &count);
    int restored = chmod("storage/server_root/no_read", 0700);
    CHECK(restored == 0 && status == 403 && count == 0,
          "filesystem access error is surfaced, not silently ignored");
    CHECK(rmdir("storage/server_root/no_read") == 0, "remove failure fixture");
    return 0;
}

static int check_count(const char* reply, long long expected) {
    long long count = -1;
    CHECK(fsp_json_get_int(reply, "count", &count) == 0 && count == expected, "exact result count");
    const char* p = strchr(reply, '\n');
    CHECK(p != NULL, "TSV body present even when empty");
    size_t rows = 0;
    for (++p; *p; ++p)
        if (*p == '\n')
            ++rows;
    CHECK(rows == (size_t)expected, "header count matches actual TSV rows");
    return 0;
}

/* @covers: UC12, UC09, FR-5.3, FR-5.4, NFR-A1, NFR-E2 */
static int test_network_and_download(void) {
    char reply[4096];
    CHECK(
        query(&bob, "report", ".PDF", 200, reply, sizeof(reply)) == 0 && check_count(reply, 1) == 0,
        "real search response");
    char expected[1024];
    snprintf(expected, sizeof(expected), "%s\t%zu\t%s\n", public_path, strlen(public_bytes),
             "alice");
    CHECK(strstr(reply, expected) && !strstr(reply, "\n/home/alice/private/Report.PDF\t") &&
              !strstr(reply, "Link_Report") && !strstr(reply, "Outside") && !strstr(reply, ".part"),
          "exact path/size/owner, no private or unsafe result");
    char path[FSP_PATH_MAX];
    const char* row = strchr(reply, '\n') + 1;
    const char* tab = strchr(row, '\t');
    CHECK(tab && (size_t)(tab - row) < sizeof(path), "extract returned virtual path");
    memcpy(path, row, (size_t)(tab - row));
    path[tab - row] = '\0';
    char fields[2048], json[2052];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    fsp_jf_str(&jf, "token", bob.token);
    fsp_jf_str(&jf, "path", path);
    CHECK(!jf.overflow, "download request fits");
    snprintf(json, sizeof(json), "{%s}", fields);
    CHECK(exchange(&bob, FSP_EV_FILE_DOWNLOAD_REQ, json, 200, reply, sizeof(reply)) == 0,
          "download directly using search result path through private parent");
    fsp_frame_t chunk;
    CHECK(fsp_recv_frame(bob.fd, &chunk) == 0, "receive actual file chunk");
    bool good = chunk.type == FSP_MSG_FILE_CHUNK && chunk.payload_len == 88 + strlen(public_bytes);
    if (good) {
        FileChunkHeader h;
        memcpy(&h, chunk.payload, sizeof(h));
        good = ntohl(h.chunk_size) == strlen(public_bytes) &&
               ntohl(h.chunk_crc) == fsp_crc32(chunk.payload + sizeof(h), strlen(public_bytes)) &&
               !memcmp(chunk.payload + sizeof(h), public_bytes, strlen(public_bytes));
    }
    fsp_frame_free(&chunk);
    CHECK(good, "returned path downloads the correct real bytes and CRC32");
    CHECK(query(&bob, "not-found", NULL, 200, reply, sizeof(reply)) == 0 &&
              check_count(reply, 0) == 0,
          "empty result and clean protocol after download");
    return 0;
}

/* @covers: UC12, FR-5.1, FR-6.1, NFR-E2, NFR-E4 */
static int test_tokens_and_bad_requests(void) {
    char saved[65], reply[4096];
    snprintf(saved, sizeof(saved), "%s", alice.token);
    alice.token[0] = '\0';
    CHECK(query(&alice, "report", NULL, 401, NULL, 0) == 0, "missing explicit token despite login");
    snprintf(alice.token, sizeof(alice.token), "forged");
    CHECK(query(&alice, "report", NULL, 401, NULL, 0) == 0, "forged token");
    snprintf(alice.token, sizeof(alice.token), "%s", bob.token);
    CHECK(query(&alice, "report", NULL, 401, NULL, 0) == 0,
          "valid token from another connection rejected");
    snprintf(alice.token, sizeof(alice.token), "%s", saved);
    CHECK(
        query(&alice, NULL, NULL, 400, NULL, 0) == 0 && query(&alice, "", NULL, 400, NULL, 0) == 0,
        "missing and empty keyword");
    const char* malformed[] = {"\"keyword\":null",
                               "\"keyword\":42",
                               "\"keyword\":\"bad\\u0000name\"",
                               "\"keyword\":\"bad\\tname\"",
                               "\"keyword\":\"report\",\"ext\":null",
                               "\"keyword\":\"report\",\"ext\":false"};
    char json[2048];
    for (size_t i = 0; i < sizeof(malformed) / sizeof(malformed[0]); ++i) {
        snprintf(json, sizeof(json), "{\"token\":\"%s\",%s}", saved, malformed[i]);
        CHECK(exchange(&alice, FSP_EV_SEARCH_QUERY, json, 400, NULL, 0) == 0,
              "reject malformed query fields");
    }
    snprintf(json, sizeof(json), "{\"token\":\"%s\",\"keyword\":\"report\"}\nextra", saved);
    CHECK(exchange(&alice, FSP_EV_SEARCH_QUERY, json, 400, NULL, 0) == 0,
          "search cannot carry hidden TSV input");
    snprintf(json, sizeof(json), "{\"token\":\"%s\",\"keyword\":\"report\"}", saved);
    size_t n = strlen(json);
    json[n + 1] = 'X';
    CHECK(fsp_send_frame(alice.fd, FSP_MSG_EVENT_REQ, FSP_EV_SEARCH_QUERY, json,
                         (uint32_t)(n + 2)) == 0 &&
              receive_status(&alice, FSP_EV_SEARCH_QUERY, 400, NULL, 0) == 0,
          "embedded NUL is not accepted");
    char long_query[FSP_PATH_MAX + 1];
    memset(long_query, 'a', sizeof(long_query) - 1);
    long_query[sizeof(long_query) - 1] = '\0';
    CHECK(query(&alice, long_query, NULL, 400, NULL, 0) == 0,
          "overlong keyword rejected without truncation");
    CHECK(query(&alice, "Report", "pdf", 200, reply, sizeof(reply)) == 0 &&
              check_count(reply, 2) == 0,
          "business errors do not break subsequent valid searches");
    snprintf(json, sizeof(json), "{\"token\":\"%s\"}", guest.token);
    CHECK(exchange(&guest, FSP_EV_AUTH_LOGOUT, json, 200, NULL, 0) == 0 &&
              query(&guest, "report", NULL, 401, NULL, 0) == 0 && connect_as(&guest, "guest") == 0,
          "logged-out token rejected; fresh login works");
    return 0;
}

/* @covers: UC12, FR-5.1, NFR-A4 */
static int test_sticky_and_split(void) {
    char one[256], two[256], reply[4096];
    snprintf(one, sizeof(one), "{\"token\":\"%s\",\"keyword\":\"Report\",\"ext\":\"pdf\"}",
             bob.token);
    snprintf(two, sizeof(two), "{\"token\":\"%s\",\"keyword\":\"Own_Report\"}", bob.token);
    uint8_t packed[1024];
    int a = fsp_pack_frame(FSP_MSG_EVENT_REQ, FSP_EV_SEARCH_QUERY, one, (uint32_t)strlen(one),
                           packed, sizeof(packed));
    CHECK(a > 0, "pack first query");
    int b = fsp_pack_frame(FSP_MSG_EVENT_REQ, FSP_EV_SEARCH_QUERY, two, (uint32_t)strlen(two),
                           packed + a, sizeof(packed) - (size_t)a);
    CHECK(b > 0 && send_exact(bob.fd, packed, (size_t)(a + b)) == 0 &&
              receive_status(&bob, FSP_EV_SEARCH_QUERY, 200, reply, sizeof(reply)) == 0 &&
              check_count(reply, 1) == 0 && strstr(reply, "Shared_Report") &&
              receive_status(&bob, FSP_EV_SEARCH_QUERY, 200, reply, sizeof(reply)) == 0 &&
              check_count(reply, 1) == 0 && strstr(reply, "Own_Report"),
          "two sticky queries keep their own results");
    for (int i = 0; i < a; ++i)
        CHECK(send_exact(bob.fd, packed + i, 1) == 0, "deliver query byte by byte");
    CHECK(receive_status(&bob, FSP_EV_SEARCH_QUERY, 200, reply, sizeof(reply)) == 0 &&
              check_count(reply, 1) == 0 && strstr(reply, "Shared_Report"),
          "split frame reconstructs correctly");
    return 0;
}

typedef struct {
    int index, result;
} job_t;
static pthread_mutex_t gate_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate_condition = PTHREAD_COND_INITIALIZER;
static size_t ready;
static bool go;

static void* search_worker(void* arg) {
    job_t* job = arg;
    client_t c = {-1, ""};
    bool is_alice = job->index % 2 == 0;
    job->result = connect_as(&c, is_alice ? "alice" : "bob");
    pthread_mutex_lock(&gate_lock);
    ++ready;
    pthread_cond_broadcast(&gate_condition);
    while (!go)
        pthread_cond_wait(&gate_condition, &gate_lock);
    pthread_mutex_unlock(&gate_lock);
    char reply[4096];
    for (int i = 0; !job->result && i < 10; ++i) {
        job->result = query(&c, "REPORT", ".Pdf", 200, reply, sizeof(reply)) ||
                      check_count(reply, is_alice ? 2 : 1);
        if (!job->result && !is_alice && strstr(reply, "\n/home/alice/private/Report.PDF\t"))
            job->result = 1;
    }
    close_client(&c);
    return NULL;
}

/* @covers: UC12, FR-5.3, NFR-C1, NFR-C3 */
static int test_five_clients(void) {
    job_t jobs[5] = {{0}};
    pthread_t threads[5];
    size_t count = 0;
    for (; count < 5; ++count) {
        jobs[count].index = (int)count;
        if (pthread_create(&threads[count], NULL, search_worker, &jobs[count]))
            break;
    }
    pthread_mutex_lock(&gate_lock);
    while (ready < count)
        pthread_cond_wait(&gate_condition, &gate_lock);
    bool overlapping = fsp_server_active_clients(server) >= 8;
    go = true;
    pthread_cond_broadcast(&gate_condition);
    pthread_mutex_unlock(&gate_lock);
    for (size_t i = 0; i < count; ++i)
        pthread_join(threads[i], NULL);
    CHECK(count == 5 && overlapping, "five real authenticated clients overlap");
    for (size_t i = 0; i < count; ++i)
        CHECK(!jobs[i].result, "concurrent results respect each user's permissions");
    return 0;
}

/* @covers: UC12, FR-5.3, FR-5.4, NFR-B2, NFR-B3 */
static int test_result_cap(void) {
    CHECK(create_entry("/home/alice/many", true, alice_id, 0755, FSP_LEVEL_PRIVATE, "") == 0,
          "large result fixture");
    for (int i = 0; i < 150; ++i) {
        char path[256];
        snprintf(path, sizeof(path), "/home/alice/many/cap_%03d.txt", i);
        CHECK(create_entry(path, false, alice_id, 0644,
                           i < 20 ? FSP_LEVEL_PRIVATE : FSP_LEVEL_PUBLIC, "cap") == 0,
              "create real result file and metadata");
    }
    fsp_search_result_t results[150];
    size_t count;
    CHECK(search_by_name(bob_id, "cap_", NULL, results, 150, &count) == 200 && count == 100,
          "cap applies to readable results, not the first 100 scanned entries");
    for (size_t i = 0; i < count; ++i) {
        CHECK(fsp_can_access(bob_id, results[i].path, FSP_ACCESS_READ) && results[i].size == 3 &&
                  results[i].owner_id == alice_id &&
                  !strncmp(results[i].path, "/home/alice/many/cap_", 21),
              "all capped results are real readable files");
        for (size_t j = 0; j < i; ++j)
            CHECK(strcmp(results[i].path, results[j].path), "no duplicate result paths");
    }
    char* reply = malloc(FSP_BUFFER_SIZE + 1u);
    CHECK(reply != NULL, "bounded response capture");
    int failed =
        query(&bob, "cap_", ".txt", 200, reply, FSP_BUFFER_SIZE + 1u) || check_count(reply, 100);
    free(reply);
    CHECK(!failed, "network response also caps at exactly 100");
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

static int run_tests(void) {
    int (*tests[])(void) = {test_matching_and_permissions,
                            test_bounds_and_failures,
                            test_network_and_download,
                            test_tokens_and_bad_requests,
                            test_sticky_and_split,
                            test_five_clients,
                            test_result_cap};
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        int before = fd_count();
        printf("[TEST] search group %zu\n", i + 1);
        fflush(stdout);
        CHECK(!tests[i](), "search test group");
        for (int attempt = 0; before >= 0 && fd_count() != before && attempt < 100; ++attempt) {
            struct timespec pause = {0, 10000000};
            nanosleep(&pause, NULL);
        }
        CHECK(before < 0 || fd_count() == before, "no file/socket descriptor leak");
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
    close_client(&guest);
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
