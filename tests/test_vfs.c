#define _XOPEN_SOURCE 700

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "server/fsp_perm.h"
#include "server/fsp_user.h"
#include "server/fsp_vfs.h"
#include "test_util.h"

/* Isolated real filesystem: never use the project's production storage. */
static char fixture[] = "/tmp/fsp_vfs_XXXXXX";
static char original_cwd[PATH_MAX];
static char root[PATH_MAX];
static int cleanup_failed;

static const char* links[] = {
    "storage/server_root/home/an/escape",   "storage/server_root/home/an/prefix",
    "storage/server_root/home/an/inside",   "storage/server_root/home/an/leaf",
    "storage/server_root/home/an/dangling", "storage/server_root/home/an/loop",
};
static const char* files[] = {"storage/server_root/home/an/docs/report.txt", "outside/secret",
                              "storage/server_root_evil/secret"};
static const char* dirs[] = {"storage/server_root/home/an/docs",
                             "storage/server_root/home/an",
                             "storage/server_root/home",
                             "storage/server_root",
                             "storage/server_root_evil",
                             "storage",
                             "outside"};

static void cleanup(void) {
    if (chdir(fixture) != 0)
        return;
    for (size_t i = 0; i < sizeof(links) / sizeof(links[0]); ++i)
        if (unlink(links[i]) != 0 && errno != ENOENT)
            cleanup_failed = 1;
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
        if (unlink(files[i]) != 0 && errno != ENOENT)
            cleanup_failed = 1;
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i)
        if (rmdir(dirs[i]) != 0 && errno != ENOENT)
            cleanup_failed = 1;
    if (chdir(original_cwd) != 0 || rmdir(fixture) != 0)
        cleanup_failed = 1;
}

static int setup(void) {
    CHECK(getcwd(original_cwd, sizeof(original_cwd)) != NULL, "save cwd");
    CHECK(mkdtemp(fixture) != NULL, "create isolated fixture");
    CHECK(chdir(fixture) == 0, "enter fixture");
    /* Create directories in parent-first order. */
    const char* parents[] = {"storage",
                             "storage/server_root",
                             "storage/server_root/home",
                             "storage/server_root/home/an",
                             "storage/server_root/home/an/docs",
                             "outside",
                             "storage/server_root_evil"};
    for (size_t i = 0; i < sizeof(parents) / sizeof(parents[0]); ++i)
        CHECK(mkdir(parents[i], 0700) == 0, "create fixture directory");
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i) {
        FILE* fp = fopen(files[i], "w");
        CHECK(fp != NULL, "create fixture file");
        int wrote = fputs("real fixture data\n", fp);
        int closed = fclose(fp);
        CHECK(wrote >= 0 && closed == 0, "write and close fixture file");
    }
    CHECK(realpath("storage/server_root", root) != NULL, "canonical fixture root");
    CHECK(symlink("../../../../outside", links[0]) == 0, "outside directory symlink");
    CHECK(symlink("../../../../storage/server_root_evil", links[1]) == 0,
          "sibling sharing root prefix");
    CHECK(symlink("docs", links[2]) == 0, "inside directory symlink");
    CHECK(symlink("../../../../outside/secret", links[3]) == 0, "outside file symlink");
    CHECK(symlink("../../../../outside/missing", links[4]) == 0, "dangling outside symlink");
    CHECK(symlink("loop", links[5]) == 0, "symlink loop");
    return 0;
}

static int expect_path(const char* cwd, const char* input, bool must_exist,
                       const char* expected_virtual, const char* expected_suffix) {
    char vpath[FSP_PATH_MAX], disk[PATH_MAX], expected[PATH_MAX];
    CHECK(vfs_resolve(cwd, input, must_exist, vpath, sizeof(vpath), disk, sizeof(disk)) ==
              FSP_STATUS_OK,
          "resolve valid path");
    CHECK(strcmp(vpath, expected_virtual) == 0, "normalized virtual path");
    int n = snprintf(expected, sizeof(expected), "%s%s", root, expected_suffix);
    CHECK(n >= 0 && (size_t)n < sizeof(expected), "expected disk path fits");
    CHECK(strcmp(disk, expected) == 0, "canonical disk path matches fixture");
    return 0;
}

