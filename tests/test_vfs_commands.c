#define _XOPEN_SOURCE 700

#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "common/fsp_json.h"
#include "common/fsp_packet.h"
#include "common/fsp_socket.h"
#include "server/fsp_auth_handler.h"
#include "server/fsp_dispatcher.h"
#include "server/fsp_perm.h"
#include "server/fsp_server.h"
#include "server/fsp_session.h"
#include "server/fsp_user.h"
#include "server/fsp_vfs.h"
#include "test_util.h"

static char fixture[] = "/tmp/fsp_commands_XXXXXX";
static char original_cwd[PATH_MAX];
static fsp_server_t* server;
static pthread_t server_thread;
static int server_started;
static int alice_fd = -1, bob_fd = -1, extra_fd = -1;
static uint32_t admin_id, alice_id, bob_id;
static char alice_token[65], bob_token[65];
static pthread_mutex_t start_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t start_condition = PTHREAD_COND_INITIALIZER;
static size_t clients_ready;
static int clients_go;
static const char* events[] = {FSP_EV_DIR_PWD,   FSP_EV_DIR_CHANGE, FSP_EV_DIR_LIST,
                               FSP_EV_DIR_MKDIR, FSP_EV_FS_DELETE,  FSP_EV_FS_RENAME};

static void* run_server(void* arg) {
    fsp_server_run(arg);
    return NULL;
}

/* Every assertion observes a decoded response sent by the real handler over TCP. */
static int exchange(int fd, const char* event, const char* json, int expected, char* output,
                    size_t capacity) {
    CHECK(fsp_send_frame(fd, FSP_MSG_EVENT_REQ, event, json, (uint32_t)strlen(json)) == 0,
          "send real FSP request");
    fsp_frame_t response;
    CHECK(fsp_recv_frame(fd, &response) == 0, "receive real FSP response");
    long long status = 0;
    int parsed = fsp_json_get_int((char*)response.payload, "status", &status);
    int correct = parsed == 0 && status == expected && strcmp(response.event, event) == 0 &&
                  response.type == (expected < 400 ? FSP_MSG_EVENT_RESP : FSP_MSG_ERROR_RESP);
    if (!correct)
        fprintf(stderr, "%s: expected %d, received %s\n", event, expected, response.payload);
    if (expected >= 400) {
        char error[256];
        correct = correct &&
                  fsp_json_get_str((char*)response.payload, "error", error, sizeof(error)) == 0 &&
                  error[0] != '\0';
    }
    if (output) {
        if (response.payload_len >= capacity)
            correct = 0;
        else
            memcpy(output, response.payload, response.payload_len + 1);
    }
    fsp_frame_free(&response);
    CHECK(correct, "response status, type, event and useful error message");
    return 0;
}

static int command(int fd, const char* token, const char* event, const char* path, const char* name,
                   int expected, char* output, size_t capacity) {
    char fields[8192], json[8200];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    if (token)
        fsp_jf_str(&jf, "token", token);
    if (path)
        fsp_jf_str(&jf, "path", path);
    if (name)
        fsp_jf_str(&jf, "new_name", name);
    CHECK(!jf.overflow, "request fields fit");
    int n = snprintf(json, sizeof(json), "{%s}", fields);
    CHECK(n > 0 && (size_t)n < sizeof(json), "request JSON fits");
    return exchange(fd, event, json, expected, output, capacity);
}

static int login(int fd, const char* username, char token[65]) {
    char json[256], output[512];
    snprintf(json, sizeof(json), "{\"username\":\"%s\",\"password\":\"password123\"}", username);
    CHECK(exchange(fd, FSP_EV_AUTH_LOGIN, json, 200, output, sizeof(output)) == 0, "real login");
    CHECK(fsp_json_get_str(output, "token", token, 65) == 0, "receive real session token");
    return 0;
}

static int make_entry(const char* path, int directory, uint32_t owner, uint16_t bits,
                      fsp_sharing_level_t level) {
    char disk[PATH_MAX];
    int n = snprintf(disk, sizeof(disk), "storage/server_root%s", path);
    CHECK(n > 0 && (size_t)n < sizeof(disk), "fixture disk path fits");
    if (directory) {
        CHECK(mkdir(disk, 0755) == 0, "create real directory");
    } else {
        FILE* fp = fopen(disk, "w");
        CHECK(fp != NULL, "create real file");
        int written = fputs("file contents\n", fp);
        int closed = fclose(fp);
        CHECK(written >= 0 && closed == 0, "write fixture bytes");
    }
    CHECK(fsp_perm_register(path, owner, bits, level) == FSP_STATUS_CREATED,
          "register real persistent metadata");
    return 0;
}

static int setup(void) {
    CHECK(getcwd(original_cwd, sizeof(original_cwd)) != NULL, "save working directory");
    CHECK(mkdtemp(fixture) != NULL && chdir(fixture) == 0, "isolated filesystem fixture");
    CHECK(mkdir("storage", 0700) == 0 && mkdir("storage/server_root", 0755) == 0,
          "create server root");
    CHECK(fsp_user_db_init("storage/users.json") == 0, "initialize user database");
    CHECK(fsp_session_init() == 0 && fsp_perm_db_init("storage/permissions.json") == 0,
          "initialize session and permission databases");
    CHECK(fsp_user_register("admin", "password123", NULL, &admin_id) == 201 &&
              fsp_user_register("alice", "password123", NULL, &alice_id) == 201 &&
              fsp_user_register("bob", "password123", NULL, &bob_id) == 201,
          "create three real users (alice is not admin)");
    CHECK(alice_id != FSP_SYSTEM_OWNER_ID, "permission tests must use a real user");
    CHECK(fsp_perm_register("/", admin_id, 0755, FSP_LEVEL_PUBLIC) == 201, "root permissions");
    CHECK(make_entry("/home", 1, admin_id, 0755, FSP_LEVEL_PUBLIC) == 0, "home container");
    CHECK(make_entry("/home/alice", 1, alice_id, 0755, FSP_LEVEL_PRIVATE) == 0, "alice home");
    CHECK(make_entry("/home/bob", 1, bob_id, 0755, FSP_LEVEL_PRIVATE) == 0, "bob home");
    CHECK(make_entry("/home/alice/file.txt", 0, alice_id, 0666, FSP_LEVEL_PRIVATE) == 0,
          "private file with permissive bits");
    CHECK(make_entry("/home/alice/shared.txt", 0, alice_id, 0644, FSP_LEVEL_PUBLIC) == 0,
          "public file in private parent");
    CHECK(make_entry("/home/alice/hidden.part", 0, alice_id, 0644, FSP_LEVEL_PRIVATE) == 0,
          "partial file must not appear in listing");
    CHECK(mkdir("outside", 0700) == 0, "outside sandbox fixture");
    FILE* fp = fopen("outside/secret", "w");
    CHECK(fp != NULL && fclose(fp) == 0, "outside sentinel");
    CHECK(symlink("../../outside", "storage/server_root/escape") == 0, "escape symlink");
    CHECK(symlink("file.txt", "storage/server_root/home/alice/alias") == 0, "inside symlink");
    dispatcher_reset();
    fsp_auth_register_handlers();
    CHECK(fsp_vfs_register_handlers() == 0, "register all production VFS handlers");
    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); ++i)
        CHECK(dispatcher_has(events[i]), "each command is registered");
    server = fsp_server_create(0, 16);
    CHECK(server != NULL, "start real TCP server on ephemeral port");
    fsp_server_set_verbose(server, 0);
    CHECK(pthread_create(&server_thread, NULL, run_server, server) == 0, "server accept thread");
    server_started = 1;
    alice_fd = fsp_connect("127.0.0.1", fsp_server_port(server));
    bob_fd = fsp_connect("127.0.0.1", fsp_server_port(server));
    CHECK(alice_fd >= 0 && bob_fd >= 0, "connect two real clients");
    CHECK(login(alice_fd, "alice", alice_token) == 0 && login(bob_fd, "bob", bob_token) == 0,
          "authenticate independent clients");
    return 0;
}

