#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "common/FSPProtocol.h"
#include "common/fsp_json.h"
#include "common/fsp_packet.h"
#include "common/fsp_sha256.h"
#include "common/fsp_socket.h"
#include "server/fsp_auth_handler.h"
#include "server/fsp_dispatcher.h"
#include "server/fsp_perm.h"
#include "server/fsp_server.h"
#include "server/fsp_session.h"
#include "server/fsp_user.h"
#include "server/fsp_vfs.h"
#include "test_util.h"

#define FAIL_IF(cond, msg)                                                                  \
    do {                                                                                    \
        if ((cond)) {                                                                       \
            fprintf(stderr, "[FAIL] %s (%s) at %s:%d\n", (msg), #cond, __FILE__, __LINE__); \
            rc = 1;                                                                         \
            goto cleanup;                                                                   \
        }                                                                                   \
    } while (0)

static int g_checks = 0;

/* 1. Kiểm thử SHA-256 theo NIST Test Vectors
 * @covers: UC01, UC02, FR-1.1, NFR-E3 */
static int test_sha256(void) {
    char hex[65];

    /* Test 1: Chuỗi rỗng */
    fsp_sha256_hex("", 0, hex);
    CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0,
          "SHA256 rỗng sai");

    /* Test 2: "abc" */
    fsp_sha256_hex("abc", 3, hex);
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
          "SHA256 'abc' sai");

    /* Test 3: "123456789" */
    fsp_sha256_hex("123456789", 9, hex);
    CHECK(strcmp(hex, "15e2b0d3c33891ebb0f1ef609ec419420c20e320ce94c65fbc8c3312448eb225") == 0,
          "SHA256 '123456789' sai");

    /* Test 4: So sánh constant-time */
    CHECK(fsp_constant_time_memcmp("secret123", "secret123", 9) == 0, "constant_time_memcmp bang");
    CHECK(fsp_constant_time_memcmp("secret123", "secret456", 9) != 0, "constant_time_memcmp khac");

    return 0;
}

/* 2. Kiểm thử Quản lý Tài khoản (UserManager)
 * @covers: UC01, UC02, FR-1.1, NFR-E3, NFR-E4 */
static int test_users(void) {
    char db_file[] = "/tmp/fsp_test_users_XXXXXX";
    int fd = mkstemp(db_file);
    close(fd);
    unlink(db_file);

    CHECK(fsp_user_db_init(db_file) == 0, "Init user db");

    uint32_t admin_id = 0, bob_id = 0;
    /* Người đầu tiên đăng ký phải là Admin (id = 1) */
    CHECK(fsp_user_register("admin", "adminpass", "Administrator", &admin_id) ==
              (int)FSP_STATUS_CREATED,
          "Register admin");
    CHECK(admin_id == 1u, "User dau tien nhan ID = 1 (binh dang nhu moi user)");

    /* Đăng ký Bob */
    CHECK(fsp_user_register("bob_smith", "password123", "Bob", &bob_id) == (int)FSP_STATUS_CREATED,
          "Register bob");
    CHECK(bob_id == 2, "Bob ID phai la 2");

    /* Đăng ký trùng tên -> 409 CONFLICT */
    CHECK(fsp_user_register("admin", "otherpass", "Fake Admin", NULL) == (int)FSP_STATUS_CONFLICT,
          "Reject duplicate username");

    /* Username không hợp lệ -> 400 BAD_REQUEST */
    CHECK(fsp_user_register("a", "short", NULL, NULL) == (int)FSP_STATUS_BAD_REQUEST,
          "Reject short username");

    /* Xác thực đăng nhập */
    fsp_user_t logged;
    CHECK(fsp_user_verify_login("admin", "adminpass", &logged) == (int)FSP_STATUS_OK,
          "Verify login admin");
    CHECK(logged.id == admin_id, "Logged id matches");
    CHECK(fsp_user_verify_login("admin", "wrongpass", NULL) == (int)FSP_STATUS_UNAUTHORIZED,
          "Reject wrong pass");
    CHECK(fsp_user_verify_login("nonexistent", "pass123", NULL) == (int)FSP_STATUS_UNAUTHORIZED,
          "Reject nonexistent user");

    /* Đọc lại từ đĩa */
    fsp_user_db_init(db_file);
    fsp_user_t bob_found;
    CHECK(fsp_user_find_by_name("bob_smith", &bob_found) == 0, "Find bob after reload");
    CHECK(bob_found.id == bob_id, "Bob ID preserved after reload");

    fsp_user_db_destroy();
    unlink(db_file);
    return 0;
}

/* 3. Kiểm thử Quản lý Phiên (SessionManager - Probe 2) */
static int test_sessions(void) {
    fsp_session_init();

    char tok[65];
    CHECK(fsp_session_create(2, "bob", tok, sizeof(tok)) == 0, "Create session");
    CHECK(strlen(tok) >= 32, "Token length >= 32");

    fsp_session_t sess;
    CHECK(fsp_session_validate(tok, &sess) == 0, "Validate valid token");
    CHECK(sess.user_id == 2, "Session user_id matches");
    CHECK(strcmp(sess.username, "bob") == 0, "Session username matches");

    /* Token giả mạo -> từ chối (Probe 2) */
    CHECK(fsp_session_validate("tok_forged_hacker_99", NULL) != 0, "Reject forged token (Probe 2)");

    /* Cập nhật thư mục CWD */
    CHECK(fsp_session_set_cwd(tok, "/home/bob/docs") == 0, "Set CWD");
    fsp_session_validate(tok, &sess);
    CHECK(strcmp(sess.cwd, "/home/bob/docs") == 0, "CWD updated");

    /* Hủy phiên (Logout) -> validate lại phải thất bại */
    CHECK(fsp_session_destroy(tok) == 0, "Destroy session");
    CHECK(fsp_session_validate(tok, NULL) != 0, "Validate destroyed session must fail");

    fsp_session_destroy_all();
    return 0;
}

/* 4. Kiểm thử Thuật toán Phân quyền 8 bước (PermissionEngine - Probe 3) */
static int test_permissions(void) {
    char user_db[] = "/tmp/fsp_test_perm_u_XXXXXX";
    int ufd = mkstemp(user_db);
    close(ufd);
    unlink(user_db);

    char perm_db[] = "/tmp/fsp_test_perm_p_XXXXXX";
    int pfd = mkstemp(perm_db);
    close(pfd);
    unlink(perm_db);

    fsp_user_db_init(user_db);
    fsp_perm_db_init(perm_db);

    uint32_t admin_id = 0, alice_id = 0, binh_id = 0;
    CHECK(fsp_user_register("admin", "password123", "Admin", &admin_id) == (int)FSP_STATUS_CREATED,
          "Register admin");
    CHECK(fsp_user_register("alice", "password123", "Alice", &alice_id) == (int)FSP_STATUS_CREATED,
          "Register alice");
    CHECK(fsp_user_register("binh", "password123", "Binh", &binh_id) == (int)FSP_STATUS_CREATED,
          "Register binh");

    /* Bước 0: Đường dẫn chưa đăng ký -> fail-closed DENY */
    CHECK(fsp_can_access(alice_id, "/untracked/file.txt", FSP_ACCESS_READ) == false,
          "Untracked path denied (Step 0)");

    /* Đăng ký /home/alice/secret.zip: level PRIVATE, perm 0666 */
    CHECK(fsp_perm_register("/home/alice/secret.zip", alice_id, 0666, FSP_LEVEL_PRIVATE) ==
              (int)FSP_STATUS_CREATED,
          "Register secret.zip");

    /* User id=1 không còn đặc quyền Admin: bị từ chối trên file PRIVATE của Alice */
    CHECK(fsp_can_access(admin_id, "/home/alice/secret.zip", FSP_ACCESS_READ) == false,
          "First user (id=1) has no Admin bypass on Alice's PRIVATE file");
    CHECK(fsp_can_access(admin_id, "/home/alice/secret.zip", FSP_ACCESS_WRITE) == false,
          "First user (id=1) denied WRITE on Alice's PRIVATE file");

    /* Bước 2: Chủ sở hữu Alice có quyền READ và SHARE */
    CHECK(fsp_can_access(alice_id, "/home/alice/secret.zip", FSP_ACCESS_READ) == true,
          "Owner allowed READ (Step 2)");
    CHECK(fsp_can_access(alice_id, "/home/alice/secret.zip", FSP_ACCESS_SHARE) == true,
          "Owner allowed SHARE (Step 2)");
    /* Vì bit 0666 có bit 0200 nên Alice có quyền WRITE */
    CHECK(fsp_can_access(alice_id, "/home/alice/secret.zip", FSP_ACCESS_WRITE) == true,
          "Owner allowed WRITE with bit 0200");

    /* Bước 3 (PROBE 3): Mức PRIVATE từ chối BÌNH mặc dù perm là 0666! */
    CHECK(fsp_can_access(binh_id, "/home/alice/secret.zip", FSP_ACCESS_READ) == false,
          "PROBE 3: PRIVATE blocks outsider even with 0666 bit");
    CHECK(fsp_can_access(binh_id, "/home/alice/secret.zip", FSP_ACCESS_WRITE) == false,
          "PROBE 3: PRIVATE blocks outsider write");

    /* Bước 6: PUBLIC level cho phép người khác ĐỌC */
    CHECK(fsp_perm_register("/public/readme.txt", alice_id, 0644, FSP_LEVEL_PUBLIC) ==
              (int)FSP_STATUS_CREATED,
          "Register public file");
    CHECK(fsp_can_access(binh_id, "/public/readme.txt", FSP_ACCESS_READ) == true,
          "PUBLIC file allows outsider READ (Step 6)");
    CHECK(fsp_can_access(binh_id, "/public/readme.txt", FSP_ACCESS_WRITE) == false,
          "PUBLIC file denies outsider WRITE (Step 6)");

    /* Bước 7: SHARED level kèm danh sách ACL */
    CHECK(fsp_perm_register("/home/alice/project.doc", alice_id, 0644, FSP_LEVEL_SHARED) ==
              (int)FSP_STATUS_CREATED,
          "Register shared file");
    CHECK(fsp_can_access(binh_id, "/home/alice/project.doc", FSP_ACCESS_READ) == false,
          "SHARED file denies before ACL grant");

    /* Cấp quyền READ cho Bình */
    CHECK(fsp_perm_grant(alice_id, "/home/alice/project.doc", binh_id, FSP_ACCESS_READ) ==
              (int)FSP_STATUS_OK,
          "Grant read to Binh");
    CHECK(fsp_can_access(binh_id, "/home/alice/project.doc", FSP_ACCESS_READ) == true,
          "SHARED file allows Binh after grant (Step 7)");
    CHECK(fsp_can_access(binh_id, "/home/alice/project.doc", FSP_ACCESS_WRITE) == false,
          "SHARED file denies ungranted write");

    /* Thu hồi quyền */
    CHECK(fsp_perm_revoke(alice_id, "/home/alice/project.doc", binh_id) == (int)FSP_STATUS_OK,
          "Revoke Binh");
    CHECK(fsp_can_access(binh_id, "/home/alice/project.doc", FSP_ACCESS_READ) == false,
          "SHARED file denies Binh after revoke");

    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    unlink(perm_db);
    unlink(user_db);
    return 0;
}

/* 5. Kiểm thử Đổi quyền Đệ quy (Recursive PERM_SET) */
static int test_recursive_perms(void) {
    char user_db[] = "/tmp/fsp_test_rec_u_XXXXXX";
    int ufd = mkstemp(user_db);
    close(ufd);
    unlink(user_db);

    char perm_db[] = "/tmp/fsp_test_rec_p_XXXXXX";
    int pfd = mkstemp(perm_db);
    close(pfd);
    unlink(perm_db);

    fsp_user_db_init(user_db);
    fsp_perm_db_init(perm_db);

    uint32_t alice_id = 0, binh_id = 0;
    CHECK(fsp_user_register("alice", "pass123", "Alice", &alice_id) == (int)FSP_STATUS_CREATED,
          "Register alice");
    CHECK(fsp_user_register("binh", "pass123", "Binh", &binh_id) == (int)FSP_STATUS_CREATED,
          "Register binh");

    fsp_perm_register("/home/alice/folder", alice_id, 0755, FSP_LEVEL_PRIVATE);
    fsp_perm_register("/home/alice/folder/sub1.txt", alice_id, 0644, FSP_LEVEL_PRIVATE);
    fsp_perm_register("/home/alice/folder/sub2.txt", alice_id, 0644, FSP_LEVEL_PRIVATE);
    fsp_perm_register("/home/alice/folder-other.txt", alice_id, 0644, FSP_LEVEL_PRIVATE);

    /* Đổi quyền đệ quy /home/alice/folder sang PUBLIC */
    CHECK(fsp_perm_set_recursive(alice_id, "/home/alice/folder", 0755, FSP_LEVEL_PUBLIC, true) ==
              (int)FSP_STATUS_OK,
          "Recursive perm_set to PUBLIC");

    /* Thư mục gốc và các con bên dưới phải thành PUBLIC */
    CHECK(fsp_can_access(binh_id, "/home/alice/folder", FSP_ACCESS_READ) == true,
          "Folder is now public");
    CHECK(fsp_can_access(binh_id, "/home/alice/folder/sub1.txt", FSP_ACCESS_READ) == true,
          "Child 1 is now public");
    CHECK(fsp_can_access(binh_id, "/home/alice/folder/sub2.txt", FSP_ACCESS_READ) == true,
          "Child 2 is now public");

    /* Tệp cùng tiền tố text nhưng KHÔNG PHẢI con (/home/alice/folder-other.txt) không bị ảnh hưởng
     */
    CHECK(fsp_can_access(binh_id, "/home/alice/folder-other.txt", FSP_ACCESS_READ) == false,
          "Sibling prefix unaffected");

    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    unlink(perm_db);
    unlink(user_db);
    return 0;
}