/* @covers: UC04, UC05, FR-2.1, FR-2.2, FR-2.3, NFR-E1, NFR-G1 */
static int test_valid_paths(void) {
    CHECK(expect_path("/", "/", true, "/", "") == 0, "virtual root");
    CHECK(expect_path("/home/an", "docs/report.txt", true, "/home/an/docs/report.txt",
                      "/home/an/docs/report.txt") == 0,
          "relative file");
    CHECK(expect_path("/home/an", "//home/./an/docs/../docs//report.txt", true,
                      "/home/an/docs/report.txt", "/home/an/docs/report.txt") == 0,
          "absolute path ignores cwd and normalizes components");
    CHECK(expect_path("/home/an", "../..", true, "/", "") == 0, "up exactly to root");
    CHECK(expect_path("/home/an", ".", true, "/home/an", "/home/an") == 0, "current dir");
    CHECK(expect_path("/", "/home/an/inside/report.txt", true, "/home/an/inside/report.txt",
                      "/home/an/docs/report.txt") == 0,
          "symlink staying inside root");
    CHECK(expect_path("/home/an", "inside/new.txt", false, "/home/an/inside/new.txt",
                      "/home/an/docs/new.txt") == 0,
          "creation resolves parent symlink");
    CHECK(expect_path("/", "/new.txt", false, "/new.txt", "/new.txt") == 0,
          "creation directly under root");
    CHECK(expect_path("/home/an", "docs/report.txt", false, "/home/an/docs/report.txt",
                      "/home/an/docs/report.txt") == 0,
          "creation mode also checks existing entry");
    CHECK(access("storage/server_root/new.txt", F_OK) == -1 && errno == ENOENT,
          "resolver does not create files");
    return 0;
}

/* @covers: UC04, UC05, UC06, UC07, FR-2.1, FR-2.2, NFR-E1, NFR-G1 */
static int test_rejected_paths(void) {
    const struct {
        const char* cwd;
        const char* input;
        bool must_exist;
        fsp_status_t status;
    } cases[] = {
        {"/", "../../../../etc/passwd", true, FSP_STATUS_FORBIDDEN},
        {"/home/an", "../../..", true, FSP_STATUS_FORBIDDEN},
        {"/", "/../home/an", false, FSP_STATUS_FORBIDDEN},
        {"/home/an", "escape/secret", true, FSP_STATUS_FORBIDDEN},
        {"/home/an", "escape/new.txt", false, FSP_STATUS_FORBIDDEN},
        {"/home/an", "escape/missing", true, FSP_STATUS_FORBIDDEN},
        {"/home/an", "prefix/secret", true, FSP_STATUS_FORBIDDEN},
        {"/home/an", "prefix/new.txt", false, FSP_STATUS_FORBIDDEN},
        {"/home/an", "escape", false, FSP_STATUS_FORBIDDEN},
        {"/home/an", "leaf", true, FSP_STATUS_FORBIDDEN},
        {"/home/an", "leaf", false, FSP_STATUS_FORBIDDEN},
        {"/home/an", "dangling", false, FSP_STATUS_FORBIDDEN},
        {"/home/an", "loop", true, FSP_STATUS_FORBIDDEN},
        {"/home/an", "loop", false, FSP_STATUS_FORBIDDEN},
        {"/home/an", "missing", true, FSP_STATUS_NOT_FOUND},
        {"/home/an", "missing/new.txt", false, FSP_STATUS_NOT_FOUND},
        {"/home/an", "docs/report.txt/new.txt", false, FSP_STATUS_NOT_FOUND},
        {"relative", "docs", true, FSP_STATUS_BAD_REQUEST},
        {"/", "", true, FSP_STATUS_BAD_REQUEST},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char cwd[FSP_PATH_MAX], vpath[FSP_PATH_MAX] = "stale", disk[PATH_MAX] = "stale";
        snprintf(cwd, sizeof(cwd), "%s", cases[i].cwd);
        fsp_status_t status = vfs_resolve(cwd, cases[i].input, cases[i].must_exist, vpath,
                                          sizeof(vpath), disk, sizeof(disk));
        if (status != cases[i].status)
            fprintf(stderr, "case %zu (%s): got %d, expected %d\n", i, cases[i].input, status,
                    cases[i].status);
        CHECK(status == cases[i].status, "reject unsafe or missing path");
        CHECK(vpath[0] == '\0' && disk[0] == '\0', "clear stale outputs on failure");
        CHECK(strcmp(cwd, cases[i].cwd) == 0, "failed resolution preserves session cwd");
    }
    return 0;
}