/* @covers: UC04, UC05, UC06, FR-2.1, FR-2.2, FR-2.3, FR-2.4, NFR-E2 */
static int test_navigation_and_listing(void) {
    int fds_before = fsp_test_count_open_fds();
    char output[4096], path[FSP_PATH_MAX];
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_PWD, NULL, NULL, 200, output, sizeof(output)) ==
              0,
          "initial pwd");
    CHECK(fsp_json_get_str(output, "path", path, sizeof(path)) == 0 && !strcmp(path, "/home/alice"),
          "login starts in user's virtual home");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_CHANGE, "/home/alice", NULL, 200, NULL, 0) == 0,
          "absolute cd");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, "docs", NULL, 201, NULL, 0) == 0,
          "relative mkdir");
    struct stat st;
    fsp_path_meta_t meta;
    CHECK(stat("storage/server_root/home/alice/docs", &st) == 0 && S_ISDIR(st.st_mode),
          "mkdir really created directory");
    CHECK(fsp_perm_get_meta("/home/alice/docs", &meta) == 0 && meta.owner_id == alice_id &&
              meta.perm_bits == 0755 && meta.sharing_level == FSP_LEVEL_PRIVATE,
          "new directory metadata: creator, 0755, PRIVATE");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_LIST, NULL, NULL, 200, output,
                  sizeof(output)) == 0,
          "list defaults to session cwd");
    long long count;
    CHECK(fsp_json_get_int(output, "count", &count) == 0 && count == 3, "accurate visible count");
    char row[512];
    CHECK(stat("storage/server_root/home/alice/file.txt", &st) == 0, "read actual file metadata");
    snprintf(row, sizeof(row), "file.txt\tf\t%lld\t%lld\t%s\t0666\t0\n", (long long)st.st_size,
             (long long)st.st_mtime, "alice");
    CHECK(strstr(output, row) != NULL, "listing includes real size, mtime and M2 metadata");
    CHECK(strstr(output, "docs\td\t") != NULL && strstr(output, ".part") == NULL &&
              strstr(output, "alias") == NULL,
          "list directories, hide partial files and symlinks");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_CHANGE, "docs", NULL, 200, NULL, 0) == 0,
          "relative cd");
    fsp_session_t session;
    CHECK(fsp_session_validate(alice_token, &session) == 0 &&
              !strcmp(session.cwd, "/home/alice/docs"),
          "cd updates the real session");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_CHANGE, "../file.txt", NULL, 404, NULL, 0) == 0,
          "cd rejects regular file");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_PWD, NULL, NULL, 200, output, sizeof(output)) ==
                  0 &&
              strstr(output, "/home/alice/docs"),
          "failed cd preserves cwd");
    CHECK(
        command(bob_fd, bob_token, FSP_EV_DIR_PWD, NULL, NULL, 200, output, sizeof(output)) == 0 &&
            fsp_json_get_str(output, "path", path, sizeof(path)) == 0 && !strcmp(path, "/home/bob"),
        "one client's cd does not change another client");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_CHANGE, "..", NULL, 200, NULL, 0) == 0,
          "parent navigation");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_LIST, "docs", NULL, 200, output,
                  sizeof(output)) == 0 &&
              fsp_json_get_int(output, "count", &count) == 0 && count == 0,
          "explicit empty directory listing");
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* @covers: UC04, UC05, UC06, UC07, FR-1.4, FR-2.1, FR-6.1, NFR-E1, NFR-E2 */
static int test_auth_permissions_and_bad_paths(void) {
    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); ++i) {
        CHECK(command(alice_fd, NULL, events[i], "/home/alice", "renamed", 401, NULL, 0) == 0,
              "no fallback to cached token");
        CHECK(
            command(alice_fd, "fake-token", events[i], "/home/alice", "renamed", 401, NULL, 0) == 0,
            "forged token rejected");
        if (strcmp(events[i], FSP_EV_DIR_PWD) != 0)
            CHECK(
                command(bob_fd, bob_token, events[i], "/home/alice", "renamed", 403, NULL, 0) == 0,
                "private directory denies outsider");
    }
    CHECK(command(bob_fd, bob_token, FSP_EV_FS_DELETE, "/home/alice/file.txt", NULL, 403, NULL,
                  0) == 0,
          "PRIVATE 0666 cannot be deleted by outsider");
    CHECK(command(bob_fd, bob_token, FSP_EV_FS_RENAME, "/home/alice/file.txt", "stolen", 403, NULL,
                  0) == 0,
          "PRIVATE 0666 cannot be renamed by outsider");
    CHECK(command(bob_fd, bob_token, FSP_EV_DIR_LIST, "/home", NULL, 200, NULL, 0) == 0,
          "public container remains readable");
    char listing[1024];
    CHECK(command(bob_fd, bob_token, FSP_EV_DIR_LIST, "/home", NULL, 200, listing,
                  sizeof(listing)) == 0 &&
              strstr(listing, "alice") == NULL,
          "private child names are not leaked");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_CHANGE, "../../..", NULL, 403, NULL, 0) == 0,
          "cd traversal blocked");
    const char* paths[] = {"../../../../etc/passwd", "/escape/secret", "/home/alice/alias"};
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        CHECK(command(alice_fd, alice_token, FSP_EV_DIR_LIST, paths[i], NULL, 403, NULL, 0) == 0,
              "traversal or symlink blocked");
    }
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, "/escape/new", NULL, 403, NULL, 0) == 0,
          "creation through outside symlink blocked");
    CHECK(access("outside/secret", F_OK) == 0 && access("outside/new", F_OK) != 0,
          "outside sentinel preserved and no outside directory created");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_DELETE, "/", NULL, 403, NULL, 0) == 0,
          "cannot delete virtual root");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_RENAME, "/", "root", 403, NULL, 0) == 0,
          "cannot rename virtual root");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, "docs", NULL, 409, NULL, 0) == 0,
          "mkdir collision");
    CHECK(
        command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, "missing/child", NULL, 404, NULL, 0) == 0,
        "mkdir requires existing parent");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_CHANGE, "missing", NULL, 404, NULL, 0) == 0,
          "missing cd");
    const char* names[] = {"../escape", "/absolute", ".", "..", "bad\tname", ""};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        CHECK(command(alice_fd, alice_token, FSP_EV_FS_RENAME, "file.txt", names[i], 400, NULL,
                      0) == 0,
              "new_name must be a safe single component");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_DELETE, "hidden.part", NULL, 403, NULL, 0) == 0,
          "partial uploads cannot be manipulated");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_RENAME, "file.txt", "evil.part", 403, NULL, 0) ==
              0,
          "cannot rename regular file to .part");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, "bad.part", NULL, 403, NULL, 0) == 0,
          "cannot create directory ending with .part");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_RENAME, "file.txt", "evil.part", 403, NULL, 0) ==
              0,
          "cannot rename regular file to .part");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, "bad.part", NULL, 403, NULL, 0) == 0,
          "cannot create directory ending with .part");
    CHECK(fsp_perm_chmod(alice_id, "/home/alice/docs", 0555) == 200, "make directory readonly");
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, "docs/denied", NULL, 403, NULL, 0) == 0,
          "mkdir checks WRITE on parent");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_DELETE, "docs", NULL, 403, NULL, 0) == 0,
          "delete checks WRITE on item");
    CHECK(fsp_perm_chmod(alice_id, "/home/alice/docs", 0755) == 200, "restore directory bits");
    return 0;
}