/* 6. Kiểm thử độ rộng buffer tuần tự hóa & ranh giới path/ACL (Slice 1)
 * @covers: UC13, FR-6.5, NFR-A5b, NFR-A5c */
static int test_perm_serialization_headroom_and_bounds(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char tmp_dir[] = "/tmp/fsp_s1_headroom_XXXXXX";
    char user_db[1024] = {0};
    char perm_db[1024] = {0};

    FAIL_IF(mkdtemp(tmp_dir) == NULL, "mkdtemp headroom dir");
    snprintf(user_db, sizeof(user_db), "%s/users.json", tmp_dir);
    snprintf(perm_db, sizeof(perm_db), "%s/permissions.json", tmp_dir);

    /* Gieo 1 user gốc id=1000000000 để 32 user kế tiếp có ID 10 chữ số (32*13=415B > 256B) */
    FILE *seed = fopen(user_db, "w");
    FAIL_IF(seed == NULL, "open seed users.json");
    fprintf(seed,
            "{\"id\":1000000000,\"username\":\"seed_root\",\"salt\":"
            "\"00112233445566778899aabbccddeeff\",\"password_hash\":"
            "\"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855\","
            "\"full_name\":\"Seed\",\"group_id\":1000000000,\"created_at\":1700000000}\n");
    FAIL_IF(fclose(seed) != 0, "close seed users.json");

    FAIL_IF(fsp_user_db_init(user_db) != 0, "init seeded user db");
    FAIL_IF(fsp_perm_db_init(perm_db) != 0, "init perm db");

    uint32_t uids[FSP_MAX_ACL_ENTRIES];
    for (size_t i = 0; i < FSP_MAX_ACL_ENTRIES; ++i) {
        char uname[32];
        snprintf(uname, sizeof(uname), "acl_user_%02zu", i);
        FAIL_IF(
            fsp_user_register(uname, "secret123", "Member", &uids[i]) != (int)FSP_STATUS_CREATED,
            "register 32 high-id ACL users");
    }
    FAIL_IF(uids[0] != 1000000001u || uids[FSP_MAX_ACL_ENTRIES - 1] != 1000000032u,
            "high user IDs sequential");

    /* full_name hợp lệ (<=100B) nhưng escape JSON vượt 256B (50 ký tự \x01 -> 300B \u0001) */
    char tricky_name[51];
    memset(tricky_name, 0x01, 50);
    tricky_name[50] = '\0';
    uint32_t esc_uid = 0;
    FAIL_IF(fsp_user_register("esc_name_usr", "secret123", tricky_name, &esc_uid) !=
                (int)FSP_STATUS_CREATED,
            "register user with heavy-escape full_name");
    FAIL_IF(fsp_user_db_init(user_db) != 0, "reload user db after heavy-escape full_name");
    fsp_user_t esc_loaded;
    FAIL_IF(fsp_user_find_by_id(esc_uid, &esc_loaded) != 0 ||
                strcmp(esc_loaded.full_name, tricky_name) != 0,
            "full_name survives JSON escape round-trip without truncation");

    /* Path dài 512 ký tự (>= sizeof(m.path)) phải bị từ chối 400 thay vì cắt cụt ngầm */
    char overlong_path[513];
    overlong_path[0] = '/';
    memset(overlong_path + 1, 'a', 511);
    overlong_path[512] = '\0';
    FAIL_IF(fsp_perm_register(overlong_path, uids[0], 0644, FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_BAD_REQUEST,
            "reject 512-byte path instead of truncating");

    /* Path hợp lệ 412 ký tự nhiều dấu " và \ -> escape > 800B (> 512B cũ) */
    char esc_path[512];
    snprintf(esc_path, sizeof(esc_path), "/home/alice/");
    size_t pos = strlen(esc_path);
    for (int i = 0; i < 200; ++i) {
        esc_path[pos++] = '"';
        esc_path[pos++] = '\\';
    }
    esc_path[pos] = '\0';
    FAIL_IF(
        fsp_perm_register(esc_path, uids[0], 0644, FSP_LEVEL_PRIVATE) != (int)FSP_STATUS_CREATED,
        "register heavy-escape path under 512B");

    /* Cấp đủ 32 ACL với user_id 10 chữ số (415B > 256B cũ) */
    FAIL_IF(fsp_perm_register("/home/alice/full_acl.txt", uids[0], 0644, FSP_LEVEL_SHARED) !=
                (int)FSP_STATUS_CREATED,
            "register full_acl.txt");
    for (size_t i = 0; i < FSP_MAX_ACL_ENTRIES; ++i) {
        FAIL_IF(fsp_perm_grant(uids[0], "/home/alice/full_acl.txt", uids[i],
                               (uint8_t)(FSP_ACCESS_READ | FSP_ACCESS_WRITE | FSP_ACCESS_SHARE)) !=
                    (int)FSP_STATUS_OK,
                "grant all 32 ACL entries");
    }

    /* Nạp lại từ đĩa và kiểm tra KHÔNG mất path lẫn ACL thứ 32 */
    FAIL_IF(fsp_perm_db_init(perm_db) != 0, "reload perm db with long path and 32 ACLs");

    fsp_path_meta_t loaded;
    FAIL_IF(fsp_perm_get_meta(esc_path, &loaded) != 0 || strcmp(loaded.path, esc_path) != 0,
            "heavy-escape path preserved after reload");
    FAIL_IF(fsp_perm_get_meta("/home/alice/full_acl.txt", &loaded) != 0,
            "full_acl.txt meta present after reload");
    FAIL_IF(loaded.acl_count != FSP_MAX_ACL_ENTRIES, "all 32 ACL entries survived reload");
    FAIL_IF(!fsp_can_access(uids[FSP_MAX_ACL_ENTRIES - 1], "/home/alice/full_acl.txt",
                            FSP_ACCESS_SHARE),
            "32nd high-id ACL user retains SHARE access after reload");

cleanup:
    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    if (perm_db[0])
        unlink(perm_db);
    if (user_db[0])
        unlink(user_db);
    rmdir(tmp_dir);
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

/* 7. Kiểm thử rollback khi lỗi lưu CSDL & dọn file .tmp (Slice 1)
 * @covers: UC01, UC13, FR-6.5, NFR-A5b, NFR-C2c */
static int test_perm_and_user_persistence_rollback(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char tmp_dir[] = "/tmp/fsp_s1_rollback_XXXXXX";
    char user_db[1024] = {0}, user_tmp[1024] = {0};
    char perm_db[1024] = {0}, perm_tmp[1024] = {0};
    char dir_as_perm[1024] = {0}, dir_as_perm_tmp[1024] = {0};
    char dir_as_user[1024] = {0}, dir_as_user_tmp[1024] = {0};

    FAIL_IF(mkdtemp(tmp_dir) == NULL, "mkdtemp rollback dir");
    snprintf(user_db, sizeof(user_db), "%s/users.json", tmp_dir);
    snprintf(user_tmp, sizeof(user_tmp), "%s/users.json.tmp", tmp_dir);
    snprintf(perm_db, sizeof(perm_db), "%s/permissions.json", tmp_dir);
    snprintf(perm_tmp, sizeof(perm_tmp), "%s/permissions.json.tmp", tmp_dir);
    snprintf(dir_as_perm, sizeof(dir_as_perm), "%s/dir_perm", tmp_dir);
    snprintf(dir_as_perm_tmp, sizeof(dir_as_perm_tmp), "%s/dir_perm.tmp", tmp_dir);
    snprintf(dir_as_user, sizeof(dir_as_user), "%s/dir_user", tmp_dir);
    snprintf(dir_as_user_tmp, sizeof(dir_as_user_tmp), "%s/dir_user.tmp", tmp_dir);

    FAIL_IF(fsp_user_db_init(user_db) != 0, "init user db");
    FAIL_IF(fsp_perm_db_init(perm_db) != 0, "init perm db");

    uint32_t admin_id = 0, alice_id = 0, binh_id = 0;
    FAIL_IF(
        fsp_user_register("admin", "password123", "Admin", &admin_id) != (int)FSP_STATUS_CREATED,
        "register admin");
    FAIL_IF(
        fsp_user_register("alice", "password123", "Alice", &alice_id) != (int)FSP_STATUS_CREATED,
        "register alice");
    FAIL_IF(fsp_user_register("binh", "password123", "Binh", &binh_id) != (int)FSP_STATUS_CREATED,
            "register binh");

    FAIL_IF(fsp_perm_register("/home/alice/doc.txt", alice_id, 0644, FSP_LEVEL_SHARED) !=
                (int)FSP_STATUS_CREATED,
            "register doc.txt");
    FAIL_IF(fsp_perm_register("/home/alice/dir", alice_id, 0755, FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_CREATED,
            "register dir");
    FAIL_IF(fsp_perm_register("/home/alice/dir/sub.txt", alice_id, 0644, FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_CREATED,
            "register sub.txt");

    /* Chặn fopen(.tmp) bằng thư mục cùng tên -> EISDIR ngay cả dưới quyền root */
    FAIL_IF(mkdir(perm_tmp, 0755) != 0, "obstruct perm .tmp with dir");

    /* fsp_perm_grant thêm mới thất bại phải trả 500 và rollback RAM */
    FAIL_IF(fsp_perm_grant(alice_id, "/home/alice/doc.txt", binh_id, FSP_ACCESS_READ) !=
                (int)FSP_STATUS_INTERNAL_SERVER_ERROR,
            "grant returns 500 when persistence fails");
    fsp_path_meta_t meta;
    FAIL_IF(fsp_can_access(binh_id, "/home/alice/doc.txt", FSP_ACCESS_READ),
            "grant rolled back in RAM on save failure");
    FAIL_IF(fsp_perm_get_meta("/home/alice/doc.txt", &meta) != 0 || meta.acl_count != 0,
            "acl_count remains 0 after failed grant");

    /* Gỡ cản trở -> cấp READ thành công */
    FAIL_IF(rmdir(perm_tmp) != 0, "remove perm .tmp obstruction");
    FAIL_IF(fsp_perm_grant(alice_id, "/home/alice/doc.txt", binh_id, FSP_ACCESS_READ) !=
                (int)FSP_STATUS_OK,
            "grant READ succeeds when disk writable");

    /* Chặn lại -> cập nhật mask, revoke và set_recursive đều phải trả 500 & rollback */
    FAIL_IF(mkdir(perm_tmp, 0755) != 0, "re-obstruct perm .tmp");

    FAIL_IF(fsp_perm_grant(alice_id, "/home/alice/doc.txt", binh_id,
                           (uint8_t)(FSP_ACCESS_READ | FSP_ACCESS_WRITE)) !=
                (int)FSP_STATUS_INTERNAL_SERVER_ERROR,
            "grant update returns 500 on save failure");
    FAIL_IF(fsp_can_access(binh_id, "/home/alice/doc.txt", FSP_ACCESS_WRITE) ||
                !fsp_can_access(binh_id, "/home/alice/doc.txt", FSP_ACCESS_READ),
            "grant update rolled back to READ-only");

    FAIL_IF(fsp_perm_revoke(alice_id, "/home/alice/doc.txt", binh_id) !=
                (int)FSP_STATUS_INTERNAL_SERVER_ERROR,
            "revoke returns 500 on save failure");
    FAIL_IF(!fsp_can_access(binh_id, "/home/alice/doc.txt", FSP_ACCESS_READ),
            "revoke rolled back in RAM on save failure");

    FAIL_IF(fsp_perm_set_recursive(alice_id, "/home/alice/dir", 0755, FSP_LEVEL_PUBLIC, true) !=
                (int)FSP_STATUS_INTERNAL_SERVER_ERROR,
            "set_recursive returns 500 on save failure");
    FAIL_IF(fsp_can_access(binh_id, "/home/alice/dir", FSP_ACCESS_READ) ||
                fsp_can_access(binh_id, "/home/alice/dir/sub.txt", FSP_ACCESS_READ),
            "set_recursive rolled back both root and child");

    FAIL_IF(rmdir(perm_tmp) != 0, "clear perm .tmp obstruction");

    /* Lỗi rename() (đích là thư mục) phải dọn sạch file .tmp */
    FAIL_IF(mkdir(dir_as_perm, 0755) != 0, "create dir_as_perm");
    FAIL_IF(fsp_perm_db_init(dir_as_perm) != 0, "init perm db pointing to dir");
    FAIL_IF(fsp_perm_register("/home/alice/fail_rename.txt", alice_id, 0644, FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_INTERNAL_SERVER_ERROR,
            "perm register returns 500 when rename fails");
    FAIL_IF(access(dir_as_perm_tmp, F_OK) == 0, "perm .tmp unlinked on rename failure");

    FAIL_IF(mkdir(dir_as_user, 0755) != 0, "create dir_as_user");
    FAIL_IF(fsp_user_db_init(dir_as_user) != 0, "init user db pointing to dir");
    FAIL_IF(fsp_user_register("fail_user", "password123", NULL, NULL) !=
                (int)FSP_STATUS_INTERNAL_SERVER_ERROR,
            "user register returns 500 when rename fails");
    FAIL_IF(access(dir_as_user_tmp, F_OK) == 0, "user .tmp unlinked on rename failure");

    /* Kiểm thử fsp_user_remove() + rollback khi lưu thất bại */
    FAIL_IF(fsp_user_db_init(user_db) != 0, "reload valid user db");
    FAIL_IF(mkdir(user_tmp, 0755) != 0, "obstruct user .tmp");
    FAIL_IF(fsp_user_remove(binh_id) != -1, "user_remove fails when save fails");
    FAIL_IF(fsp_user_find_by_id(binh_id, NULL) != 0, "user_remove rolled back in RAM");
    FAIL_IF(rmdir(user_tmp) != 0, "clear user .tmp");

    FAIL_IF(fsp_user_remove(binh_id) != 0, "user_remove succeeds when writable");
    FAIL_IF(fsp_user_find_by_id(binh_id, NULL) == 0, "removed user gone from RAM");
    FAIL_IF(fsp_user_db_init(user_db) != 0, "reload user db after remove");
    FAIL_IF(fsp_user_find_by_id(binh_id, NULL) == 0, "removed user gone on disk");
    FAIL_IF(fsp_user_remove(99999u) != -1, "remove nonexistent user returns -1");

cleanup:
    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    rmdir(perm_tmp);
    rmdir(user_tmp);
    unlink(dir_as_perm_tmp);
    rmdir(dir_as_perm);
    unlink(dir_as_user_tmp);
    rmdir(dir_as_user);
    if (perm_db[0])
        unlink(perm_db);
    if (user_db[0])
        unlink(user_db);
    rmdir(tmp_dir);
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

typedef struct {
    atomic_int stop;
    uint32_t uid;
    char tok[65];
} destroy_race_ctx_t;

static void *destroy_race_reader(void *arg) {
    destroy_race_ctx_t *c = (destroy_race_ctx_t *)arg;
    fsp_user_t u;
    fsp_path_meta_t m;
    fsp_session_t s;
    while (!atomic_load(&c->stop)) {
        (void)fsp_user_find_by_id(c->uid, &u);
        (void)fsp_perm_get_meta("/home/alice/s.txt", &m);
        (void)fsp_session_validate(c->tok, &s);
    }
    return NULL;
}

/* 8. Kiểm thử strtok_r trong decode_acl & tính an toàn mutex của *_destroy (Slice 1)
 * @covers: UC13, NFR-C2b, NFR-C2c, NFR-C3 */
static int test_decode_acl_reentrant_and_lock_safe_destroy(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char tmp_dir[] = "/tmp/fsp_s1_reent_XXXXXX";
    char user_db[1024] = {0}, perm_db[1024] = {0};
    int reader_started = 0;
    pthread_t reader_tid;
    destroy_race_ctx_t rctx;
    atomic_init(&rctx.stop, 0);
    rctx.uid = 0;
    rctx.tok[0] = '\0';

    FAIL_IF(mkdtemp(tmp_dir) == NULL, "mkdtemp reent dir");
    snprintf(user_db, sizeof(user_db), "%s/users.json", tmp_dir);
    snprintf(perm_db, sizeof(perm_db), "%s/permissions.json", tmp_dir);

    FAIL_IF(fsp_user_db_init(user_db) != 0, "init user db");
    FAIL_IF(fsp_perm_db_init(perm_db) != 0, "init perm db");
    FAIL_IF(fsp_session_init() != 0, "init session");

    uint32_t admin_id = 0, alice_id = 0, binh_id = 0, chi_id = 0;
    FAIL_IF(fsp_user_register("admin", "password123", NULL, &admin_id) != (int)FSP_STATUS_CREATED,
            "reg admin");
    FAIL_IF(fsp_user_register("alice", "password123", NULL, &alice_id) != (int)FSP_STATUS_CREATED,
            "reg alice");
    FAIL_IF(fsp_user_register("binh", "password123", NULL, &binh_id) != (int)FSP_STATUS_CREATED,
            "reg binh");
    FAIL_IF(fsp_user_register("chi_usr", "password123", NULL, &chi_id) != (int)FSP_STATUS_CREATED,
            "reg chi");

    FAIL_IF(fsp_perm_register("/home/alice/s.txt", alice_id, 0644, FSP_LEVEL_SHARED) !=
                (int)FSP_STATUS_CREATED,
            "reg shared file");
    FAIL_IF(fsp_perm_grant(alice_id, "/home/alice/s.txt", binh_id, FSP_ACCESS_READ) !=
                (int)FSP_STATUS_OK,
            "grant binh");
    FAIL_IF(fsp_perm_grant(alice_id, "/home/alice/s.txt", chi_id, FSP_ACCESS_READ) !=
                (int)FSP_STATUS_OK,
            "grant chi");

    /* Cố ý dùng strtok() bên phía caller để chứng minh decode_acl() KHÔNG ghi đè state toàn cục */
    char caller_buf[] = "alpha;beta;gamma";
    char *t1 = strtok(caller_buf, ";");
    FAIL_IF(t1 == NULL || strcmp(t1, "alpha") != 0, "caller strtok first token");
    FAIL_IF(fsp_perm_db_init(perm_db) != 0, "reload perm db invoking decode_acl");
    char *t2 = strtok(NULL, ";");
    FAIL_IF(t2 == NULL || strcmp(t2, "beta") != 0,
            "decode_acl must use strtok_r and preserve caller strtok state");

    /* Đa luồng gọi *_destroy() song song với reader -> sạch data race dưới TSan */
    rctx.uid = alice_id;
    FAIL_IF(fsp_session_create(alice_id, "alice", rctx.tok, sizeof(rctx.tok)) != 0,
            "create session");
    FAIL_IF(pthread_create(&reader_tid, NULL, destroy_race_reader, &rctx) != 0,
            "spawn concurrent reader");
    reader_started = 1;

    for (int i = 0; i < 80; ++i) {
        fsp_user_db_destroy();
        FAIL_IF(fsp_user_db_init(user_db) != 0, "reinit user db under race");
        fsp_perm_db_destroy();
        FAIL_IF(fsp_perm_db_init(perm_db) != 0, "reinit perm db under race");
        fsp_session_destroy_all();
        FAIL_IF(fsp_session_init() != 0, "reinit session under race");
    }

cleanup:
    if (reader_started) {
        atomic_store(&rctx.stop, 1);
        pthread_join(reader_tid, NULL);
    }
    fsp_session_destroy_all();
    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    if (perm_db[0])
        unlink(perm_db);
    if (user_db[0])
        unlink(user_db);
    rmdir(tmp_dir);
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

static void *s1_run_server(void *arg) {
    fsp_server_run((fsp_server_t *)arg);
    return NULL;
}

/* 9. Kiểm thử rollback tài khoản khi fsp_vfs_prepare_home thất bại (Slice 1)
 * @covers: UC01, FR-1.1, NFR-A5d */
static int test_register_rollback_on_home_failure(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char orig_cwd[PATH_MAX] = {0};
    char tmp_dir[] = "/tmp/fsp_s1_reg_rb_XXXXXX";
    int changed_dir = 0;
    fsp_server_t *srv = NULL;
    pthread_t srv_tid;
    int srv_started = 0;
    int cfd = -1;

    FAIL_IF(getcwd(orig_cwd, sizeof(orig_cwd)) == NULL, "save orig cwd");
    FAIL_IF(mkdtemp(tmp_dir) == NULL || chdir(tmp_dir) != 0, "chdir isolated tmp dir");
    changed_dir = 1;

    FAIL_IF(mkdir("storage", 0700) != 0 || mkdir("storage/server_root", 0755) != 0 ||
                mkdir("storage/server_root/home", 0755) != 0,
            "create isolated server_root/home");
    FAIL_IF(fsp_user_db_init("storage/users.json") != 0 || fsp_session_init() != 0 ||
                fsp_perm_db_init("storage/permissions.json") != 0,
            "init isolated server DBs");

    /* Đăng ký admin trước và đặt tệp thường cản trở tại /home/doomed_user */
    uint32_t admin_id = 0;
    char admin_home[FSP_PATH_MAX];
    FAIL_IF(fsp_user_register("admin_seed", "password123", "Admin", &admin_id) !=
                (int)FSP_STATUS_CREATED,
            "seed admin user");
    FAIL_IF(fsp_vfs_prepare_home(admin_id, admin_home) != FSP_STATUS_OK, "prepare admin home");

    FILE *blocker = fopen("storage/server_root/home/doomed_user", "w");
    FAIL_IF(blocker == NULL || fclose(blocker) != 0, "create file blocker at home/doomed_user");

    dispatcher_reset();
    fsp_auth_register_handlers();
    srv = fsp_server_create(0, 8);
    FAIL_IF(srv == NULL, "create loopback server");
    fsp_server_set_verbose(srv, 0);
    FAIL_IF(pthread_create(&srv_tid, NULL, s1_run_server, srv) != 0, "start server thread");
    srv_started = 1;

    cfd = fsp_connect("127.0.0.1", fsp_server_port(srv));
    FAIL_IF(cfd < 0, "connect loopback client");

    const char *reg_req = "{\"username\":\"doomed_user\",\"password\":\"secret123\"}";
    FAIL_IF(fsp_send_frame(cfd, FSP_MSG_EVENT_REQ, FSP_EV_AUTH_REGISTER, reg_req,
                           (uint32_t)strlen(reg_req)) != 0,
            "send first AUTH_REGISTER");
    fsp_frame_t resp;
    FAIL_IF(fsp_recv_frame(cfd, &resp) != 0, "recv first AUTH_REGISTER resp");
    long long st = 0;
    int got_st = (resp.payload && fsp_json_get_int((const char *)resp.payload, "status", &st) == 0);
    fsp_frame_free(&resp);
    FAIL_IF(!got_st || st == (long long)FSP_STATUS_CREATED,
            "first AUTH_REGISTER must fail when home dir blocked");

    /* Tài khoản phải bị rollback khỏi cả RAM lẫn users.json */
    FAIL_IF(fsp_user_find_by_name("doomed_user", NULL) == 0,
            "doomed_user rolled back from RAM after home failure");
    FAIL_IF(fsp_user_db_init("storage/users.json") != 0, "reload users.json from disk");
    FAIL_IF(fsp_user_find_by_name("doomed_user", NULL) == 0,
            "doomed_user rolled back from users.json on disk");

    /* Gỡ cản trở và đăng ký lại -> phải thành công 201 (không bị kẹt 409) */
    FAIL_IF(unlink("storage/server_root/home/doomed_user") != 0, "remove blocker file");
    FAIL_IF(fsp_send_frame(cfd, FSP_MSG_EVENT_REQ, FSP_EV_AUTH_REGISTER, reg_req,
                           (uint32_t)strlen(reg_req)) != 0,
            "send retry AUTH_REGISTER");
    FAIL_IF(fsp_recv_frame(cfd, &resp) != 0, "recv retry AUTH_REGISTER resp");
    st = 0;
    got_st = (resp.payload && fsp_json_get_int((const char *)resp.payload, "status", &st) == 0);
    fsp_frame_free(&resp);
    FAIL_IF(!got_st || st != (long long)FSP_STATUS_CREATED,
            "retry AUTH_REGISTER succeeds with 201 after rollback");

    struct stat dst;
    FAIL_IF(stat("storage/server_root/home/doomed_user", &dst) != 0 || !S_ISDIR(dst.st_mode),
            "retry created real home directory");

cleanup:
    if (cfd >= 0)
        fsp_close(cfd);
    if (srv) {
        fsp_server_request_stop(srv);
        if (srv_started)
            pthread_join(srv_tid, NULL);
        fsp_server_destroy(srv);
    }
    dispatcher_reset();
    fsp_session_destroy_all();
    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    if (changed_dir) {
        rmdir("storage/server_root/home/doomed_user");
        unlink("storage/server_root/home/doomed_user");
        rmdir("storage/server_root/home/admin_seed");
        rmdir("storage/server_root/home");
        rmdir("storage/server_root");
        unlink("storage/users.json");
        unlink("storage/permissions.json");
        rmdir("storage");
        if (chdir(orig_cwd) != 0)
            rc = 1;
        rmdir(tmp_dir);
    }
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

static void s2_sleep_ms(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

/* 10. Kiểm thử mật khẩu 128B (FR-1.1), khóa CLOCK_MONOTONIC & xả bảng g_failures[1000] (Slice 2)
 * @covers: UC01, UC02, FR-1.1, FR-1.2, NFR-D3b, NFR-E3b, NFR-E4b */
static int test_password_128_and_monotonic_lockout_eviction(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char orig_cwd[PATH_MAX] = {0};
    char tmp_dir[] = "/tmp/fsp_s2_auth_XXXXXX";
    int changed_dir = 0;
    fsp_server_t *srv = NULL;
    pthread_t srv_tid;
    int srv_started = 0;
    int cfd = -1;

    FAIL_IF(getcwd(orig_cwd, sizeof(orig_cwd)) == NULL, "save cwd");
    FAIL_IF(mkdtemp(tmp_dir) == NULL || chdir(tmp_dir) != 0, "chdir isolated s2 dir");
    changed_dir = 1;

    FAIL_IF(mkdir("storage", 0700) != 0 || mkdir("storage/server_root", 0755) != 0,
            "create storage root");
    FAIL_IF(fsp_user_db_init("storage/users.json") != 0 || fsp_session_init() != 0 ||
                fsp_perm_db_init("storage/permissions.json") != 0,
            "init isolated DBs");

    dispatcher_reset();
    fsp_auth_register_handlers();
    srv = fsp_server_create(0, 8);
    FAIL_IF(srv == NULL, "create loopback server");
    fsp_server_set_verbose(srv, 0);
    FAIL_IF(pthread_create(&srv_tid, NULL, s1_run_server, srv) != 0, "start server");
    srv_started = 1;

    cfd = fsp_connect("127.0.0.1", fsp_server_port(srv));
    FAIL_IF(cfd < 0, "connect client");

    /* Mật khẩu đúng 128 ký tự (FR-1.1: 6-128) */
    char pw128[129];
    memset(pw128, 'A', 127);
    pw128[127] = 'Z';
    pw128[128] = '\0';

    char pw128_wrong_last[129];
    memcpy(pw128_wrong_last, pw128, sizeof(pw128));
    pw128_wrong_last[127] = 'Y';

    char pw129[130];
    memset(pw129, 'B', 129);
    pw129[129] = '\0';

    char req[512];
    fsp_frame_t resp;
    long long st = 0;

    /* 129 ký tự bị từ chối 400 */
    snprintf(req, sizeof(req), "{\"username\":\"longpw_u\",\"password\":\"%s\"}", pw129);
    FAIL_IF(fsp_send_frame(cfd, FSP_MSG_EVENT_REQ, FSP_EV_AUTH_REGISTER, req,
                           (uint32_t)strlen(req)) != 0,
            "send 129B register");
    FAIL_IF(fsp_recv_frame(cfd, &resp) != 0, "recv 129B register");
    st = 0;
    int ok_st = (resp.payload && fsp_json_get_int((const char *)resp.payload, "status", &st) == 0);
    fsp_frame_free(&resp);
    FAIL_IF(!ok_st || st != (long long)FSP_STATUS_BAD_REQUEST, "129B password rejected 400");

    /* Đúng 128 ký tự đăng ký thành công 201 */
    snprintf(req, sizeof(req), "{\"username\":\"longpw_u\",\"password\":\"%s\"}", pw128);
    FAIL_IF(fsp_send_frame(cfd, FSP_MSG_EVENT_REQ, FSP_EV_AUTH_REGISTER, req,
                           (uint32_t)strlen(req)) != 0,
            "send 128B register");
    FAIL_IF(fsp_recv_frame(cfd, &resp) != 0, "recv 128B register");
    st = 0;
    ok_st = (resp.payload && fsp_json_get_int((const char *)resp.payload, "status", &st) == 0);
    fsp_frame_free(&resp);
    FAIL_IF(!ok_st || st != (long long)FSP_STATUS_CREATED, "128B password accepted 201");

    /* Đăng nhập sai duy nhất byte thứ 128 -> 401 (chống cắt cụt tại byte 127) */
    snprintf(req, sizeof(req), "{\"username\":\"longpw_u\",\"password\":\"%s\"}", pw128_wrong_last);
    FAIL_IF(
        fsp_send_frame(cfd, FSP_MSG_EVENT_REQ, FSP_EV_AUTH_LOGIN, req, (uint32_t)strlen(req)) != 0,
        "send wrong 128th byte login");
    FAIL_IF(fsp_recv_frame(cfd, &resp) != 0, "recv wrong 128th byte login");
    st = 0;
    ok_st = (resp.payload && fsp_json_get_int((const char *)resp.payload, "status", &st) == 0);
    fsp_frame_free(&resp);
    FAIL_IF(!ok_st || st != (long long)FSP_STATUS_UNAUTHORIZED, "mutated 128th byte rejected 401");

    /* Đăng nhập đúng 128 ký tự -> 200 */
    snprintf(req, sizeof(req), "{\"username\":\"longpw_u\",\"password\":\"%s\"}", pw128);
    FAIL_IF(
        fsp_send_frame(cfd, FSP_MSG_EVENT_REQ, FSP_EV_AUTH_LOGIN, req, (uint32_t)strlen(req)) != 0,
        "send exact 128B login");
    FAIL_IF(fsp_recv_frame(cfd, &resp) != 0, "recv exact 128B login");
    st = 0;
    ok_st = (resp.payload && fsp_json_get_int((const char *)resp.payload, "status", &st) == 0);
    fsp_frame_free(&resp);
    FAIL_IF(!ok_st || st != (long long)FSP_STATUS_OK, "exact 128B password login 200");

    /* Mật khẩu > 224B bắt đầu bằng đúng 128B gốc không được khớp do cắt cụt salt_pass[256] */
    char pw250[251];
    memcpy(pw250, pw128, 128);
    memset(pw250 + 128, 'X', 122);
    pw250[250] = '\0';
    FAIL_IF(fsp_user_verify_login("longpw_u", pw250, NULL) != (int)FSP_STATUS_UNAUTHORIZED,
            "overlong 250B password rejected 401 without truncation");

    /* Kiểm thử xả bảng g_failures[1000] & mở khóa theo CLOCK_MONOTONIC */
    fsp_user_set_lockout_ms(120);
    FAIL_IF(fsp_user_register("alice_bf", "goodpass1", NULL, NULL) != (int)FSP_STATUS_CREATED,
            "register alice_bf");

    /* Bơm 1.050 username giả để làm đầy hoàn toàn g_failures[1000] */
    for (int i = 0; i < 1050; ++i) {
        char spray[32];
        snprintf(spray, sizeof(spray), "spray_%04d", i);
        (void)fsp_user_verify_login(spray, "wrong1", NULL);
    }

    /* Tấn công 5 lần sai lên alice_bf -> vẫn PHẢI bị khóa (chống vượt qua lockout khi đầy bảng) */
    for (int i = 0; i < FSP_MAX_FAILED_LOGINS; ++i) {
        FAIL_IF(fsp_user_verify_login("alice_bf", "badpass", NULL) != (int)FSP_STATUS_UNAUTHORIZED,
                "failed login returns 401");
    }
    FAIL_IF(!fsp_user_is_locked_out("alice_bf"),
            "alice_bf locked out even after 1050-user spray filled failure table");
    FAIL_IF(fsp_user_verify_login("alice_bf", "goodpass1", NULL) != (int)FSP_STATUS_UNAUTHORIZED,
            "locked account rejects valid password");

    /* Chờ vượt 120ms monotonic lockout -> tự mở khóa & đăng nhập thành công */
    s2_sleep_ms(170);
    FAIL_IF(fsp_user_is_locked_out("alice_bf"), "lockout expires after monotonic 120ms");
    FAIL_IF(fsp_user_verify_login("alice_bf", "goodpass1", NULL) != (int)FSP_STATUS_OK,
            "valid login succeeds after lockout expiry");

    /* Kiểm thử xả các entry đã HẾT HẠN KHÓA (locked_until <= now) */
    fsp_user_set_lockout_ms(60);
    for (int i = 0; i < 1005; ++i) {
        char locked_u[32];
        snprintf(locked_u, sizeof(locked_u), "lock_exp_%04d", i);
        for (int a = 0; a < FSP_MAX_FAILED_LOGINS; ++a)
            (void)fsp_user_verify_login(locked_u, "bad", NULL);
    }
    s2_sleep_ms(100);
    for (int a = 0; a < FSP_MAX_FAILED_LOGINS; ++a)
        (void)fsp_user_verify_login("alice_bf", "bad2", NULL);
    FAIL_IF(!fsp_user_is_locked_out("alice_bf"),
            "expired locked entries evicted so alice_bf can still be locked");

cleanup:
    fsp_user_set_lockout_ms(0);
    if (cfd >= 0)
        fsp_close(cfd);
    if (srv) {
        fsp_server_request_stop(srv);
        if (srv_started)
            pthread_join(srv_tid, NULL);
        fsp_server_destroy(srv);
    }
    dispatcher_reset();
    fsp_session_destroy_all();
    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    if (changed_dir) {
        rmdir("storage/server_root/home/longpw_u");
        rmdir("storage/server_root/home");
        rmdir("storage/server_root");
        unlink("storage/users.json");
        unlink("storage/permissions.json");
        rmdir("storage");
        if (chdir(orig_cwd) != 0)
            rc = 1;
        rmdir(tmp_dir);
    }
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

/* 11. Kiểm thử TTL phiên CLOCK_MONOTONIC & so khớp token an toàn biên (Slice 2)
 * @covers: UC02, UC03, NFR-D3b, NFR-E3b */
static int test_session_monotonic_ttl_and_const_time_token(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;

    FAIL_IF(fsp_session_init() != 0, "init session table");
    fsp_session_set_timeout_ms(120);

    char tok[65] = {0};
    FAIL_IF(fsp_session_create(7u, "mono_usr", tok, sizeof(tok)) != 0, "create session");

    /* Token biến dị: sai byte cuối, ngắn hơn, quá dài (> 64B), rỗng -> từ chối, 0 OOB ASan */
    char bad_last[65];
    snprintf(bad_last, sizeof(bad_last), "%s", tok);
    size_t tlen = strlen(bad_last);
    bad_last[tlen - 1] = (bad_last[tlen - 1] == 'a') ? 'b' : 'a';
    FAIL_IF(fsp_session_validate(bad_last, NULL) == 0, "reject token with mutated last byte");

    char short_tok[11];
    memcpy(short_tok, tok, 10);
    short_tok[10] = '\0';
    FAIL_IF(fsp_session_validate(short_tok, NULL) == 0, "reject prefix token without OOB read");

    char overlong_tok[101];
    memset(overlong_tok, 'z', 100);
    overlong_tok[100] = '\0';
    FAIL_IF(fsp_session_validate(overlong_tok, NULL) == 0, "reject overlong >64B token safely");
    FAIL_IF(fsp_session_validate("", NULL) == 0, "reject empty token");

    /* Hoạt động giữa chừng làm mới bộ đếm CLOCK_MONOTONIC */
    s2_sleep_ms(70);
    FAIL_IF(fsp_session_set_cwd(tok, "/home/mono_usr") != 0,
            "set_cwd succeeds before TTL and refreshes last_active");
    s2_sleep_ms(70);
    fsp_session_t sess;
    FAIL_IF(fsp_session_validate(tok, &sess) != 0 || strcmp(sess.cwd, "/home/mono_usr") != 0,
            "session stays valid after activity refresh (140ms total, 70ms idle)");

    /* Bỏ không quá 120ms -> hết hạn */
    s2_sleep_ms(160);
    FAIL_IF(fsp_session_validate(tok, NULL) == 0, "session expires after monotonic TTL");
    FAIL_IF(fsp_session_set_cwd(tok, "/") == 0, "expired session cannot update cwd");

cleanup:
    fsp_session_set_timeout_ms(0);
    fsp_session_destroy_all();
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

/* 12. Kiểm thử tự động thu hồi (reap) phiên hết hạn trong RAM (Slice 3)
 * @covers: UC02, UC03, NFR-C2d, NFR-D3b */
static int test_session_proactive_reaping(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;

    FAIL_IF(fsp_session_init() != 0, "init session table");
    fsp_session_set_timeout_ms(100);

    char toks[5][65];
    for (int i = 0; i < 5; ++i) {
        FAIL_IF(fsp_session_create((uint32_t)(10 + i), "reap_usr", toks[i], sizeof(toks[i])) != 0,
                "create 5 sessions");
    }
    FAIL_IF(fsp_session_active_count() != 5u, "5 sessions active before TTL");
    FAIL_IF(fsp_session_reap_expired() != 0u, "reap removes 0 active sessions");
    FAIL_IF(fsp_session_active_count() != 5u, "5 sessions remain after early reap");

    /* Ngủ vượt TTL 100ms -> tạo phiên mới phải tự động dọn 5 phiên cũ */
    s2_sleep_ms(140);
    char fresh[65] = {0};
    FAIL_IF(fsp_session_create(99u, "fresh_usr", fresh, sizeof(fresh)) != 0,
            "create fresh session triggering auto-reap");
    FAIL_IF(fsp_session_active_count() != 1u,
            "fsp_session_create must proactively reap all 5 expired sessions");
    FAIL_IF(fsp_session_validate(fresh, NULL) != 0, "fresh session remains valid");
    FAIL_IF(fsp_session_validate(toks[0], NULL) == 0, "reaped expired session rejected");

    /* Ngủ tiếp vượt TTL -> gọi trực tiếp fsp_session_reap_expired() phải thu hồi về 0 */
    s2_sleep_ms(140);
    FAIL_IF(fsp_session_reap_expired() != 1u, "explicit reap removes 1 expired session");
    FAIL_IF(fsp_session_active_count() != 0u, "0 sessions left in RAM after explicit reap");

cleanup:
    fsp_session_set_timeout_ms(0);
    fsp_session_destroy_all();
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

static int s1_exchange_json(int fd, const char *event, const char *payload, long long *out_status,
                            char *out_token, size_t out_token_sz) {
    if (fsp_send_frame(fd, FSP_MSG_EVENT_REQ, event, payload, (uint32_t)strlen(payload)) != 0)
        return -1;
    fsp_frame_t resp;
    if (fsp_recv_frame(fd, &resp) != 0)
        return -1;
    int rc = -1;
    if (resp.payload && fsp_json_get_int((const char *)resp.payload, "status", out_status) == 0) {
        rc = 0;
        if (out_token && out_token_sz > 0) {
            out_token[0] = '\0';
            (void)fsp_json_get_str((const char *)resp.payload, "token", out_token, out_token_sz);
        }
    }
    fsp_frame_free(&resp);
    return rc;
}

/* 13. Kiểm thử PA1 giới hạn phiên đồng thời/user & siết ràng buộc ctx->token (Probe 2, Slice 1)
 * @covers: UC02, UC03, UC13, FR-1.4, FR-1.5, NFR-C2, NFR-E2 */
static int test_session_cap_pa1_and_ctx_token_binding(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char orig_cwd[PATH_MAX] = {0};
    char tmp_dir[] = "/tmp/fsp_pa1_bind_XXXXXX";
    int changed_dir = 0;
    fsp_server_t *srv = NULL;
    pthread_t srv_tid;
    int srv_started = 0;
    int cfd1 = -1, cfd2 = -1, cfd3 = -1;

    /* Phần A: Unit test trần phiên PA1 & đếm theo user + thu hồi TTL */
    FAIL_IF(fsp_session_init() != 0, "init session table for PA1");
    fsp_session_set_max_per_user(2u);

    char u_tok1[65] = {0}, u_tok2[65] = {0}, u_tok3[65] = {0}, b_tok[65] = {0};
    FAIL_IF(fsp_session_create(10u, "an", u_tok1, sizeof(u_tok1)) != 0, "PA1 slot 1/2");
    FAIL_IF(fsp_session_create(10u, "an", u_tok2, sizeof(u_tok2)) != 0, "PA1 slot 2/2");
    FAIL_IF(fsp_session_active_count_for_user(10u) != 2u, "PA1 active count == 2");
    FAIL_IF(fsp_session_create(10u, "an", u_tok3, sizeof(u_tok3)) != FSP_SESSION_ERR_LIMIT,
            "PA1 3rd session for same user must return FSP_SESSION_ERR_LIMIT");
    FAIL_IF(fsp_session_create(20u, "binh", b_tok, sizeof(b_tok)) != 0,
            "PA1 cap is per-user; other user still gets slot");
    FAIL_IF(fsp_session_active_count_for_user(20u) != 1u, "PA1 user 20 count == 1");

    FAIL_IF(fsp_session_destroy(u_tok1) != 0, "destroy 1st slot");
    FAIL_IF(fsp_session_active_count_for_user(10u) != 1u, "PA1 count drops to 1 after destroy");
    FAIL_IF(fsp_session_create(10u, "an", u_tok3, sizeof(u_tok3)) != 0,
            "freed slot allows new session");

    /* Hết hạn TTL phải tự động giải phóng slot trước khi kiểm tra trần */
    fsp_session_set_timeout_ms(80);
    s2_sleep_ms(120);
    FAIL_IF(fsp_session_create(10u, "an", u_tok1, sizeof(u_tok1)) != 0,
            "expired sessions reaped before enforcing PA1 cap");
    FAIL_IF(fsp_session_active_count_for_user(10u) != 1u, "active count == 1 after expiry reap");
    fsp_session_set_timeout_ms(0);

    /* Khôi phục mặc định (0 -> FSP_MAX_SESSIONS_PER_USER = 8) */
    FAIL_IF(fsp_session_init() != 0, "reinit session for default cap");
    fsp_session_set_max_per_user(0u);
    for (size_t i = 0; i < FSP_MAX_SESSIONS_PER_USER; ++i) {
        char dt[65] = {0};
        FAIL_IF(fsp_session_create(30u, "def_u", dt, sizeof(dt)) != 0,
                "default cap allows FSP_MAX_SESSIONS_PER_USER sessions");
    }
    FAIL_IF(fsp_session_create(30u, "def_u", u_tok3, sizeof(u_tok3)) != FSP_SESSION_ERR_LIMIT,
            "default cap blocks (FSP_MAX_SESSIONS_PER_USER + 1)th session");

    /* Phần B: Kiểm thử loopback PA1 (409 + self-replace) & Probe 2 ctx->token binding */
    FAIL_IF(getcwd(orig_cwd, sizeof(orig_cwd)) == NULL, "save orig cwd");
    FAIL_IF(mkdtemp(tmp_dir) == NULL || chdir(tmp_dir) != 0, "chdir isolated PA1 dir");
    changed_dir = 1;

    FAIL_IF(mkdir("storage", 0700) != 0 || mkdir("storage/server_root", 0755) != 0,
            "create isolated server_root");
    FAIL_IF(fsp_user_db_init("storage/users.json") != 0 || fsp_session_init() != 0 ||
                fsp_perm_db_init("storage/permissions.json") != 0,
            "init isolated server DBs");
    fsp_session_set_max_per_user(2u);

    uint32_t an_id = 0, binh_id = 0;
    FAIL_IF(fsp_user_register("an_user", "pass1234", "An", &an_id) != (int)FSP_STATUS_CREATED,
            "register an_user");
    FAIL_IF(fsp_user_register("binh", "pass1234", "Binh", &binh_id) != (int)FSP_STATUS_CREATED,
            "register binh");
    char home_buf[FSP_PATH_MAX];
    FAIL_IF(fsp_vfs_prepare_home(an_id, home_buf) != FSP_STATUS_OK, "prepare an_user home");
    FAIL_IF(fsp_vfs_prepare_home(binh_id, home_buf) != FSP_STATUS_OK, "prepare binh home");
    FAIL_IF(fsp_perm_register("/home/an_user/doc.txt", an_id, 0640, FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_CREATED,
            "register perm metadata for /home/an_user/doc.txt");

    dispatcher_reset();
    fsp_auth_register_handlers();
    srv = fsp_server_create(0, 8);
    FAIL_IF(srv == NULL, "create loopback server");
    fsp_server_set_verbose(srv, 0);
    FAIL_IF(pthread_create(&srv_tid, NULL, s1_run_server, srv) != 0, "start server");
    srv_started = 1;

    uint16_t port = fsp_server_port(srv);
    cfd1 = fsp_connect("127.0.0.1", port);
    cfd2 = fsp_connect("127.0.0.1", port);
    cfd3 = fsp_connect("127.0.0.1", port);
    FAIL_IF(cfd1 < 0 || cfd2 < 0 || cfd3 < 0, "connect 3 clients");

    long long st = 0;
    char tok1[65] = {0}, tok1_new[65] = {0}, tok2[65] = {0}, tok_binh[65] = {0};
    const char *login_an = "{\"username\":\"an_user\",\"password\":\"pass1234\"}";
    const char *login_binh = "{\"username\":\"binh\",\"password\":\"pass1234\"}";

    FAIL_IF(s1_exchange_json(cfd1, FSP_EV_AUTH_LOGIN, login_an, &st, tok1, sizeof(tok1)) != 0 ||
                st != (long long)FSP_STATUS_OK || tok1[0] == '\0',
            "cfd1 login an_user -> 200");
    FAIL_IF(s1_exchange_json(cfd2, FSP_EV_AUTH_LOGIN, login_an, &st, tok2, sizeof(tok2)) != 0 ||
                st != (long long)FSP_STATUS_OK || tok2[0] == '\0',
            "cfd2 login an_user -> 200");
    FAIL_IF(s1_exchange_json(cfd3, FSP_EV_AUTH_LOGIN, login_an, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_CONFLICT,
            "cfd3 login an_user beyond cap=2 -> 409 Conflict");
    FAIL_IF(fsp_session_active_count_for_user(an_id) != 2u,
            "an_user still holds exactly 2 sessions");

    /* Cùng socket đăng nhập lại chính tài khoản an_user khi đang chạm trần -> thay slot cũ -> 200
     */
    FAIL_IF(
        s1_exchange_json(cfd1, FSP_EV_AUTH_LOGIN, login_an, &st, tok1_new, sizeof(tok1_new)) != 0 ||
            st != (long long)FSP_STATUS_OK || tok1_new[0] == '\0',
        "cfd1 same-user re-login at cap succeeds by replacing own slot");
    FAIL_IF(fsp_session_validate(tok1, NULL) == 0, "replaced old tok1 invalidated");
    FAIL_IF(fsp_session_validate(tok1_new, NULL) != 0 || fsp_session_validate(tok2, NULL) != 0,
            "tok1_new and tok2 remain valid");
    FAIL_IF(fsp_session_active_count_for_user(an_id) != 2u,
            "an_user still has 2 sessions after replace");

    /* cfd3 đăng nhập binh thành công; thử đổi sang an_user khi an_user chạm trần -> 409 và giữ
     * tok_binh */
    FAIL_IF(s1_exchange_json(cfd3, FSP_EV_AUTH_LOGIN, login_binh, &st, tok_binh,
                             sizeof(tok_binh)) != 0 ||
                st != (long long)FSP_STATUS_OK || tok_binh[0] == '\0',
            "cfd3 login binh -> 200");
    FAIL_IF(s1_exchange_json(cfd3, FSP_EV_AUTH_LOGIN, login_an, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_CONFLICT,
            "cfd3 switching to capped user an_user -> 409");
    FAIL_IF(fsp_session_validate(tok_binh, NULL) != 0,
            "failed 409 switch must NOT destroy cfd3's existing binh session");

    /* Probe 2 & ctx->token binding trên PERM_GET, PERM_SET, AUTH_LOGOUT */
    char req[512];

    /* 1. Thiếu token trên socket đã login -> 401 (không fallback ctx->token) */
    FAIL_IF(s1_exchange_json(cfd1, FSP_EV_PERM_GET, "{\"path\":\"/home/an_user/doc.txt\"}", &st,
                             NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_UNAUTHORIZED,
            "PERM_GET without token must return 401 even on authenticated socket");
    FAIL_IF(s1_exchange_json(cfd1, FSP_EV_PERM_SET,
                             "{\"path\":\"/home/an_user/doc.txt\",\"level\":\"PUBLIC\"}", &st, NULL,
                             0) != 0 ||
                st != (long long)FSP_STATUS_UNAUTHORIZED,
            "PERM_SET without token must return 401 even on authenticated socket");
    FAIL_IF(s1_exchange_json(cfd1, FSP_EV_AUTH_LOGOUT, "{}", &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_UNAUTHORIZED,
            "AUTH_LOGOUT without token must return 401");
    FAIL_IF(fsp_session_validate(tok1_new, NULL) != 0,
            "rejected tokenless logout must keep tok1_new alive");

    /* 2. Đánh tráo token của socket khác (kể cả cùng user tok2 hoặc khác user tok_binh) -> 401 */
    snprintf(req, sizeof(req), "{\"token\":\"%s\",\"path\":\"/home/an_user/doc.txt\"}", tok2);
    FAIL_IF(s1_exchange_json(cfd1, FSP_EV_PERM_GET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_UNAUTHORIZED,
            "PERM_GET with sibling socket tok2 rejected 401");
    snprintf(req, sizeof(req),
             "{\"token\":\"%s\",\"path\":\"/home/an_user/doc.txt\",\"level\":\"PUBLIC\"}", tok2);
    FAIL_IF(s1_exchange_json(cfd1, FSP_EV_PERM_SET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_UNAUTHORIZED,
            "PERM_SET with sibling socket tok2 rejected 401");
    snprintf(req, sizeof(req), "{\"token\":\"%s\",\"path\":\"/home/an_user/doc.txt\"}", tok_binh);
    FAIL_IF(s1_exchange_json(cfd1, FSP_EV_PERM_GET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_UNAUTHORIZED,
            "PERM_GET with another user's tok_binh rejected 401");

    /* 3. Cross-socket AUTH_LOGOUT dùng tok2 trên cfd1 -> 401, không hủy tok1_new hay tok2 */
    snprintf(req, sizeof(req), "{\"token\":\"%s\"}", tok2);
    FAIL_IF(s1_exchange_json(cfd1, FSP_EV_AUTH_LOGOUT, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_UNAUTHORIZED,
            "AUTH_LOGOUT with another socket's token rejected 401");
    FAIL_IF(fsp_session_validate(tok1_new, NULL) != 0 || fsp_session_validate(tok2, NULL) != 0,
            "cross-socket logout attempt leaves both sessions intact");

    /* 4. JSON dị dạng hoặc chứa '\n' trên PERM_GET -> 400 */
    FAIL_IF(s1_exchange_json(cfd1, FSP_EV_PERM_GET, "{malformed", &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_BAD_REQUEST,
            "PERM_GET malformed JSON -> 400");
    snprintf(req, sizeof(req), "{\"token\":\"%s\",\"path\":\"/home/an_user/doc.txt\"}\nextra",
             tok1_new);
    FAIL_IF(s1_exchange_json(cfd1, FSP_EV_PERM_GET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_BAD_REQUEST,
            "PERM_GET payload with newline -> 400");

    /* 5. Đúng token của chính socket -> 200 */
    snprintf(req, sizeof(req), "{\"token\":\"%s\",\"path\":\"/home/an_user/doc.txt\"}", tok1_new);
    FAIL_IF(s1_exchange_json(cfd1, FSP_EV_PERM_GET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_OK,
            "PERM_GET with own bound tok1_new -> 200");

    /* 6. cfd2 logout bằng tok2 -> 200, mở slot cho cfd3 đăng nhập an_user -> 200 */
    snprintf(req, sizeof(req), "{\"token\":\"%s\"}", tok2);
    FAIL_IF(s1_exchange_json(cfd2, FSP_EV_AUTH_LOGOUT, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_OK,
            "cfd2 logout own tok2 -> 200");
    FAIL_IF(fsp_session_validate(tok2, NULL) == 0, "logged out tok2 destroyed");
    FAIL_IF(fsp_session_validate(tok1_new, NULL) != 0, "tok1_new unaffected by cfd2 logout");

    char tok3_an[65] = {0};
    FAIL_IF(
        s1_exchange_json(cfd3, FSP_EV_AUTH_LOGIN, login_an, &st, tok3_an, sizeof(tok3_an)) != 0 ||
            st != (long long)FSP_STATUS_OK || tok3_an[0] == '\0',
        "cfd3 login an_user succeeds once cfd2 freed a slot");
    FAIL_IF(fsp_session_validate(tok_binh, NULL) == 0,
            "cfd3 previous binh session cleaned up on successful switch");

cleanup:
    fsp_session_set_max_per_user(0u);
    fsp_session_set_timeout_ms(0);
    if (cfd1 >= 0)
        fsp_close(cfd1);
    if (cfd2 >= 0)
        fsp_close(cfd2);
    if (cfd3 >= 0)
        fsp_close(cfd3);
    if (srv) {
        fsp_server_request_stop(srv);
        if (srv_started)
            pthread_join(srv_tid, NULL);
        fsp_server_destroy(srv);
    }
    dispatcher_reset();
    fsp_session_destroy_all();
    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    if (changed_dir) {
        rmdir("storage/server_root/home/an_user");
        rmdir("storage/server_root/home/binh");
        rmdir("storage/server_root/home");
        rmdir("storage/server_root");
        unlink("storage/users.json");
        unlink("storage/permissions.json");
        rmdir("storage");
        if (chdir(orig_cwd) != 0)
            rc = 1;
        rmdir(tmp_dir);
    }
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

/* 14. Kiểm thử chống trùng tên không phân biệt hoa/thường & chuẩn hóa path ảo PERM_* (Slice 2)
 * @covers: UC01, UC13, FR-1.1, FR-6.3, NFR-E1, NFR-E2 */
static int test_case_insensitive_username_and_perm_virtual_paths(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char orig_cwd[PATH_MAX] = {0};
    char tmp_dir[] = "/tmp/fsp_s2_vpath_XXXXXX";
    int changed_dir = 0;
    fsp_server_t *srv = NULL;
    pthread_t srv_tid;
    int srv_started = 0;
    int cfd = -1;

    FAIL_IF(getcwd(orig_cwd, sizeof(orig_cwd)) == NULL, "save orig cwd");
    FAIL_IF(mkdtemp(tmp_dir) == NULL || chdir(tmp_dir) != 0, "chdir isolated s2 vpath dir");
    changed_dir = 1;

    FAIL_IF(mkdir("storage", 0700) != 0 || mkdir("storage/server_root", 0755) != 0,
            "create isolated server_root");
    FAIL_IF(fsp_user_db_init("storage/users.json") != 0 || fsp_session_init() != 0 ||
                fsp_perm_db_init("storage/permissions.json") != 0,
            "init isolated server DBs");

    /* Phần A: Chống va chạm username khác chữ hoa/thường trên hệ tệp NTFS/WSL2 */
    uint32_t alice_id = 0, dup_id = 0;
    FAIL_IF(fsp_user_register("Alice", "pass1234", "Alice", &alice_id) != (int)FSP_STATUS_CREATED,
            "register Alice -> 201");
    FAIL_IF(fsp_user_register("alice", "pass5678", NULL, &dup_id) != (int)FSP_STATUS_CONFLICT,
            "register lowercase alice must fail 409 Conflict");
    FAIL_IF(fsp_user_register("ALICE", "pass5678", NULL, &dup_id) != (int)FSP_STATUS_CONFLICT,
            "register uppercase ALICE must fail 409 Conflict");
    FAIL_IF(fsp_user_register("AlIcE", "pass5678", NULL, &dup_id) != (int)FSP_STATUS_CONFLICT,
            "register mixed-case AlIcE must fail 409 Conflict");
    FAIL_IF(fsp_user_verify_login("Alice", "pass1234", NULL) != (int)FSP_STATUS_OK,
            "exact case Alice logs in 200");
    FAIL_IF(fsp_user_verify_login("alice", "pass1234", NULL) != (int)FSP_STATUS_UNAUTHORIZED,
            "wrong case alice rejected 401");

    char home_buf[FSP_PATH_MAX];
    FAIL_IF(fsp_vfs_prepare_home(alice_id, home_buf) != FSP_STATUS_OK, "prepare Alice home");
    FAIL_IF(fsp_perm_register("/home/Alice/doc.txt", alice_id, 0640, FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_CREATED,
            "register /home/Alice/doc.txt");
    FAIL_IF(fsp_perm_register("/home/Alice/BaoCao", alice_id, 0750, FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_CREATED,
            "register /home/Alice/BaoCao");
    FAIL_IF(fsp_perm_register("/home/Alice/BaoCao/notes.txt", alice_id, 0640, FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_CREATED,
            "register /home/Alice/BaoCao/notes.txt");

    dispatcher_reset();
    fsp_auth_register_handlers();
    srv = fsp_server_create(0, 8);
    FAIL_IF(srv == NULL, "create loopback server");
    fsp_server_set_verbose(srv, 0);
    FAIL_IF(pthread_create(&srv_tid, NULL, s1_run_server, srv) != 0, "start server");
    srv_started = 1;

    cfd = fsp_connect("127.0.0.1", fsp_server_port(srv));
    FAIL_IF(cfd < 0, "connect client");

    long long st = 0;
    char tok[65] = {0};
    FAIL_IF(s1_exchange_json(cfd, FSP_EV_AUTH_LOGIN,
                             "{\"username\":\"Alice\",\"password\":\"pass1234\"}", &st, tok,
                             sizeof(tok)) != 0 ||
                st != (long long)FSP_STATUS_OK || tok[0] == '\0',
            "Alice login -> 200");

    /* Phần B: Chuẩn hóa đường dẫn ảo & chặn traversal trên PERM_GET / PERM_SET */
    char req[768];
    snprintf(req, sizeof(req), "{\"token\":\"%s\",\"path\":\"doc.txt\"}", tok);
    FAIL_IF(s1_exchange_json(cfd, FSP_EV_PERM_GET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_OK,
            "PERM_GET relative path doc.txt resolves against cwd /home/Alice -> 200");

    snprintf(req, sizeof(req), "{\"token\":\"%s\",\"path\":\"./BaoCao//notes.txt\"}", tok);
    FAIL_IF(s1_exchange_json(cfd, FSP_EV_PERM_GET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_OK,
            "PERM_GET dot & double-slash relative path -> 200");

    snprintf(req, sizeof(req), "{\"token\":\"%s\",\"path\":\"/home/Alice/BaoCao/\"}", tok);
    FAIL_IF(s1_exchange_json(cfd, FSP_EV_PERM_GET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_OK,
            "PERM_GET trailing slash normalized -> 200");

    snprintf(req, sizeof(req),
             "{\"token\":\"%s\",\"path\":\"./doc.txt\",\"level\":\"SHARED\",\"perm\":\"0644\"}",
             tok);
    FAIL_IF(s1_exchange_json(cfd, FSP_EV_PERM_SET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_OK,
            "PERM_SET relative path ./doc.txt -> 200");
    fsp_path_meta_t meta;
    FAIL_IF(fsp_perm_get_meta("/home/Alice/doc.txt", &meta) != 0 ||
                meta.sharing_level != FSP_LEVEL_SHARED || meta.perm_bits != 0644,
            "PERM_SET relative path updated canonical /home/Alice/doc.txt metadata");

    /* Đường dẫn rỗng -> 400 */
    snprintf(req, sizeof(req), "{\"token\":\"%s\",\"path\":\"\"}", tok);
    FAIL_IF(s1_exchange_json(cfd, FSP_EV_PERM_GET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_BAD_REQUEST,
            "PERM_GET empty path -> 400");

    /* Path traversal thoát khỏi '/' ảo -> 403 */
    snprintf(req, sizeof(req), "{\"token\":\"%s\",\"path\":\"../../../../etc/passwd\"}", tok);
    FAIL_IF(s1_exchange_json(cfd, FSP_EV_PERM_GET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_FORBIDDEN,
            "PERM_GET traversal ../../../../etc/passwd -> 403");

    snprintf(req, sizeof(req),
             "{\"token\":\"%s\",\"path\":\"../../../etc/shadow\",\"level\":\"PUBLIC\"}", tok);
    FAIL_IF(s1_exchange_json(cfd, FSP_EV_PERM_SET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_FORBIDDEN,
            "PERM_SET traversal ../../../etc/shadow -> 403");

    snprintf(req, sizeof(req), "{\"token\":\"%s\",\"path\":\"/..\"}", tok);
    FAIL_IF(s1_exchange_json(cfd, FSP_EV_PERM_GET, req, &st, NULL, 0) != 0 ||
                st != (long long)FSP_STATUS_FORBIDDEN,
            "PERM_GET /.. -> 403");

cleanup:
    if (cfd >= 0)
        fsp_close(cfd);
    if (srv) {
        fsp_server_request_stop(srv);
        if (srv_started)
            pthread_join(srv_tid, NULL);
        fsp_server_destroy(srv);
    }
    dispatcher_reset();
    fsp_session_destroy_all();
    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    if (changed_dir) {
        rmdir("storage/server_root/home/Alice");
        rmdir("storage/server_root/home");
        rmdir("storage/server_root");
        unlink("storage/users.json");
        unlink("storage/permissions.json");
        rmdir("storage");
        if (chdir(orig_cwd) != 0)
            rc = 1;
        rmdir(tmp_dir);
    }
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

/* 15. Kiểm thử cập nhật phân quyền nguyên tử, chặn leo thang recursive SHARE & trần ACL 413
 * @covers: UC13, FR-6.3, FR-6.4, FR-6.5, NFR-A5, NFR-C2, NFR-E2 */
static int test_perm_atomic_update_recursive_share_guard_and_acl_limit(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char tmp_dir[] = "/tmp/fsp_s3_perm_XXXXXX";
    char user_db[1024] = {0}, perm_db[1024] = {0}, perm_tmp[1040] = {0};

    FAIL_IF(mkdtemp(tmp_dir) == NULL, "mkdtemp s3 dir");
    snprintf(user_db, sizeof(user_db), "%s/users.json", tmp_dir);
    snprintf(perm_db, sizeof(perm_db), "%s/permissions.json", tmp_dir);
    snprintf(perm_tmp, sizeof(perm_tmp), "%s.tmp", perm_db);

    FAIL_IF(fsp_user_db_init(user_db) != 0, "init user db");
    FAIL_IF(fsp_perm_db_init(perm_db) != 0, "init perm db");

    uint32_t first_id = 0, an_id = 0, binh_id = 0, chi_id = 0;
    FAIL_IF(fsp_user_register("first_s3", "pass1234", NULL, &first_id) != (int)FSP_STATUS_CREATED ||
                first_id != 1u,
            "register first user id=1");
    FAIL_IF(fsp_user_register("an_s3", "pass1234", NULL, &an_id) != (int)FSP_STATUS_CREATED,
            "register an_s3");
    FAIL_IF(fsp_user_register("binh_s3", "pass1234", NULL, &binh_id) != (int)FSP_STATUS_CREATED,
            "register binh_s3");
    FAIL_IF(fsp_user_register("chi_s3", "pass1234", NULL, &chi_id) != (int)FSP_STATUS_CREATED,
            "register chi_s3");

    FAIL_IF(fsp_perm_register("/", FSP_SYSTEM_OWNER_ID, 0755, FSP_LEVEL_PUBLIC) !=
                (int)FSP_STATUS_CREATED,
            "register system root /");
    FAIL_IF(fsp_perm_register("/home/an_s3/dir", an_id, 0750, FSP_LEVEL_SHARED) !=
                (int)FSP_STATUS_CREATED,
            "register /home/an_s3/dir");
    FAIL_IF(fsp_perm_register("/home/an_s3/dir/own.txt", an_id, 0640, FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_CREATED,
            "register /home/an_s3/dir/own.txt");
    FAIL_IF(fsp_perm_register("/home/an_s3/dir/binh_priv.txt", binh_id, 0600, FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_CREATED,
            "register /home/an_s3/dir/binh_priv.txt");

    /* 3A. fsp_perm_update nguyên tử: grant chỉ sửa ACL, giữ nguyên perm_bits & level */
    fsp_perm_update_req_t grant_req;
    memset(&grant_req, 0, sizeof(grant_req));
    grant_req.has_grant = true;
    grant_req.grant_user_id = binh_id;
    grant_req.grant_mask = FSP_ACCESS_READ;
    grant_req.recursive = true;
    FAIL_IF(fsp_perm_update(an_id, "/home/an_s3/dir", &grant_req) != (int)FSP_STATUS_OK,
            "atomic grant recursive -> 200");

    fsp_path_meta_t m_dir, m_own, m_binh;
    FAIL_IF(fsp_perm_get_meta("/home/an_s3/dir", &m_dir) != 0 ||
                m_dir.sharing_level != FSP_LEVEL_SHARED || m_dir.perm_bits != 0750 ||
                m_dir.acl_count != 1 || m_dir.acl[0].user_id != binh_id,
            "dir kept 0750/SHARED and gained binh ACL");
    FAIL_IF(fsp_perm_get_meta("/home/an_s3/dir/own.txt", &m_own) != 0 ||
                m_own.sharing_level != FSP_LEVEL_PRIVATE || m_own.perm_bits != 0640 ||
                m_own.acl_count != 1 || m_own.acl[0].user_id != binh_id,
            "own.txt kept 0640/PRIVATE and inherited binh ACL");
    FAIL_IF(
        fsp_perm_get_meta("/home/an_s3/dir/binh_priv.txt", &m_binh) != 0 || m_binh.acl_count != 0,
        "binh_priv.txt untouched by an_s3 recursive grant");

    /* 3A-rollback: cản trở permissions.json.tmp -> grant + level rollback toàn bộ */
    FAIL_IF(mkdir(perm_tmp, 0755) != 0, "obstruct perm .tmp");
    fsp_perm_update_req_t fail_req;
    memset(&fail_req, 0, sizeof(fail_req));
    fail_req.set_level = true;
    fail_req.level = FSP_LEVEL_PUBLIC;
    fail_req.has_grant = true;
    fail_req.grant_user_id = chi_id;
    fail_req.grant_mask = FSP_ACCESS_READ;
    fail_req.recursive = true;
    FAIL_IF(fsp_perm_update(an_id, "/home/an_s3/dir", &fail_req) !=
                (int)FSP_STATUS_INTERNAL_SERVER_ERROR,
            "atomic update fails 500 when .tmp blocked");
    FAIL_IF(fsp_perm_get_meta("/home/an_s3/dir", &m_dir) != 0 ||
                m_dir.sharing_level != FSP_LEVEL_SHARED || m_dir.acl_count != 1,
            "rollback restored dir level and ACL");
    FAIL_IF(fsp_perm_get_meta("/home/an_s3/dir/own.txt", &m_own) != 0 ||
                m_own.sharing_level != FSP_LEVEL_PRIVATE || m_own.acl_count != 1,
            "rollback restored own.txt level and ACL");
    FAIL_IF(rmdir(perm_tmp) != 0, "remove perm .tmp blocker");

    /* 3B. Chặn leo thang quyền khi đệ quy SHARE (Case #20) + sửa prefix gốc "/" */
    FAIL_IF(fsp_perm_set_recursive(an_id, "/home/an_s3/dir", 0755, FSP_LEVEL_PUBLIC, true) !=
                (int)FSP_STATUS_OK,
            "an_s3 recursive PUBLIC on own dir -> 200");
    FAIL_IF(fsp_perm_get_meta("/home/an_s3/dir/own.txt", &m_own) != 0 ||
                m_own.sharing_level != FSP_LEVEL_PUBLIC,
            "an_s3 own.txt became PUBLIC");
    FAIL_IF(fsp_perm_get_meta("/home/an_s3/dir/binh_priv.txt", &m_binh) != 0 ||
                m_binh.sharing_level != FSP_LEVEL_PRIVATE || m_binh.perm_bits != 0600,
            "binh_priv.txt MUST remain PRIVATE 0600 when an_s3 recurses");
    FAIL_IF(fsp_can_access(an_id, "/home/an_s3/dir/binh_priv.txt", FSP_ACCESS_READ),
            "an_s3 cannot escalate read access to binh_priv.txt via recursive chmod");

    /* Không user nào (kể cả id=1) được đổi quyền hệ thống gốc "/" (owner = system 0) */
    FAIL_IF(fsp_perm_set_recursive(first_id, "/", 0755, FSP_LEVEL_PUBLIC, true) !=
                (int)FSP_STATUS_FORBIDDEN,
            "regular user id=1 denied recursive PERM_SET on system root '/'");
    FAIL_IF(fsp_perm_get_meta("/home/an_s3/dir/binh_priv.txt", &m_binh) != 0 ||
                m_binh.sharing_level != FSP_LEVEL_PRIVATE,
            "binh_priv.txt remains PRIVATE");

    /* 3C. Trần 32 mục ACL -> mục thứ 33 phải trả 413 Payload Too Large */
    FAIL_IF(fsp_perm_register("/home/an_s3/acl_full.txt", an_id, 0640, FSP_LEVEL_SHARED) !=
                (int)FSP_STATUS_CREATED,
            "register acl_full.txt");
    uint32_t acl_uids[FSP_MAX_ACL_ENTRIES + 1];
    for (size_t i = 0; i < FSP_MAX_ACL_ENTRIES + 1; ++i) {
        char uname[32];
        snprintf(uname, sizeof(uname), "acl33_u%02zu", i);
        FAIL_IF(fsp_user_register(uname, "pass1234", NULL, &acl_uids[i]) != (int)FSP_STATUS_CREATED,
                "register 33 ACL test users");
    }
    for (size_t i = 0; i < FSP_MAX_ACL_ENTRIES; ++i) {
        FAIL_IF(fsp_perm_grant(an_id, "/home/an_s3/acl_full.txt", acl_uids[i], FSP_ACCESS_READ) !=
                    (int)FSP_STATUS_OK,
                "fill 32 ACL entries");
    }
    /* Cập nhật user đã có trong 32 mục vẫn thành công 200 */
    FAIL_IF(fsp_perm_grant(an_id, "/home/an_s3/acl_full.txt", acl_uids[0],
                           FSP_ACCESS_READ | FSP_ACCESS_WRITE) != (int)FSP_STATUS_OK,
            "updating existing entry at 32/32 succeeds 200");
    /* Mục thứ 33 -> 413 Payload Too Large */
    FAIL_IF(fsp_perm_grant(an_id, "/home/an_s3/acl_full.txt", acl_uids[FSP_MAX_ACL_ENTRIES],
                           FSP_ACCESS_READ) != (int)FSP_STATUS_PAYLOAD_TOO_LARGE,
            "33rd ACL entry via fsp_perm_grant returns 413");
    fsp_perm_update_req_t full_req;
    memset(&full_req, 0, sizeof(full_req));
    full_req.has_grant = true;
    full_req.grant_user_id = acl_uids[FSP_MAX_ACL_ENTRIES];
    full_req.grant_mask = FSP_ACCESS_READ;
    FAIL_IF(fsp_perm_update(an_id, "/home/an_s3/acl_full.txt", &full_req) !=
                (int)FSP_STATUS_PAYLOAD_TOO_LARGE,
            "33rd ACL entry via fsp_perm_update returns 413");

cleanup:
    rmdir(perm_tmp);
    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    if (perm_db[0])
        unlink(perm_db);
    if (user_db[0])
        unlink(user_db);
    rmdir(tmp_dir);
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

/* @covers: UC13, FR-6.2, FR-6.7, NFR-E2, NFR-G1 */
static int test_group_member_count_and_parent_inheritance(void) {
    int fds_before = fsp_test_count_open_fds();
    int rc = 0;
    char tmp_dir[] = "/tmp/fsp_m2_grp_XXXXXX";
    if (!mkdtemp(tmp_dir))
        return -1;

    char user_db[256] = {0};
    char perm_db[256] = {0};
    snprintf(user_db, sizeof(user_db), "%s/users.json", tmp_dir);
    snprintf(perm_db, sizeof(perm_db), "%s/perms.json", tmp_dir);

    FAIL_IF(fsp_user_db_init(user_db) != 0, "init user db");
    FAIL_IF(fsp_perm_db_init(perm_db) != 0, "init perm db");

    uint32_t admin_id = 0, an_id = 0, binh_id = 0, cuong_id = 0, outsider_id = 0;
    FAIL_IF(fsp_user_register("admin", "adminpass1", NULL, &admin_id) != (int)FSP_STATUS_CREATED,
            "register admin");
    FAIL_IF(fsp_user_register("an_g", "pass1234", NULL, &an_id) != (int)FSP_STATUS_CREATED,
            "register an");
    FAIL_IF(fsp_user_register("binh_g", "pass1234", NULL, &binh_id) != (int)FSP_STATUS_CREATED,
            "register binh");
    FAIL_IF(fsp_user_register("cuong_g", "pass1234", NULL, &cuong_id) != (int)FSP_STATUS_CREATED,
            "register cuong");
    FAIL_IF(
        fsp_user_register("outsider_g", "pass1234", NULL, &outsider_id) != (int)FSP_STATUS_CREATED,
        "register outsider");

    /* Đếm thành viên nhóm trước và sau khi Admin ghép nhóm */
    FAIL_IF(fsp_user_group_member_count(0) != 0, "group 0 has 0 members");
    FAIL_IF(fsp_user_group_member_count(9999) != 0, "unknown group has 0 members");
    FAIL_IF(fsp_user_group_member_count(an_id) != 1, "solo user has 1 member");
    FAIL_IF(fsp_user_set_group(binh_id, an_id) != (int)FSP_STATUS_OK, "move binh to an group");
    FAIL_IF(fsp_user_group_member_count(an_id) != 2, "shared group now has 2 members");
    FAIL_IF(fsp_user_group_member_count(binh_id) != 0, "old binh group now has 0 members");

    /* Dựng cây thư mục hệ thống (owner = system 0) + private + shared group + public */
    FAIL_IF(fsp_perm_register("/", FSP_SYSTEM_OWNER_ID, 0755, FSP_LEVEL_PUBLIC) !=
                (int)FSP_STATUS_CREATED,
            "reg /");
    FAIL_IF(fsp_perm_register("/home", FSP_SYSTEM_OWNER_ID, 0755, FSP_LEVEL_PUBLIC) !=
                (int)FSP_STATUS_CREATED,
            "reg /home");
    FAIL_IF(fsp_perm_register("/groups", FSP_SYSTEM_OWNER_ID, 0755, FSP_LEVEL_PUBLIC) !=
                (int)FSP_STATUS_CREATED,
            "reg /groups");
    FAIL_IF(
        fsp_perm_register("/home/an_g", an_id, 0755, FSP_LEVEL_PRIVATE) != (int)FSP_STATUS_CREATED,
        "reg /home/an_g");
    FAIL_IF(fsp_perm_register("/groups/group_2", FSP_SYSTEM_OWNER_ID, 0770, FSP_LEVEL_SHARED) !=
                (int)FSP_STATUS_CREATED,
            "reg /groups/group_2");
    FAIL_IF(fsp_perm_chown("/groups/group_2", FSP_SYSTEM_OWNER_ID, an_id) != (int)FSP_STATUS_OK,
            "chown group_2 to an_id group");
    FAIL_IF(
        fsp_perm_grant(an_id, "/groups/group_2", cuong_id, FSP_ACCESS_READ) != (int)FSP_STATUS_OK,
        "group member an grants cuong READ on group_2");
    FAIL_IF(fsp_perm_register("/home/an_g/pub", an_id, 0755, FSP_LEVEL_PUBLIC) !=
                (int)FSP_STATUS_CREATED,
            "reg /home/an_g/pub");

    /* 1. Tạo trong thư mục PRIVATE -> giữ PRIVATE, không thừa hưởng */
    FAIL_IF(fsp_perm_register_inherit("/home/an_g/secret.txt", an_id, FSP_DEFAULT_FILE_PERM) !=
                (int)FSP_STATUS_CREATED,
            "inherit under PRIVATE");
    fsp_path_meta_t m;
    FAIL_IF(fsp_perm_get_meta("/home/an_g/secret.txt", &m) != 0 ||
                m.sharing_level != FSP_LEVEL_PRIVATE || m.perm_bits != FSP_DEFAULT_FILE_PERM ||
                m.acl_count != 0,
            "child of PRIVATE stays PRIVATE 0644");
    FAIL_IF(fsp_can_access(binh_id, "/home/an_g/secret.txt", FSP_ACCESS_READ),
            "binh denied on PRIVATE child");

    /* 2. Tạo trong Group Workspace (SHARED, 0770, ACL cuong:R) -> thừa hưởng group_id, level, ACL,
     * bit nhóm 0070 */
    FAIL_IF(fsp_perm_register_inherit("/groups/group_2/spec.txt", binh_id, FSP_DEFAULT_FILE_PERM) !=
                (int)FSP_STATUS_CREATED,
            "inherit under SHARED group workspace");
    FAIL_IF(fsp_perm_get_meta("/groups/group_2/spec.txt", &m) != 0 || m.owner_id != binh_id ||
                m.group_id != an_id || m.sharing_level != FSP_LEVEL_SHARED || m.perm_bits != 0674 ||
                m.acl_count != 1 || m.acl[0].user_id != cuong_id ||
                m.acl[0].mask != FSP_ACCESS_READ,
            "child inherits group_id, SHARED, group bits 0070, and ACL");
    FAIL_IF(!fsp_can_access(an_id, "/groups/group_2/spec.txt", FSP_ACCESS_READ) ||
                !fsp_can_access(an_id, "/groups/group_2/spec.txt", FSP_ACCESS_WRITE) ||
                !fsp_can_access(an_id, "/groups/group_2/spec.txt", FSP_ACCESS_SHARE),
            "group member an has R/W/S on binh's file in workspace");
    FAIL_IF(!fsp_can_access(cuong_id, "/groups/group_2/spec.txt", FSP_ACCESS_READ) ||
                fsp_can_access(cuong_id, "/groups/group_2/spec.txt", FSP_ACCESS_WRITE),
            "ACL user cuong inherits READ only");
    FAIL_IF(fsp_can_access(outsider_id, "/groups/group_2/spec.txt", FSP_ACCESS_READ),
            "outsider denied on workspace child");

    /* 3. Tạo trong thư mục PUBLIC thường -> thừa hưởng PUBLIC */
    FAIL_IF(fsp_perm_register_inherit("/home/an_g/pub/readme.txt", an_id, FSP_DEFAULT_FILE_PERM) !=
                (int)FSP_STATUS_CREATED,
            "inherit under PUBLIC dir");
    FAIL_IF(fsp_perm_get_meta("/home/an_g/pub/readme.txt", &m) != 0 ||
                m.sharing_level != FSP_LEVEL_PUBLIC ||
                !fsp_can_access(outsider_id, "/home/an_g/pub/readme.txt", FSP_ACCESS_READ) ||
                fsp_can_access(outsider_id, "/home/an_g/pub/readme.txt", FSP_ACCESS_WRITE),
            "child of PUBLIC dir inherits PUBLIC READ-only for outsiders");

    /* 4. Tạo trực tiếp dưới system containers ("/", "/home", "/groups") -> KHÔNG thừa hưởng PUBLIC
     */
    FAIL_IF(fsp_perm_register_inherit("/top_admin_dir", admin_id, FSP_DEFAULT_DIR_PERM) !=
                (int)FSP_STATUS_CREATED,
            "under /");
    FAIL_IF(fsp_perm_get_meta("/top_admin_dir", &m) != 0 || m.sharing_level != FSP_LEVEL_PRIVATE,
            "child of / stays PRIVATE");
    FAIL_IF(fsp_perm_register_inherit("/home/custom_dir", admin_id, FSP_DEFAULT_DIR_PERM) !=
                (int)FSP_STATUS_CREATED,
            "under /home");
    FAIL_IF(fsp_perm_get_meta("/home/custom_dir", &m) != 0 || m.sharing_level != FSP_LEVEL_PRIVATE,
            "child of /home stays PRIVATE");
    FAIL_IF(fsp_perm_register_inherit("/groups/custom_dir", admin_id, FSP_DEFAULT_DIR_PERM) !=
                (int)FSP_STATUS_CREATED,
            "under /groups");
    FAIL_IF(
        fsp_perm_get_meta("/groups/custom_dir", &m) != 0 || m.sharing_level != FSP_LEVEL_PRIVATE,
        "child of /groups stays PRIVATE");

    /* 5. Edge cases & persistence */
    FAIL_IF(fsp_perm_register_inherit(NULL, an_id, 0644) != (int)FSP_STATUS_BAD_REQUEST,
            "NULL path -> 400");
    FAIL_IF(fsp_perm_register_inherit("/groups/group_2/spec.txt", binh_id, 0644) !=
                (int)FSP_STATUS_CONFLICT,
            "duplicate path -> 409");
    FAIL_IF(fsp_perm_register_inherit("/groups/group_2/bad_perm.txt", binh_id, 01000) !=
                (int)FSP_STATUS_BAD_REQUEST,
            "perm > 0777 -> 400");

    /* Reload from disk to verify persistence */
    fsp_perm_db_destroy();
    FAIL_IF(fsp_perm_db_init(perm_db) != 0, "reload perm db");
    FAIL_IF(fsp_perm_get_meta("/groups/group_2/spec.txt", &m) != 0 || m.group_id != an_id ||
                m.sharing_level != FSP_LEVEL_SHARED || m.perm_bits != 0674 || m.acl_count != 1,
            "inherited metadata persisted cleanly across reload");

    /* 6. Strict Owner Authority: non-owner with SHARE cannot chmod/set_level; cannot self-grant
     * owner */
    FAIL_IF(fsp_perm_chmod(an_id, "/groups/group_2/spec.txt", 0444) != (int)FSP_STATUS_FORBIDDEN,
            "non-owner with group SHARE denied chmod 403");
    FAIL_IF(fsp_perm_set_level(an_id, "/groups/group_2/spec.txt", FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_FORBIDDEN,
            "non-owner with group SHARE denied set_level 403");
    fsp_perm_update_req_t strict_req;
    memset(&strict_req, 0, sizeof(strict_req));
    strict_req.set_perm_bits = true;
    strict_req.perm_bits = 0400;
    FAIL_IF(fsp_perm_update(an_id, "/groups/group_2/spec.txt", &strict_req) !=
                (int)FSP_STATUS_FORBIDDEN,
            "non-owner with SHARE denied perm_update bits 403");
    /* Non-owner with SHARE CAN still grant another user into share_list */
    FAIL_IF(fsp_perm_grant(an_id, "/groups/group_2/spec.txt", outsider_id, FSP_ACCESS_READ) !=
                (int)FSP_STATUS_OK,
            "non-owner with SHARE can still grant ACL");
    /* Owner cannot self-grant via PERM_SET (fsp_perm_update) */
    fsp_perm_update_req_t self_req;
    memset(&self_req, 0, sizeof(self_req));
    self_req.has_grant = true;
    self_req.grant_user_id = binh_id;
    self_req.grant_mask = FSP_ACCESS_READ;
    FAIL_IF(fsp_perm_update(binh_id, "/groups/group_2/spec.txt", &self_req) !=
                (int)FSP_STATUS_BAD_REQUEST,
            "owner self-grant via fsp_perm_update rejected 400");
    /* Only owner CAN chmod & set_level; user id=1 has no Admin override */
    FAIL_IF(fsp_perm_set_level(admin_id, "/groups/group_2/spec.txt", FSP_LEVEL_PUBLIC) !=
                (int)FSP_STATUS_FORBIDDEN,
            "user id=1 has no admin override on binh's file");
    FAIL_IF(fsp_perm_chmod(binh_id, "/groups/group_2/spec.txt", 0670) != (int)FSP_STATUS_OK,
            "owner can chmod");
    FAIL_IF(fsp_perm_set_level(binh_id, "/groups/group_2/spec.txt", FSP_LEVEL_PUBLIC) !=
                (int)FSP_STATUS_OK,
            "owner can set_level");

    /* 7. Recursive chmod/set_level without grant/revoke MUST preserve child custom ACLs,
     * and recursive grant MUST NOT self-grant a child's own owner */
    FAIL_IF(fsp_perm_register("/home/an_g/box", an_id, 0750, FSP_LEVEL_PRIVATE) !=
                (int)FSP_STATUS_CREATED,
            "reg /home/an_g/box");
    FAIL_IF(fsp_perm_register("/home/an_g/box/readme.md", an_id, 0640, FSP_LEVEL_SHARED) !=
                (int)FSP_STATUS_CREATED,
            "reg /home/an_g/box/readme.md");
    FAIL_IF(fsp_perm_grant(an_id, "/home/an_g/box/readme.md", cuong_id, FSP_ACCESS_READ) !=
                (int)FSP_STATUS_OK,
            "grant cuong on readme.md");
    FAIL_IF(fsp_perm_set_recursive(an_id, "/home/an_g/box", 0755, FSP_LEVEL_SHARED, true) !=
                (int)FSP_STATUS_OK,
            "recursive set_perm on box without grant/revoke");
    FAIL_IF(fsp_perm_get_meta("/home/an_g/box/readme.md", &m) != 0 || m.acl_count != 1 ||
                m.acl[0].user_id != cuong_id,
            "child custom ACL preserved across recursive chmod/set_level");

    /* Recursive grant of binh_id on /groups/group_2 by group member an_id must skip self-granting
     * spec.txt (owned by binh_id) */
    fsp_perm_update_req_t rec_grant;
    memset(&rec_grant, 0, sizeof(rec_grant));
    rec_grant.has_grant = true;
    rec_grant.grant_user_id = binh_id;
    rec_grant.grant_mask = FSP_ACCESS_READ;
    rec_grant.recursive = true;
    FAIL_IF(fsp_perm_update(an_id, "/groups/group_2", &rec_grant) != (int)FSP_STATUS_OK,
            "group member an recursive grant binh on group_2");
    FAIL_IF(fsp_perm_get_meta("/groups/group_2/spec.txt", &m) != 0, "meta spec.txt");
    for (size_t i = 0; i < m.acl_count; ++i) {
        FAIL_IF(m.acl[i].user_id == binh_id, "child owner binh must not be self-granted in ACL");
    }

cleanup:
    fsp_perm_db_destroy();
    fsp_user_db_destroy();
    if (perm_db[0])
        unlink(perm_db);
    if (user_db[0])
        unlink(user_db);
    rmdir(tmp_dir);
    if (rc == 0)
        CHECK_NO_FD_LEAK(fds_before);
    return rc;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    printf("====================================================\n");
    printf("  FSP M2 UNIT TESTS (C11 Auth, Session & Perms)     \n");
    printf("====================================================\n");

    RUN_TEST(test_sha256, g_checks);
    RUN_TEST(test_users, g_checks);
    RUN_TEST(test_sessions, g_checks);
    RUN_TEST(test_permissions, g_checks);
    RUN_TEST(test_recursive_perms, g_checks);
    RUN_TEST(test_perm_serialization_headroom_and_bounds, g_checks);
    RUN_TEST(test_perm_and_user_persistence_rollback, g_checks);
    RUN_TEST(test_decode_acl_reentrant_and_lock_safe_destroy, g_checks);
    RUN_TEST(test_register_rollback_on_home_failure, g_checks);
    RUN_TEST(test_password_128_and_monotonic_lockout_eviction, g_checks);
    RUN_TEST(test_session_monotonic_ttl_and_const_time_token, g_checks);
    RUN_TEST(test_session_proactive_reaping, g_checks);
    RUN_TEST(test_session_cap_pa1_and_ctx_token_binding, g_checks);
    RUN_TEST(test_case_insensitive_username_and_perm_virtual_paths, g_checks);
    RUN_TEST(test_perm_atomic_update_recursive_share_guard_and_acl_limit, g_checks);
    RUN_TEST(test_group_member_count_and_parent_inheritance, g_checks);

    printf("====================================================\n");
    printf("  ALL M2 UNIT TESTS PASSED SUCCESSFULLY! (%d/16)  \n", g_checks);
    printf("====================================================\n");
    return 0;
}