/* @covers: UC04, UC05, NFR-E1, NFR-G1 */
static int test_buffer_bounds(void) {
    char vpath[FSP_PATH_MAX], disk[PATH_MAX], long_input[FSP_PATH_MAX + 1];
    memset(long_input, 'a', sizeof(long_input) - 1);
    long_input[sizeof(long_input) - 1] = '\0';
    CHECK(vfs_resolve("/", long_input, false, vpath, sizeof(vpath), disk, sizeof(disk)) ==
              FSP_STATUS_BAD_REQUEST,
          "reject overlong input");
    long_input[FSP_PATH_MAX - 1] = '\0';
    CHECK(vfs_resolve("/home/an", long_input, false, vpath, sizeof(vpath), disk, sizeof(disk)) ==
              FSP_STATUS_BAD_REQUEST,
          "reject overflow after cwd join");
    for (size_t i = 0; i < FSP_PATH_MAX - 1; ++i)
        long_input[i] = i % 2 == 0 ? '.' : '/';
    CHECK(expect_path("/", long_input, true, "/", "") == 0,
          "maximum accepted input length with normalization");
    CHECK(vfs_resolve("/", "/", true, vpath, 2, disk, strlen(root) + 1) == FSP_STATUS_OK,
          "exact output capacities include terminator");
    struct {
        char before;
        char output[1];
        char after;
    } tiny = {'A', {'X'}, 'Z'};
    CHECK(vfs_resolve("/", "/", true, tiny.output, sizeof(tiny.output), disk, sizeof(disk)) ==
              FSP_STATUS_BAD_REQUEST,
          "reject short virtual output");
    CHECK(tiny.before == 'A' && tiny.after == 'Z' && tiny.output[0] == '\0',
          "virtual output canaries intact");
    CHECK(
        vfs_resolve("/", "/", true, vpath, sizeof(vpath), tiny.output, 1) == FSP_STATUS_BAD_REQUEST,
        "reject short disk output");
    CHECK(tiny.before == 'A' && tiny.after == 'Z', "disk output canaries intact");
    CHECK(vfs_resolve(NULL, "/", true, vpath, sizeof(vpath), disk, sizeof(disk)) ==
              FSP_STATUS_BAD_REQUEST,
          "reject null cwd");
    CHECK(vfs_resolve("/", NULL, true, vpath, sizeof(vpath), disk, sizeof(disk)) ==
              FSP_STATUS_BAD_REQUEST,
          "reject null input");
    CHECK(vfs_resolve("/", "/", true, NULL, 0, disk, sizeof(disk)) == FSP_STATUS_BAD_REQUEST,
          "reject null output");
    CHECK(vfs_resolve("/", "/", true, vpath, sizeof(vpath), NULL, 0) == FSP_STATUS_BAD_REQUEST,
          "reject null disk output");
    CHECK(vfs_resolve("/", "/", true, vpath, 0, disk, sizeof(disk)) == FSP_STATUS_BAD_REQUEST,
          "reject zero capacity");
    return 0;
}

/* @covers: UC04, NFR-E1, NFR-D1 */
static int test_missing_root(void) {
    char vpath[FSP_PATH_MAX], disk[PATH_MAX];
    CHECK(chdir("outside") == 0, "enter directory without server root");
    fsp_status_t status = vfs_resolve("/", "/", true, vpath, sizeof(vpath), disk, sizeof(disk));
    CHECK(chdir(fixture) == 0, "restore fixture cwd");
    CHECK(status == FSP_STATUS_INTERNAL_SERVER_ERROR, "missing configured root fails closed");
    return 0;
}