/* @covers: UC06, UC07, FR-2.4, FR-2.5, FR-2.6, FR-6.5, NFR-A5 */
static int test_rename_delete_and_persistence(void) {
    fsp_path_meta_t meta;
    CHECK(
        command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, "tree", NULL, 201, NULL, 0) == 0 &&
            command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, "tree/child", NULL, 201, NULL, 0) == 0,
        "create nested directories");
    CHECK(make_entry("/home/alice/tree/child/data.txt", 0, alice_id, 0644, FSP_LEVEL_PRIVATE) == 0,
          "nested real file");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_RENAME, "tree", "renamed", 200, NULL, 0) == 0,
          "rename nonempty directory");
    CHECK(access("storage/server_root/home/alice/tree", F_OK) != 0 &&
              access("storage/server_root/home/alice/renamed/child/data.txt", F_OK) == 0,
          "rename changes actual disk subtree");
    CHECK(fsp_perm_get_meta("/home/alice/tree/child/data.txt", &meta) != 0 &&
              fsp_perm_get_meta("/home/alice/renamed/child/data.txt", &meta) == 0 &&
              meta.owner_id == alice_id,
          "rename updates all descendant metadata");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_DELETE, "renamed", NULL, 409, NULL, 0) == 0 &&
              fsp_perm_get_meta("/home/alice/renamed", &meta) == 0,
          "nonempty delete preserves permissions");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_RENAME, "file.txt", "shared.txt", 409, NULL,
                  0) == 0,
          "rename never overwrites existing destination");
    CHECK(
        command(alice_fd, alice_token, FSP_EV_FS_RENAME, "file.txt", "file.txt", 200, NULL, 0) == 0,
        "same-name rename is harmless");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_RENAME, "file.txt", "report.txt", 200, NULL,
                  0) == 0,
          "rename a real file");
    FILE* fp = fopen("storage/server_root/home/alice/report.txt", "r");
    CHECK(fp != NULL, "renamed file exists");
    char bytes[32];
    char* read = fgets(bytes, sizeof(bytes), fp);
    int closed = fclose(fp);
    CHECK(read && closed == 0 && !strcmp(bytes, "file contents\n"), "rename preserves bytes");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_DELETE, "report.txt", NULL, 200, NULL, 0) == 0 &&
              access("storage/server_root/home/alice/report.txt", F_OK) != 0 &&
              fsp_perm_get_meta("/home/alice/report.txt", &meta) != 0,
          "file delete removes data and metadata");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_DELETE, "docs", NULL, 200, NULL, 0) == 0 &&
              access("storage/server_root/home/alice/docs", F_OK) != 0,
          "empty directory delete");
    return 0;
}

/* @covers: UC06, UC07, FR-2.4, FR-2.5, FR-2.6, NFR-A5, NFR-D1 */
static int test_database_failures(void) {
    CHECK(make_entry("/home/alice/keep.txt", 0, alice_id, 0644, FSP_LEVEL_PRIVATE) == 0,
          "file used for DB failure tests");
    CHECK(mkdir("storage/permissions.json.tmp", 0700) == 0, "block actual atomic DB save");
    int failed =
        command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, "rollback", NULL, 500, NULL, 0) ||
        command(alice_fd, alice_token, FSP_EV_FS_DELETE, "keep.txt", NULL, 500, NULL, 0) ||
        command(alice_fd, alice_token, FSP_EV_FS_RENAME, "keep.txt", "lost.txt", 500, NULL, 0);
    int restored = rmdir("storage/permissions.json.tmp");
    CHECK(!failed && restored == 0, "DB failures reported and blocker removed");
    fsp_path_meta_t meta;
    CHECK(access("storage/server_root/home/alice/rollback", F_OK) != 0 &&
              fsp_perm_get_meta("/home/alice/rollback", &meta) != 0,
          "failed mkdir rolls back disk and metadata");
    CHECK(access("storage/server_root/home/alice/keep.txt", F_OK) == 0 &&
              fsp_perm_get_meta("/home/alice/keep.txt", &meta) == 0 &&
              fsp_perm_get_meta("/home/alice/lost.txt", &meta) != 0,
          "failed delete/rename preserve original data and metadata");
    CHECK(
        command(alice_fd, alice_token, FSP_EV_FS_RENAME, "keep.txt", "kept.txt", 200, NULL, 0) == 0,
        "retry works after DB failure");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_DELETE, "kept.txt", NULL, 200, NULL, 0) == 0,
          "delete after DB failure");
    return 0;
}

/* @covers: UC06, UC07, FR-2.5, FR-2.6, FR-6.1, NFR-D1 */
static int test_disk_failures_restore_metadata(void) {
    CHECK(make_entry("/home/alice/locked", 1, alice_id, 0755, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry("/home/alice/locked/file", 0, alice_id, 0644, FSP_LEVEL_SHARED) == 0,
          "create objects for real disk failure");
    CHECK(fsp_perm_grant(alice_id, "/home/alice/locked/file", bob_id, FSP_ACCESS_READ) == 200,
          "ACL must survive failed deletion");
    CHECK(fsp_perm_chown("/home/alice/locked/file", alice_id, bob_id) == 200,
          "nondefault group must survive failed deletion");
    fsp_path_meta_t before, after;
    CHECK(fsp_perm_get_meta("/home/alice/locked/file", &before) == 0, "snapshot original metadata");
    CHECK(chmod("storage/server_root/home/alice/locked", 0555) == 0, "deny actual disk writes");
    int failed =
        command(alice_fd, alice_token, FSP_EV_FS_DELETE, "locked/file", NULL, 403, NULL, 0) ||
        command(alice_fd, alice_token, FSP_EV_FS_RENAME, "locked/file", "other", 403, NULL, 0) ||
        command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, "locked/child", NULL, 403, NULL, 0);
    int restored = chmod("storage/server_root/home/alice/locked", 0755);
    CHECK(!failed && restored == 0, "disk failure responses and fixture mode restored");
    CHECK(fsp_perm_get_meta("/home/alice/locked/file", &after) == 0 &&
              after.owner_id == before.owner_id && after.group_id == before.group_id &&
              after.perm_bits == before.perm_bits && after.sharing_level == before.sharing_level &&
              after.acl_count == 1 && after.acl[0].user_id == bob_id &&
              after.acl[0].mask == FSP_ACCESS_READ,
          "failed disk deletion restores complete metadata and ACL");
    CHECK(access("storage/server_root/home/alice/locked/file", F_OK) == 0 &&
              fsp_perm_get_meta("/home/alice/locked/other", &after) != 0,
          "failed rename restores metadata and preserves original file");
    /* SRS explicitly permits access to a shared item without READ on its parent. */
    CHECK(fsp_perm_grant(alice_id, "/home/alice/locked/file", bob_id, FSP_ACCESS_WRITE) == 200,
          "share WRITE on file only");
    CHECK(command(bob_fd, bob_token, FSP_EV_FS_RENAME, "/home/alice/locked/file", "shared", 200,
                  NULL, 0) == 0,
          "rename checks WRITE on item, not on its private parent");
    CHECK(command(bob_fd, bob_token, FSP_EV_FS_DELETE, "/home/alice/locked/shared", NULL, 200, NULL,
                  0) == 0,
          "delete checks WRITE on shared item");
    return 0;
}

/* @covers: UC01, UC02, UC05, UC06, FR-1.2, NFR-E4 */
static int test_registration_and_malformed_requests(void) {
    extra_fd = fsp_connect("127.0.0.1", fsp_server_port(server));
    CHECK(extra_fd >= 0, "connect new account client");
    CHECK(exchange(extra_fd, FSP_EV_AUTH_REGISTER,
                   "{\"username\":\"carol\",\"password\":\"password123\"}", 201, NULL, 0) == 0,
          "register provisions real home");
    struct stat st;
    fsp_path_meta_t meta;
    CHECK(stat("storage/server_root/home/carol", &st) == 0 && S_ISDIR(st.st_mode) &&
              fsp_perm_get_meta("/home/carol", &meta) == 0 && meta.perm_bits == 0755 &&
              meta.sharing_level == FSP_LEVEL_PRIVATE,
          "registered home exists with private default metadata");
    char token[65], output[512];
    CHECK(login(extra_fd, "carol", token) == 0, "new account logs in");
    CHECK(command(extra_fd, token, FSP_EV_DIR_PWD, NULL, NULL, 200, output, sizeof(output)) == 0 &&
              strstr(output, "/home/carol"),
          "new account starts in home");
    CHECK(command(extra_fd, token, FSP_EV_DIR_MKDIR, "docs", NULL, 201, NULL, 0) == 0,
          "fresh account can use M3.2 immediately");
    char json[1024];
    const char* invalid_paths[] = {"null", "42", "\"\"", "\"bad\\u0000name\"", "\"bad\\nname\""};
    for (size_t i = 0; i < sizeof(invalid_paths) / sizeof(invalid_paths[0]); ++i) {
        snprintf(json, sizeof(json), "{\"token\":\"%s\",\"path\":%s}", token, invalid_paths[i]);
        CHECK(exchange(extra_fd, FSP_EV_DIR_CHANGE, json, 400, NULL, 0) == 0,
              "reject null, wrong type, empty and control-containing paths");
    }
    CHECK(command(extra_fd, token, FSP_EV_FS_RENAME, "docs", NULL, 400, NULL, 0) == 0,
          "rename requires new_name");
    CHECK(command(extra_fd, token, FSP_EV_DIR_MKDIR, "quo\"te", NULL, 201, NULL, 0) == 0 &&
              command(extra_fd, token, FSP_EV_DIR_CHANGE, "quo\"te", NULL, 200, output,
                      sizeof(output)) == 0,
          "JSON escaping preserves a legitimate quoted filename");
    CHECK(command(extra_fd, alice_token, FSP_EV_DIR_PWD, NULL, NULL, 401, NULL, 0) == 0,
          "a connection cannot switch to another token implicitly");
    close(extra_fd);
    extra_fd = -1;
    return 0;
}

/* @covers: UC07, FR-2.6, NFR-G1 */
static int test_rename_path_length(void) {
    char component[181], first[FSP_PATH_MAX], child[FSP_PATH_MAX], longer[201];
    memset(component, 'a', sizeof(component) - 1);
    component[sizeof(component) - 1] = '\0';
    memset(longer, 'b', sizeof(longer) - 1);
    longer[sizeof(longer) - 1] = '\0';
    snprintf(first, sizeof(first), "/home/alice/short/%s", component);
    int n = snprintf(child, sizeof(child), "%s/%s", first, component);
    CHECK(n > 0 && (size_t)n < sizeof(child), "long but valid descendant path");
    CHECK(make_entry("/home/alice/short", 1, alice_id, 0755, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry(first, 1, alice_id, 0755, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry(child, 0, alice_id, 0644, FSP_LEVEL_PRIVATE) == 0,
          "create deep real subtree");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_RENAME, "short", longer, 400, NULL, 0) == 0,
          "reject rename that would truncate descendant metadata");
    fsp_path_meta_t meta;
    CHECK(fsp_perm_get_meta(child, &meta) == 0 && !strcmp(meta.path, child) &&
              access("storage/server_root/home/alice/short", F_OK) == 0,
          "overlong rename leaves subtree and metadata intact");
    return 0;
}

typedef struct {
    int index;
    int result;
    char token[65];
} concurrent_client;

static void* concurrent_work(void* arg) {
    concurrent_client* client = arg;
    int fd = fsp_connect("127.0.0.1", fsp_server_port(server));
    char path[128], output[512];
    snprintf(path, sizeof(path), "/home/alice/client%d", client->index);
    client->result = fd < 0 || login(fd, "alice", client->token);
    pthread_mutex_lock(&start_lock);
    ++clients_ready;
    pthread_cond_broadcast(&start_condition);
    while (!clients_go)
        pthread_cond_wait(&start_condition, &start_lock);
    pthread_mutex_unlock(&start_lock);
    client->result =
        client->result || command(fd, client->token, FSP_EV_DIR_MKDIR, path, NULL, 201, NULL, 0) ||
        command(fd, client->token, FSP_EV_DIR_CHANGE, path, NULL, 200, NULL, 0) ||
        command(fd, client->token, FSP_EV_DIR_PWD, NULL, NULL, 200, output, sizeof(output));
    if (!client->result) {
        char actual[FSP_PATH_MAX];
        client->result = fsp_json_get_str(output, "path", actual, sizeof(actual)) != 0 ||
                         strcmp(actual, path) != 0 ||
                         command(fd, client->token, FSP_EV_DIR_LIST, NULL, NULL, 200, NULL, 0) ||
                         command(fd, client->token, FSP_EV_DIR_CHANGE, "..", NULL, 200, NULL, 0) ||
                         command(fd, client->token, FSP_EV_FS_DELETE, path, NULL, 200, NULL, 0);
    }
    if (fd >= 0)
        close(fd);
    return NULL;
}

/* @covers: UC03, UC04, UC05, UC06, UC07, FR-1.5, NFR-C1, NFR-C2, NFR-C3, NFR-D1 */
static int test_five_clients(void) {
    pthread_t threads[5];
    concurrent_client clients[5] = {0};
    size_t started = 0;
    for (; started < 5; ++started) {
        clients[started].index = (int)started;
        if (pthread_create(&threads[started], NULL, concurrent_work, &clients[started]) != 0)
            break;
    }
    pthread_mutex_lock(&start_lock);
    while (clients_ready < started)
        pthread_cond_wait(&start_condition, &start_lock);
    int overlapping = fsp_server_active_clients(server) >= 7; /* alice + bob + five workers */
    clients_go = 1;
    pthread_cond_broadcast(&start_condition);
    pthread_mutex_unlock(&start_lock);
    for (size_t i = 0; i < started; ++i)
        pthread_join(threads[i], NULL);
    CHECK(started == 5, "five simultaneous clients started");
    CHECK(overlapping, "five authenticated client connections really overlap");
    for (size_t i = 0; i < 5; ++i)
        CHECK(clients[i].result == 0, "five clients independently create/cd/list/delete");
    for (int attempt = 0; attempt < 100; ++attempt) {
        int valid = 0;
        for (size_t i = 0; i < 5; ++i)
            valid += fsp_session_validate(clients[i].token, NULL) == 0;
        if (!valid)
            return 0;
        struct timespec delay = {0, 10000000};
        nanosleep(&delay, NULL);
    }
    fprintf(stderr, "[FAIL] disconnect did not invalidate all five session tokens\n");
    return 1;
}

/* @covers: UC03, FR-1.4, FR-1.5, NFR-E2 */
static int test_logout(void) {
    CHECK(command(bob_fd, bob_token, FSP_EV_AUTH_LOGOUT, NULL, NULL, 200, NULL, 0) == 0,
          "real logout");
    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); ++i)
        CHECK(command(bob_fd, bob_token, events[i], "/home/bob", "renamed", 401, NULL, 0) == 0,
              "logged-out token rejected by every command");
    return 0;
}