/* @covers: UC01, FR-1.2, NFR-E1, NFR-G1 */
static int test_prepare_home_creates_missing_storage(void) {
    char empty_dir[] = "/tmp/fsp_vfs_empty_XXXXXX";
    CHECK(mkdtemp(empty_dir) != NULL, "create empty temp dir without ./storage");
    if (chdir(empty_dir) != 0) {
        rmdir(empty_dir);
        CHECK(0, "enter empty temp dir");
    }

    int init_ok =
        (fsp_user_db_init("users.json") == 0 && fsp_perm_db_init("permissions.json") == 0);
    uint32_t uid = 0;
    int reg_rc = init_ok ? fsp_user_register("freshuser", "password123", NULL, &uid) : -1;
    char home[FSP_PATH_MAX] = {0};
    fsp_status_t prep_st = (reg_rc == (int)FSP_STATUS_CREATED) ? fsp_vfs_prepare_home(uid, home)
                                                               : FSP_STATUS_INTERNAL_SERVER_ERROR;

    struct stat st;
    int dir_ok = (stat("storage/server_root/home/freshuser", &st) == 0 && S_ISDIR(st.st_mode));
    fsp_path_meta_t meta;
    int meta_ok = (fsp_perm_get_meta("/home/freshuser", &meta) == 0 && meta.owner_id == uid &&
                   meta.perm_bits == 0755 && meta.sharing_level == FSP_LEVEL_PRIVATE);

    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    unlink("users.json");
    unlink("permissions.json");
    rmdir("storage/server_root/home/freshuser");
    rmdir("storage/server_root/home");
    rmdir("storage/server_root");
    rmdir("storage");
    int chdir_ok = (chdir(fixture) == 0);
    rmdir(empty_dir);

    CHECK(init_ok, "initialize DBs in empty dir");
    CHECK(reg_rc == (int)FSP_STATUS_CREATED, "register freshuser");
    CHECK(prep_st == FSP_STATUS_OK, "prepare_home creates missing ./storage parent dirs");
    CHECK(strcmp(home, "/home/freshuser") == 0, "prepare_home returns /home/freshuser");
    CHECK(dir_ok, "physical /home/freshuser directory created");
    CHECK(meta_ok, "home metadata registered as 0755 PRIVATE");
    CHECK(chdir_ok, "restore fixture cwd");
    return 0;
}