/* @covers: UC04, FR-2.1, NFR-B2 */
static int test_large_listing(void) {
    CHECK(make_entry("/home/alice/large", 1, alice_id, 0755, FSP_LEVEL_PRIVATE) == 0,
          "large directory");
    char name[241], path[FSP_PATH_MAX];
    memset(name, 'a', sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    for (int i = 0; i < 520; ++i) {
        char number[8];
        snprintf(number, sizeof(number), "%04d", i);
        memcpy(name, number, 4);
        snprintf(path, sizeof(path), "/home/alice/large/%s", name);
        CHECK(make_entry(path, 0, alice_id, 0644, FSP_LEVEL_PRIVATE) == 0, "large listing file");
    }
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_LIST, "large", NULL, 413, NULL, 0) == 0,
          "oversized listing reports error, never silently truncates");
    return 0;
}

/* @covers: UC02, UC04, UC06, UC13, FR-6.1, FR-6.7, NFR-E2 */
static int test_group_workspace_and_inheritance(void) {
    uint32_t charlie_id = 0;
    CHECK(fsp_user_register("charlie_gw", "charliepass", NULL, &charlie_id) == 201,
          "register solo charlie");
    char charlie_home[FSP_PATH_MAX] = {0};
    CHECK(fsp_vfs_prepare_home(charlie_id, charlie_home) == 200, "prepare charlie home");

    /* Solo user gets empty group workspace */
    char gpath[FSP_PATH_MAX] = {0};
    CHECK(fsp_vfs_prepare_group_workspace(charlie_id, gpath) == 200 && gpath[0] == '\0',
          "solo user has no group workspace");

    /* Move bob into alice's group */
    CHECK(fsp_user_set_group(bob_id, alice_id) == 200, "move bob into alice group");

    char expected[FSP_PATH_MAX] = {0};
    snprintf(expected, sizeof(expected), "/groups/group_%u", alice_id);
    CHECK(fsp_vfs_prepare_group_workspace(alice_id, gpath) == 200 && strcmp(gpath, expected) == 0,
          "alice prepares shared group workspace");
    CHECK(fsp_vfs_prepare_group_workspace(bob_id, gpath) == 200 && strcmp(gpath, expected) == 0,
          "bob resolves same shared group workspace");

    /* Login as bob and verify AUTH_LOGIN returns group_workspace */
    int bob2_fd = fsp_connect("127.0.0.1", fsp_server_port(server));
    CHECK(bob2_fd >= 0, "connect bob2");
    char login_resp[1024] = {0};
    const char* login_req = "{\"username\":\"bob\",\"password\":\"password123\"}";
    CHECK(fsp_send_frame(bob2_fd, FSP_MSG_EVENT_REQ, FSP_EV_AUTH_LOGIN, login_req,
                         (uint32_t)strlen(login_req)) == 0,
          "send bob login");
    fsp_frame_t frame;
    CHECK(fsp_recv_frame(bob2_fd, &frame) == 0 && frame.payload != NULL, "recv bob login");
    long long st = 0;
    char gw_field[FSP_PATH_MAX] = {0};
    char bob2_tok[65] = {0};
    CHECK(
        fsp_json_get_int((const char*)frame.payload, "status", &st) == 0 && st == 200 &&
            fsp_json_get_str((const char*)frame.payload, "group_workspace", gw_field,
                             sizeof(gw_field)) == 0 &&
            strcmp(gw_field, expected) == 0 &&
            fsp_json_get_str((const char*)frame.payload, "token", bob2_tok, sizeof(bob2_tok)) == 0,
        "AUTH_LOGIN returns group_workspace for group member");
    fsp_frame_free(&frame);

    /* Alice creates subfolder inside group workspace -> bob inherits access immediately (FR-6.7) */
    char sprint_dir[FSP_PATH_MAX] = {0};
    char sub_dir[FSP_PATH_MAX] = {0};
    snprintf(sprint_dir, sizeof(sprint_dir), "/groups/group_%u/sprint1", alice_id);
    snprintf(sub_dir, sizeof(sub_dir), "/groups/group_%u/sprint1/sub", alice_id);
    CHECK(command(alice_fd, alice_token, FSP_EV_DIR_MKDIR, sprint_dir, NULL, 201, NULL, 0) == 0,
          "alice mkdir inside group workspace");
    CHECK(command(bob2_fd, bob2_tok, FSP_EV_DIR_LIST, sprint_dir, NULL, 200, login_resp,
                  sizeof(login_resp)) == 0,
          "bob lists alice's newly created workspace dir via FR-6.7 inheritance");
    CHECK(command(bob2_fd, bob2_tok, FSP_EV_DIR_MKDIR, sub_dir, NULL, 201, NULL, 0) == 0,
          "bob mkdir inside alice's workspace dir via FR-6.7 inheritance");

    /* Protected system roots (/home/<user>, /groups/group_<gid>) cannot be renamed or deleted */
    CHECK(
        command(bob2_fd, bob2_tok, FSP_EV_FS_RENAME, expected, "hijacked_group", 403, NULL, 0) == 0,
        "group member denied 403 renaming /groups/group_<gid>");
    CHECK(command(bob2_fd, bob2_tok, FSP_EV_FS_DELETE, expected, NULL, 403, NULL, 0) == 0,
          "group member denied 403 deleting /groups/group_<gid>");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_RENAME, "/home/alice", "alice_moved", 403, NULL,
                  0) == 0,
          "owner denied 403 renaming /home/<user>");
    CHECK(command(alice_fd, alice_token, FSP_EV_FS_DELETE, "/home/alice", NULL, 403, NULL, 0) == 0,
          "owner denied 403 deleting /home/<user>");

    /* Outsider charlie is denied 403 on workspace and inherited subfolder */
    int charlie_fd = fsp_connect("127.0.0.1", fsp_server_port(server));
    CHECK(charlie_fd >= 0, "connect charlie");
    char charlie_tok[65] = {0};
    const char* c_login = "{\"username\":\"charlie_gw\",\"password\":\"charliepass\"}";
    CHECK(fsp_send_frame(charlie_fd, FSP_MSG_EVENT_REQ, FSP_EV_AUTH_LOGIN, c_login,
                         (uint32_t)strlen(c_login)) == 0 &&
              fsp_recv_frame(charlie_fd, &frame) == 0 && frame.payload != NULL,
          "charlie login");
    CHECK(fsp_json_get_str((const char*)frame.payload, "token", charlie_tok, sizeof(charlie_tok)) ==
              0,
          "extract charlie token");
    fsp_frame_free(&frame);
    CHECK(command(charlie_fd, charlie_tok, FSP_EV_DIR_LIST, expected, NULL, 403, NULL, 0) == 0,
          "outsider denied 403 on group workspace");
    CHECK(command(charlie_fd, charlie_tok, FSP_EV_DIR_LIST, sprint_dir, NULL, 403, NULL, 0) == 0,
          "outsider denied 403 on inherited workspace subfolder");

    /* Cleanup connections & restore bob's original group_id */
    CHECK(command(charlie_fd, charlie_tok, FSP_EV_AUTH_LOGOUT, NULL, NULL, 200, NULL, 0) == 0,
          "charlie logout");
    fsp_close(charlie_fd);
    CHECK(command(bob2_fd, bob2_tok, FSP_EV_AUTH_LOGOUT, NULL, NULL, 200, NULL, 0) == 0,
          "bob2 logout");
    fsp_close(bob2_fd);
    CHECK(fsp_user_set_group(bob_id, bob_id) == 200, "restore bob group_id");
    return 0;
}

static int dest_command(int fd, const char* token, const char* event, const char* path,
                        const char* dest_path, int expected_status, char* out, size_t out_size) {
    char payload[1536];
    int n =
        snprintf(payload, sizeof(payload),
                 "{\"token\":\"%s\",\"path\":\"%s\",\"dest_path\":\"%s\"}", token, path, dest_path);
    if (n < 0 || (size_t)n >= sizeof(payload))
        return 1;
    if (fsp_send_frame(fd, FSP_MSG_EVENT_REQ, event, payload, (uint32_t)n) != 0)
        return 1;
    fsp_frame_t frame;
    if (fsp_recv_frame(fd, &frame) != 0 || !frame.payload)
        return 1;
    long long st = 0;
    int ok =
        (fsp_json_get_int((const char*)frame.payload, "status", &st) == 0 && st == expected_status);
    if (ok && out && out_size > 0)
        snprintf(out, out_size, "%s", (const char*)frame.payload);
    fsp_frame_free(&frame);
    return ok ? 0 : 1;
}

/* @covers: UC07, FR-2.6, NFR-E1, NFR-E2 */
static int test_fs_move_cross_directory(void) {
    CHECK(make_entry("/home/alice/mv_src", 1, alice_id, 0755, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry("/home/alice/mv_src/doc.txt", 0, alice_id, 0644, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry("/home/alice/mv_dst", 1, alice_id, 0755, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry("/home/alice/mv_dir", 1, alice_id, 0755, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry("/home/alice/mv_dir/child.txt", 0, alice_id, 0644, FSP_LEVEL_PRIVATE) == 0,
          "setup move fixtures");

    /* 1. Move file across directories */
    CHECK(dest_command(alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice/mv_src/doc.txt",
                       "/home/alice/mv_dst/moved.txt", 200, NULL, 0) == 0,
          "move file across folders -> 200");
    fsp_path_meta_t m;
    CHECK(fsp_perm_get_meta("/home/alice/mv_src/doc.txt", &m) != 0 &&
              fsp_perm_get_meta("/home/alice/mv_dst/moved.txt", &m) == 0 && m.owner_id == alice_id,
          "moved file metadata shifted cleanly");

    /* 2. Move directory across directories -> descendants move with it */
    CHECK(dest_command(alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice/mv_dir",
                       "/home/alice/mv_dst/mv_dir_new", 200, NULL, 0) == 0,
          "move directory across folders -> 200");
    CHECK(fsp_perm_get_meta("/home/alice/mv_dir/child.txt", &m) != 0 &&
              fsp_perm_get_meta("/home/alice/mv_dst/mv_dir_new/child.txt", &m) == 0,
          "descendant metadata moved with directory");

    /* 3. Conflict: moving onto existing target -> 409 */
    CHECK(dest_command(alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice/mv_dst/moved.txt",
                       "/home/alice/mv_dst/mv_dir_new/child.txt", 409, NULL, 0) == 0,
          "move onto existing target -> 409");

    /* 4. Self-subtree guard: moving dir into itself -> 400 */
    CHECK(dest_command(alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice/mv_dst/mv_dir_new",
                       "/home/alice/mv_dst/mv_dir_new/nested", 400, NULL, 0) == 0,
          "move directory into itself -> 400");

    /* 5. Authz & sandbox & protected root guards -> 403 */
    CHECK(dest_command(bob_fd, bob_token, FSP_EV_FS_MOVE, "/home/alice/mv_dst/moved.txt",
                       "/home/bob/stolen.txt", 403, NULL, 0) == 0,
          "bob denied moving alice's private file -> 403");
    CHECK(dest_command(alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice/mv_dst/moved.txt",
                       "/home/bob/injected.txt", 403, NULL, 0) == 0,
          "alice denied moving into bob's private home -> 403");
    CHECK(dest_command(alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice", "/home/alice_moved",
                       403, NULL, 0) == 0,
          "protected /home/alice cannot be moved -> 403");
    CHECK(dest_command(alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice/mv_dst/moved.txt",
                       "/home/alice/../../../etc/evil", 403, NULL, 0) == 0,
          "path traversal in dest_path -> 403");
    CHECK(dest_command(alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice/mv_dst/moved.txt",
                       "/home/alice/mv_dst/bad.part", 403, NULL, 0) == 0,
          "move to .part destination -> 403");
    return 0;
}

/* @covers: UC07, FR-2.6, FR-6.7, NFR-B1, NFR-E1, NFR-E2 */
static int test_fs_copy_file_and_directory_zero_leak(void) {
    /* 1. Seed a >64KB file (130 KB) for multi-block streaming copy */
    CHECK(make_entry("/home/alice/cp_big.bin", 0, alice_id, 0644, FSP_LEVEL_PUBLIC) == 0,
          "create cp_big.bin");
    FILE* f = fopen("storage/server_root/home/alice/cp_big.bin", "wb");
    CHECK(f != NULL, "open cp_big.bin for write");
    unsigned char blk[4096];
    for (size_t i = 0; i < sizeof(blk); ++i)
        blk[i] = (unsigned char)((i * 19 + 7) & 0xff);
    for (int k = 0; k < 33; ++k) /* 132 KB > 2 x 64 KB chunks */
        CHECK(fwrite(blk, 1, sizeof(blk), f) == sizeof(blk), "write cp_big.bin");
    CHECK(fclose(f) == 0, "close cp_big.bin");

    /* 2. Bob copies Alice's PUBLIC read-only file into /home/bob/copied_big.bin */
    char resp[512] = {0};
    CHECK(dest_command(bob_fd, bob_token, FSP_EV_FS_COPY, "/home/alice/cp_big.bin",
                       "/home/bob/copied_big.bin", 201, resp, sizeof(resp)) == 0,
          "bob copies alice PUBLIC >64KB file -> 201");
    fsp_path_meta_t m;
    CHECK(fsp_perm_get_meta("/home/bob/copied_big.bin", &m) == 0 && m.owner_id == bob_id &&
              m.sharing_level == FSP_LEVEL_PRIVATE,
          "copied file belongs to bob and is PRIVATE in /home/bob");
    struct stat st_src, st_dst;
    CHECK(stat("storage/server_root/home/alice/cp_big.bin", &st_src) == 0 &&
              stat("storage/server_root/home/bob/copied_big.bin", &st_dst) == 0 &&
              st_src.st_size == st_dst.st_size && st_dst.st_size == 33 * 4096,
          "copied >64KB file size matches exactly");

    /* 3. Recursive directory copy with Zero-Leak skipping unreadable PRIVATE child */
    CHECK(make_entry("/home/alice/cp_tree", 1, alice_id, 0755, FSP_LEVEL_PUBLIC) == 0 &&
              make_entry("/home/alice/cp_tree/pub.txt", 0, alice_id, 0644, FSP_LEVEL_PUBLIC) == 0 &&
              make_entry("/home/alice/cp_tree/secret.txt", 0, alice_id, 0600, FSP_LEVEL_PRIVATE) ==
                  0 &&
              make_entry("/home/alice/cp_tree/sub", 1, alice_id, 0755, FSP_LEVEL_PUBLIC) == 0 &&
              make_entry("/home/alice/cp_tree/sub/nested.txt", 0, alice_id, 0644,
                         FSP_LEVEL_PUBLIC) == 0,
          "setup recursive copy tree");
    CHECK(dest_command(bob_fd, bob_token, FSP_EV_FS_COPY, "/home/alice/cp_tree",
                       "/home/bob/bob_tree", 201, resp, sizeof(resp)) == 0,
          "bob recursively copies PUBLIC tree -> 201");
    long long skipped = -1;
    CHECK(fsp_json_get_int(resp, "skipped", &skipped) == 0 && skipped == 1,
          "recursive copy reports skipped=1 for Alice's PRIVATE child");
    CHECK(fsp_perm_get_meta("/home/bob/bob_tree/pub.txt", &m) == 0 && m.owner_id == bob_id &&
              fsp_perm_get_meta("/home/bob/bob_tree/sub/nested.txt", &m) == 0 &&
              m.owner_id == bob_id,
          "readable descendants copied and owned by bob");
    CHECK(fsp_perm_get_meta("/home/bob/bob_tree/secret.txt", &m) != 0 &&
              access("storage/server_root/home/bob/bob_tree/secret.txt", F_OK) != 0,
          "Zero-Leak: Alice's PRIVATE file was NOT copied into bob_tree");

    /* 4. Guards: conflict 409, self-subtree 400, authz 403, traversal 403, .part 403 */
    CHECK(dest_command(bob_fd, bob_token, FSP_EV_FS_COPY, "/home/alice/cp_big.bin",
                       "/home/bob/copied_big.bin", 409, NULL, 0) == 0,
          "copy onto existing destination -> 409");
    CHECK(dest_command(bob_fd, bob_token, FSP_EV_FS_COPY, "/home/bob/bob_tree",
                       "/home/bob/bob_tree/loop", 400, NULL, 0) == 0,
          "copy directory into its own subtree -> 400");
    CHECK(dest_command(bob_fd, bob_token, FSP_EV_FS_COPY, "/home/alice/cp_tree/secret.txt",
                       "/home/bob/stolen.txt", 403, NULL, 0) == 0,
          "copy unreadable PRIVATE file -> 403");
    CHECK(dest_command(bob_fd, bob_token, FSP_EV_FS_COPY, "/home/alice/cp_big.bin",
                       "/home/alice/bob_inject.bin", 403, NULL, 0) == 0,
          "copy into unwritable parent -> 403");
    CHECK(dest_command(bob_fd, bob_token, FSP_EV_FS_COPY, "/home/alice/cp_big.bin",
                       "/home/bob/../../../etc/evil", 403, NULL, 0) == 0,
          "copy path traversal -> 403");
    CHECK(dest_command(bob_fd, bob_token, FSP_EV_FS_COPY, "/home/alice/cp_big.bin",
                       "/home/bob/bad.part", 403, NULL, 0) == 0,
          "copy to .part destination -> 403");
    CHECK_NO_PART_FILES("storage/server_root/home/bob");
    return 0;
}

static int dest_conflict_command(int fd, const char* token, const char* event, const char* path,
                                 const char* dest_path, const char* conflict, int expected_status,
                                 char* out_json, size_t out_size) {
    char fields[8192], req[8200];
    fsp_json_fields_t jf;
    fsp_jf_init(&jf, fields, sizeof(fields));
    if (token)
        fsp_jf_str(&jf, "token", token);
    if (path)
        fsp_jf_str(&jf, "path", path);
    if (dest_path)
        fsp_jf_str(&jf, "dest_path", dest_path);
    if (conflict && conflict[0] != '\0')
        fsp_jf_str(&jf, "conflict", conflict);
    if (jf.overflow)
        return -1;
    int n = snprintf(req, sizeof(req), "{%s}", fields);
    if (n <= 0 || (size_t)n >= sizeof(req))
        return -1;
    return exchange(fd, event, req, expected_status, out_json, out_size);
}

/* @covers: UC09, FR-3.2, FR-6.1, NFR-A1, NFR-E2 */
static int test_fs_copy_move_conflict_modes(void) {
    char resp[1024], resolved[FSP_PATH_MAX];
    fsp_path_meta_t m;

    /* Setup workspace */
    CHECK(make_entry("/home/alice/cf_box", 1, alice_id, 0700, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry("/home/alice/cf_box/report.txt", 0, alice_id, 0600, FSP_LEVEL_PRIVATE) ==
                  0 &&
              make_entry("/home/alice/cf_box/new.txt", 0, alice_id, 0600, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry("/home/alice/cf_box/sub_a", 1, alice_id, 0700, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry("/home/alice/cf_box/sub_a/a.txt", 0, alice_id, 0600, FSP_LEVEL_PRIVATE) ==
                  0 &&
              make_entry("/home/alice/cf_box/sub_b", 1, alice_id, 0700, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry("/home/alice/cf_box/sub_b/old.txt", 0, alice_id, 0600,
                         FSP_LEVEL_PRIVATE) == 0,
          "setup conflict workspace");
    FILE* f1 = fopen("storage/server_root/home/alice/cf_box/report.txt", "wb");
    FILE* f2 = fopen("storage/server_root/home/alice/cf_box/new.txt", "wb");
    CHECK(f1 && f2 && fwrite("OLD-DATA", 1, 8, f1) == 8 && fwrite("NEW-DATA-99", 1, 11, f2) == 11,
          "seed file contents");
    fclose(f1);
    fclose(f2);

    /* 1. Invalid conflict value -> 400 fail-closed */
    CHECK(dest_conflict_command(alice_fd, alice_token, FSP_EV_FS_COPY, "/home/alice/cf_box/new.txt",
                                "/home/alice/cf_box/report.txt", "invalid_mode", 400, NULL, 0) == 0,
          "invalid conflict mode on COPY -> 400");
    CHECK(dest_conflict_command(alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice/cf_box/new.txt",
                                "/home/alice/cf_box/report.txt", "invalid_mode", 400, NULL, 0) == 0,
          "invalid conflict mode on MOVE -> 400");

    /* 2. COPY with conflict="rename" preserves extension: report.txt -> report (1).txt -> (2) */
    CHECK(dest_conflict_command(alice_fd, alice_token, FSP_EV_FS_COPY, "/home/alice/cf_box/new.txt",
                                "/home/alice/cf_box/report.txt", "rename", 201, resp,
                                sizeof(resp)) == 0,
          "copy rename #1 -> 201");
    CHECK(fsp_json_get_str(resp, "path", resolved, sizeof(resolved)) == 0 &&
              strcmp(resolved, "/home/alice/cf_box/report (1).txt") == 0,
          "auto-renamed file #1 preserves .txt extension");
    /* Self-copy (src == dst) with conflict="rename" works like Google Drive Make a copy */
    CHECK(dest_conflict_command(alice_fd, alice_token, FSP_EV_FS_COPY,
                                "/home/alice/cf_box/report.txt", "/home/alice/cf_box/report.txt",
                                "rename", 201, resp, sizeof(resp)) == 0,
          "self-copy with rename -> 201");
    CHECK(fsp_json_get_str(resp, "path", resolved, sizeof(resolved)) == 0 &&
              strcmp(resolved, "/home/alice/cf_box/report (2).txt") == 0,
          "auto-renamed file #2 increments to (2)");
    /* Directory copy with conflict="rename" appends (1) */
    CHECK(dest_conflict_command(alice_fd, alice_token, FSP_EV_FS_COPY, "/home/alice/cf_box/sub_a",
                                "/home/alice/cf_box/sub_b", "rename", 201, resp, sizeof(resp)) == 0,
          "dir copy rename -> 201");
    CHECK(fsp_json_get_str(resp, "path", resolved, sizeof(resolved)) == 0 &&
              strcmp(resolved, "/home/alice/cf_box/sub_b (1)") == 0 &&
              fsp_perm_get_meta("/home/alice/cf_box/sub_b (1)/a.txt", &m) == 0,
          "dir auto-renamed to sub_b (1) with children intact");

    /* 3. Self-overwrite on COPY (src == dst, overwrite) MUST fail 409 */
    CHECK(dest_conflict_command(alice_fd, alice_token, FSP_EV_FS_COPY,
                                "/home/alice/cf_box/report.txt", "/home/alice/cf_box/report.txt",
                                "overwrite", 409, NULL, 0) == 0,
          "copy self-overwrite rejected 409");

    /* 4. Type mismatch overwrite (file <-> dir) MUST fail 409 */
    CHECK(dest_conflict_command(alice_fd, alice_token, FSP_EV_FS_COPY, "/home/alice/cf_box/new.txt",
                                "/home/alice/cf_box/sub_b", "overwrite", 409, NULL, 0) == 0,
          "file overwriting dir -> 409");
    CHECK(dest_conflict_command(alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice/cf_box/sub_a",
                                "/home/alice/cf_box/report.txt", "overwrite", 409, NULL, 0) == 0,
          "dir overwriting file -> 409");

    /* 5. COPY overwrite file replaces bytes atomically */
    CHECK(dest_conflict_command(alice_fd, alice_token, FSP_EV_FS_COPY, "/home/alice/cf_box/new.txt",
                                "/home/alice/cf_box/report.txt", "overwrite", 201, resp,
                                sizeof(resp)) == 0,
          "copy overwrite file -> 201");
    char buf[32] = {0};
    FILE* check_f = fopen("storage/server_root/home/alice/cf_box/report.txt", "rb");
    CHECK(
        check_f && fread(buf, 1, sizeof(buf) - 1, check_f) == 11 && strcmp(buf, "NEW-DATA-99") == 0,
        "overwritten file has new bytes");
    fclose(check_f);

    /* 6. COPY overwrite folder replaces tree and removes old children */
    CHECK(dest_conflict_command(alice_fd, alice_token, FSP_EV_FS_COPY, "/home/alice/cf_box/sub_a",
                                "/home/alice/cf_box/sub_b", "overwrite", 201, resp,
                                sizeof(resp)) == 0,
          "copy overwrite folder -> 201");
    CHECK(fsp_perm_get_meta("/home/alice/cf_box/sub_b/a.txt", &m) == 0 &&
              fsp_perm_get_meta("/home/alice/cf_box/sub_b/old.txt", &m) != 0 &&
              access("storage/server_root/home/alice/cf_box/sub_b/old.txt", F_OK) != 0,
          "overwritten folder contains new child and old child is gone");

    /* 7. MOVE with conflict="rename" and conflict="overwrite" */
    CHECK(dest_conflict_command(
              alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice/cf_box/report (2).txt",
              "/home/alice/cf_box/report.txt", "rename", 200, resp, sizeof(resp)) == 0,
          "move rename -> 200");
    CHECK(fsp_json_get_str(resp, "path", resolved, sizeof(resolved)) == 0 &&
              strcmp(resolved, "/home/alice/cf_box/report (2).txt") != 0 &&
              strcmp(resolved, "/home/alice/cf_box/report (1).txt") != 0 &&
              fsp_perm_get_meta(resolved, &m) == 0,
          "move rename assigns next free suffixed name");
    CHECK(dest_conflict_command(alice_fd, alice_token, FSP_EV_FS_MOVE, "/home/alice/cf_box/sub_a",
                                "/home/alice/cf_box/sub_b", "overwrite", 200, resp,
                                sizeof(resp)) == 0,
          "move overwrite folder -> 200");
    CHECK(fsp_perm_get_meta("/home/alice/cf_box/sub_a", &m) != 0 &&
              fsp_perm_get_meta("/home/alice/cf_box/sub_b/a.txt", &m) == 0,
          "moved folder replaced sub_b cleanly");

    /* 8. Security guard: folder overwrite blocked 403 if a descendant lacks WRITE permission */
    CHECK(make_entry("/home/alice/cf_shared", 1, alice_id, 0700, FSP_LEVEL_SHARED) == 0 &&
              fsp_perm_grant(alice_id, "/home/alice/cf_shared", bob_id,
                             FSP_ACCESS_READ | FSP_ACCESS_WRITE) == 200 &&
              make_entry("/home/alice/cf_shared/target_dir", 1, alice_id, 0700, FSP_LEVEL_SHARED) ==
                  0 &&
              fsp_perm_grant(alice_id, "/home/alice/cf_shared/target_dir", bob_id,
                             FSP_ACCESS_READ | FSP_ACCESS_WRITE) == 200 &&
              make_entry("/home/alice/cf_shared/target_dir/alice_locked.txt", 0, alice_id, 0600,
                         FSP_LEVEL_PRIVATE) == 0 &&
              make_entry("/home/bob/bob_src_dir", 1, bob_id, 0700, FSP_LEVEL_PRIVATE) == 0 &&
              make_entry("/home/bob/bob_src_dir/b.txt", 0, bob_id, 0600, FSP_LEVEL_PRIVATE) == 0,
          "setup unwritable descendant test");
    CHECK(dest_conflict_command(bob_fd, bob_token, FSP_EV_FS_COPY, "/home/bob/bob_src_dir",
                                "/home/alice/cf_shared/target_dir", "overwrite", 403, NULL, 0) == 0,
          "bob cannot overwrite folder containing alice's PRIVATE child -> 403");
    CHECK(fsp_perm_get_meta("/home/alice/cf_shared/target_dir/alice_locked.txt", &m) == 0 &&
              access("storage/server_root/home/alice/cf_shared/target_dir/alice_locked.txt",
                     F_OK) == 0,
          "alice's locked child remains intact after denied overwrite");

    CHECK_NO_PART_FILES("storage/server_root/home/alice/cf_box");
    CHECK_NO_PART_FILES("storage/server_root/home/alice/cf_shared");
    CHECK_NO_PART_FILES("storage/server_root/home/bob");
    return 0;
}

static int run_tests(void) {
    int count = 0;
    RUN_TEST(test_navigation_and_listing, count);
    RUN_TEST(test_auth_permissions_and_bad_paths, count);
    RUN_TEST(test_rename_delete_and_persistence, count);
    RUN_TEST(test_database_failures, count);
    RUN_TEST(test_disk_failures_restore_metadata, count);
    RUN_TEST(test_registration_and_malformed_requests, count);
    RUN_TEST(test_rename_path_length, count);
    RUN_TEST(test_five_clients, count);
    RUN_TEST(test_group_workspace_and_inheritance, count);
    RUN_TEST(test_fs_move_cross_directory, count);
    RUN_TEST(test_fs_copy_file_and_directory_zero_leak, count);
    RUN_TEST(test_fs_copy_move_conflict_modes, count);
    RUN_TEST(test_logout, count);
    RUN_TEST(test_large_listing, count);
    printf("M3.2: %d integration test groups passed\n", count);
    return 0;
}

static int remove_fixture_entry(const char* path, const struct stat* st, int type,
                                struct FTW* info) {
    (void)st;
    (void)type;
    (void)info;
    return remove(path);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    int fds_before = fsp_test_count_open_fds();
    int result = setup();
    if (result == 0)
        result = run_tests();
    if (alice_fd >= 0)
        close(alice_fd);
    if (bob_fd >= 0)
        close(bob_fd);
    if (extra_fd >= 0)
        close(extra_fd);
    if (server) {
        fsp_server_request_stop(server);
        if (server_started)
            pthread_join(server_thread, NULL);
        fsp_server_destroy(server);
    }
    dispatcher_reset();
    if (result == 0) {
        fsp_path_meta_t meta;
        /* All client threads are stopped before reloading shared DB state. */
        if (fsp_perm_db_init("storage/permissions.json") != 0 ||
            fsp_perm_get_meta("/home/alice/renamed/child/data.txt", &meta) != 0 ||
            meta.owner_id != alice_id || fsp_perm_get_meta("/home/alice/docs", &meta) == 0 ||
            fsp_perm_get_meta("/home/carol/quo\"te", &meta) != 0) {
            fprintf(stderr, "[FAIL] permission metadata did not survive DB reload\n");
            result = 1;
        }
    }
    fsp_session_destroy_all();
    fsp_user_db_destroy();
    fsp_perm_db_destroy();
    if (original_cwd[0] && chdir(original_cwd) != 0)
        result = 1;
    /* mkdtemp supplies the absolute /tmp path; never follow fixture symlinks. */
    if (strstr(fixture, "XXXXXX") == NULL &&
        nftw(fixture, remove_fixture_entry, 16, FTW_DEPTH | FTW_PHYS) != 0)
        result = 1;
    CHECK_NO_FD_LEAK(fds_before);
    return result;
}