/* @covers: UC04, UC05, UC06, NFR-E1, NFR-G1, NFR-G6 */
static int test_nfr_g6_vfs_boundary_and_control_char_fuzz(void) {
    char vpath[FSP_PATH_MAX], disk[PATH_MAX];
    int rc = 0;

    /* 1. Đường dẫn ảo biên đúng 511B gồm các thành phần <= 100B (< NAME_MAX=255),
     *    512B & 1024B bị từ chối 400 BAD_REQUEST */
    char seg[101];
    memset(seg, 'd', 100);
    seg[100] = '\0';
    char pdir[FSP_PATH_MAX] = "/home/an";
    char ddirs[4][PATH_MAX];
    int created_depth = 0;
    char ddir[PATH_MAX] = "storage/server_root/home/an";
    for (int depth = 0; depth < 4; ++depth) {
        size_t pl = strlen(pdir), dl = strlen(ddir);
        snprintf(pdir + pl, sizeof(pdir) - pl, "/%s", seg);
        snprintf(ddir + dl, sizeof(ddir) - dl, "/%s", seg);
        snprintf(ddirs[depth], sizeof(ddirs[depth]), "%s", ddir);
        if (mkdir(ddir, 0755) != 0) {
            fprintf(stderr, "[FAIL] create nested dir depth %d\n", depth);
            rc = 1;
            goto cleanup;
        }
        created_depth = depth + 1;
    }
    /* pdir = 8 + 4*101 = 412B -> thêm '/' + 98B leaf = đúng 511B */
    char leaf98[99];
    memset(leaf98, 'f', 98);
    leaf98[98] = '\0';
    char p511[FSP_PATH_MAX];
    int n511 = snprintf(p511, sizeof(p511), "%s/%s", pdir, leaf98);
    if (n511 != 511 || strlen(p511) != 511u ||
        vfs_resolve("/", p511, false, vpath, sizeof(vpath), disk, sizeof(disk)) != FSP_STATUS_OK ||
        strlen(vpath) != 511u || strcmp(vpath, p511) != 0) {
        fprintf(stderr, "[FAIL] 511B multi-component virtual path resolution\n");
        rc = 1;
        goto cleanup;
    }

    char p512[513];
    p512[0] = '/';
    memset(p512 + 1, 'a', 511);
    p512[512] = '\0';
    if (vfs_resolve("/", p512, false, vpath, sizeof(vpath), disk, sizeof(disk)) !=
        FSP_STATUS_BAD_REQUEST) {
        fprintf(stderr, "[FAIL] 512B virtual path rejected with 400\n");
        rc = 1;
        goto cleanup;
    }

    char p1024[1025];
    p1024[0] = '/';
    memset(p1024 + 1, 'b', 1023);
    p1024[1024] = '\0';
    if (vfs_resolve("/", p1024, false, vpath, sizeof(vpath), disk, sizeof(disk)) !=
        FSP_STATUS_BAD_REQUEST) {
        fprintf(stderr, "[FAIL] 1024B virtual path rejected with 400\n");
        rc = 1;
        goto cleanup;
    }

    /* 2. Ký tự điều khiển (\t, \n, \r, \x01, \x7f) bị chặn ngay tại vfs_resolve() */
    const char* bad_ctrl[] = {
        "/home/an/bad\tname.txt", "/home/an/bad\nname.txt", "/home/an/bad\rname.txt",
        "/home/an/bad\x01name",   "/home/an/bad\x7fname",
    };
    for (size_t i = 0; i < sizeof(bad_ctrl) / sizeof(bad_ctrl[0]); ++i) {
        if (vfs_resolve("/", bad_ctrl[i], false, vpath, sizeof(vpath), disk, sizeof(disk)) !=
            FSP_STATUS_BAD_REQUEST) {
            fprintf(stderr, "[FAIL] vfs_resolve rejects control chars in input #%zu\n", i);
            rc = 1;
            goto cleanup;
        }
    }
    if (vfs_resolve("/home/an\tbad", "file.txt", false, vpath, sizeof(vpath), disk, sizeof(disk)) !=
        FSP_STATUS_BAD_REQUEST) {
        fprintf(stderr, "[FAIL] vfs_resolve rejects control chars in cwd\n");
        rc = 1;
        goto cleanup;
    }

cleanup:
    for (int d = created_depth - 1; d >= 0; --d) {
        if (rmdir(ddirs[d]) != 0)
            rc = 1;
    }
    return rc;
}

static int run_tests(void) {
    int fds_before = fsp_test_count_open_fds();
    int count = 0;
    RUN_TEST(test_valid_paths, count);
    RUN_TEST(test_rejected_paths, count);
    RUN_TEST(test_buffer_bounds, count);
    RUN_TEST(test_missing_root, count);
    RUN_TEST(test_prepare_home_creates_missing_storage, count);
    RUN_TEST(test_nfr_g6_vfs_boundary_and_control_char_fuzz, count);
    CHECK_NO_FD_LEAK(fds_before);
    printf("VFS: %d test groups passed\n", count);
    return 0;
}

int main(void) {
    int fds_before = fsp_test_count_open_fds();
    int result = setup();
    if (result == 0)
        result = run_tests();
    cleanup();
    if (fds_before >= 0) {
        int fds_after = fsp_test_count_open_fds();
        if (fds_after >= 0 && fds_after != fds_before) {
            fprintf(stderr, "[FAIL] File descriptor leak in main (%d -> %d)\n", fds_before,
                    fds_after);
            result = 1;
        }
    }
    if (cleanup_failed)
        fprintf(stderr, "[FAIL] fixture cleanup\n");
    return result != 0 || cleanup_failed;
}
