/*
 * ============================================================================
 * Headless Adversarial Tests for Main Window 2-Pane & Log Logic (M4.4)
 * @covers: UC04, UC05, UC06, UC07, UC08, UC09, UC10, UC11,
 *          FR-7.2, NFR-F1, NFR-F2, NFR-F3, NFR-F4
 * ============================================================================
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "client/gui_main_logic.h"
#include "common/FSPProtocol.h"
#include "test_util.h"

/* @covers: UC04, NFR-F1 */
static int test_local_list_dir_sorting_and_fd_hygiene(void) {
    int fd_before = fsp_test_count_open_fds();

    char tmp_dir[] = "/tmp/fsp_m44_local_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "mkdtemp must succeed");

    char p_sub1[512];
    char p_sub2[512];
    char p_f1[512];
    char p_f2[512];
    snprintf(p_sub1, sizeof(p_sub1), "%s/zebra_dir", tmp_dir);
    snprintf(p_sub2, sizeof(p_sub2), "%s/Alpha_dir", tmp_dir);
    snprintf(p_f1, sizeof(p_f1), "%s/note.txt", tmp_dir);
    snprintf(p_f2, sizeof(p_f2), "%s/app.bin", tmp_dir);

    CHECK(mkdir(p_sub1, 0755) == 0, "mkdir zebra_dir");
    CHECK(mkdir(p_sub2, 0755) == 0, "mkdir Alpha_dir");

    FILE *fp1 = fopen(p_f1, "wb");
    CHECK(fp1 != NULL, "create note.txt");
    fwrite("hello", 1, 5, fp1);
    fclose(fp1);

    FILE *fp2 = fopen(p_f2, "wb");
    CHECK(fp2 != NULL, "create app.bin");
    fwrite("1234567890", 1, 10, fp2);
    fclose(fp2);

    gui_local_entry_t entries[16];
    size_t count = 0;
    int rc = gui_local_list_dir(tmp_dir, entries, 16, &count);

    unlink(p_f1);
    unlink(p_f2);
    rmdir(p_sub1);
    rmdir(p_sub2);
    rmdir(tmp_dir);

    CHECK(rc == 0, "gui_local_list_dir must succeed on existing dir");
    CHECK(count == 4u, "expected 4 entries");
    CHECK(entries[0].is_dir && strcmp(entries[0].name, "Alpha_dir") == 0,
          "first entry must be Alpha_dir");
    CHECK(entries[1].is_dir && strcmp(entries[1].name, "zebra_dir") == 0,
          "second entry must be zebra_dir");
    CHECK(!entries[2].is_dir && strcmp(entries[2].name, "app.bin") == 0 && entries[2].size == 10u,
          "third entry must be app.bin (10 bytes)");
    CHECK(!entries[3].is_dir && strcmp(entries[3].name, "note.txt") == 0 && entries[3].size == 5u,
          "fourth entry must be note.txt (5 bytes)");

    /* Fail-closed với đường dẫn không tồn tại */
    CHECK(gui_local_list_dir("/tmp/fsp_nonexistent_dir_m44_xyz", entries, 16, &count) == -1,
          "nonexistent dir must fail-closed");
    CHECK(count == 0u, "count must be 0 on error");

    CHECK_NO_FD_LEAK(fd_before);
    return 0;
}

/* @covers: UC04, UC05 */
static int test_path_parent_join_basename(void) {
    char buf[GUI_PATH_MAX];

    gui_path_parent("/home/an/BaoCao", buf, sizeof(buf));
    CHECK(strcmp(buf, "/home/an") == 0, "parent of /home/an/BaoCao");

    gui_path_parent("/home/an/", buf, sizeof(buf));
    CHECK(strcmp(buf, "/home") == 0, "parent with trailing slash");

    gui_path_parent("/home", buf, sizeof(buf));
    CHECK(strcmp(buf, "/") == 0, "parent of /home is /");

    gui_path_parent("/", buf, sizeof(buf));
    CHECK(strcmp(buf, "/") == 0, "parent of / is /");

    gui_path_join("/", "report.pdf", buf, sizeof(buf));
    CHECK(strcmp(buf, "/report.pdf") == 0, "join root + file");

    gui_path_join("/home/an", "/docs", buf, sizeof(buf));
    CHECK(strcmp(buf, "/home/an/docs") == 0, "join trims duplicate slash");

    gui_path_join("/home/an/", "docs", buf, sizeof(buf));
    CHECK(strcmp(buf, "/home/an/docs") == 0, "join base trailing slash");

    gui_path_basename("/home/an/slide.pptx", buf, sizeof(buf));
    CHECK(strcmp(buf, "slide.pptx") == 0, "basename file");

    gui_path_basename("/home/an/", buf, sizeof(buf));
    CHECK(strcmp(buf, "an") == 0, "basename trailing slash");

    gui_path_basename("/", buf, sizeof(buf));
    CHECK(strcmp(buf, "/") == 0, "basename root");
    return 0;
}

/* @covers: UC04, FR-7.2 */
static int test_format_size_perm_and_level(void) {
    char sbuf[32];
    gui_format_size(true, 9999, sbuf, sizeof(sbuf));
    CHECK(strcmp(sbuf, "--") == 0, "dir size must be --");

    gui_format_size(false, 512, sbuf, sizeof(sbuf));
    CHECK(strcmp(sbuf, "512 B") == 0, "bytes format");

    gui_format_size(false, 2048, sbuf, sizeof(sbuf));
    CHECK(strcmp(sbuf, "2.0 KB") == 0, "KB format");

    gui_format_size(false, 5u * 1024u * 1024u, sbuf, sizeof(sbuf));
    CHECK(strcmp(sbuf, "5.0 MB") == 0, "MB format");

    char pstr[10];
    gui_format_perm_str(0755, pstr);
    CHECK(strcmp(pstr, "rwsr-sr-s") == 0, "0755 -> rwsr-sr-s");

    gui_format_perm_str(0640, pstr);
    CHECK(strcmp(pstr, "rw-r-----") == 0, "0640 -> rw-r-----");

    CHECK(strcmp(gui_format_sharing_level(FSP_LEVEL_PRIVATE), "PRV") == 0, "PRIVATE -> PRV");
    CHECK(strcmp(gui_format_sharing_level(FSP_LEVEL_SHARED), "SHR") == 0, "SHARED -> SHR");
    CHECK(strcmp(gui_format_sharing_level(FSP_LEVEL_PUBLIC), "PUB") == 0, "PUBLIC -> PUB");
    return 0;
}

/* @covers: NFR-F2, NFR-F4 */
static int test_error_vietnamese_and_log_line(void) {
    char msg[256];
    gui_main_format_error(CMD_DELETE, FSP_STATUS_FORBIDDEN, NULL, msg, sizeof(msg));
    CHECK(strstr(msg, "403") != NULL && strstr(msg, "quyền") != NULL,
          "403 error must be clear Vietnamese");

    gui_main_format_error(CMD_MKDIR, FSP_STATUS_CONFLICT, NULL, msg, sizeof(msg));
    CHECK(strstr(msg, "409") != NULL, "409 conflict message");

    gui_main_format_error(CMD_LIST, FSP_STATUS_UNAUTHORIZED, NULL, msg, sizeof(msg));
    CHECK(strstr(msg, "401") != NULL, "401 unauthorized message");

    gui_main_format_error(CMD_UPLOAD, FSP_STATUS_INTERNAL_SERVER_ERROR, "Disk full", msg,
                          sizeof(msg));
    CHECK(strstr(msg, "500") != NULL, "500 internal error message");

    client_net_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_LIST;
    ev.status = FSP_STATUS_OK;
    ev.dir_count = 5;
    snprintf(ev.path, sizeof(ev.path), "/home/an");

    char log_line[512];
    gui_format_log_line(&ev, log_line, sizeof(log_line));
    CHECK(strstr(log_line, "DIR_LIST /home/an ... 200 OK (5 mục)") != NULL,
          "FileZilla-style log line for DIR_LIST");
    return 0;
}

/* @covers: UC04, UC05, UC06, UC07, UC08, UC09, UC10, UC11, NFR-F3 */
static int test_main_state_busy_and_event_transitions(void) {
    gui_main_state_t st;
    gui_main_state_init(&st, "/tmp", "/home/an");
    CHECK(!st.nav_busy && !st.op_busy, "initial state not busy");
    CHECK(strcmp(st.local_cwd, "/tmp") == 0, "local_cwd initialized");
    CHECK(strcmp(st.remote_cwd, "/home/an") == 0, "remote_cwd initialized");

    /* NFR-F3: khóa điều hướng chống bấm lặp */
    CHECK(!gui_main_begin_nav(&st, CMD_LIST, 0), "req_id 0 rejected");
    CHECK(gui_main_begin_nav(&st, CMD_LIST, 11), "begin LIST nav");
    CHECK(st.nav_busy, "nav_busy set");
    CHECK(!gui_main_begin_nav(&st, CMD_CD, 12), "double nav rejected while busy");

    client_net_event_t ev;
    char err[256];
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_LIST;
    ev.req_id = 11;
    ev.status = FSP_STATUS_OK;
    snprintf(ev.path, sizeof(ev.path), "/home/an");
    CHECK(gui_main_handle_event(&st, &ev, err, sizeof(err)) == GUI_MAIN_EV_REMOTE_LIST_OK,
          "LIST OK outcome");
    CHECK(!st.nav_busy, "nav_busy cleared on LIST result");

    /* NFR-F3: khóa thao tác tệp + làm mới ngăn tương ứng */
    CHECK(gui_main_begin_op(&st, 21), "begin upload op");
    CHECK(st.op_busy, "op_busy set");
    CHECK(!gui_main_begin_op(&st, 22), "double op rejected while busy");

    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_UPLOAD;
    ev.req_id = 21;
    ev.status = FSP_STATUS_CREATED;
    CHECK(gui_main_handle_event(&st, &ev, err, sizeof(err)) == GUI_MAIN_EV_OP_OK_REFRESH_REMOTE,
          "UPLOAD OK triggers remote refresh");
    CHECK(!st.op_busy, "op_busy cleared");

    /* Download thành công -> làm mới ngăn Local */
    CHECK(gui_main_begin_op(&st, 23), "begin download op");
    ev.cmd_type = CMD_DOWNLOAD;
    ev.req_id = 23;
    ev.status = FSP_STATUS_OK;
    CHECK(gui_main_handle_event(&st, &ev, err, sizeof(err)) == GUI_MAIN_EV_OP_OK_REFRESH_LOCAL,
          "DOWNLOAD OK triggers local refresh");
    CHECK(!st.op_busy, "op_busy cleared");

    /* 401 -> phiên hết hạn (fail-closed) */
    CHECK(gui_main_begin_op(&st, 24), "begin mkdir op");
    ev.cmd_type = CMD_MKDIR;
    ev.req_id = 24;
    ev.status = FSP_STATUS_UNAUTHORIZED;
    CHECK(gui_main_handle_event(&st, &ev, err, sizeof(err)) == GUI_MAIN_EV_SESSION_EXPIRED,
          "401 triggers session expired");
    CHECK(!st.op_busy, "op_busy cleared on 401");
    CHECK(strstr(err, "401") != NULL, "401 error message populated");
    return 0;
}

int main(void) {
    int passed = 0;
    RUN_TEST(test_local_list_dir_sorting_and_fd_hygiene, passed);
    RUN_TEST(test_path_parent_join_basename, passed);
    RUN_TEST(test_format_size_perm_and_level, passed);
    RUN_TEST(test_error_vietnamese_and_log_line, passed);
    RUN_TEST(test_main_state_busy_and_event_transitions, passed);
    printf("All %d M4.4 GUI main logic tests passed!\n", passed);
    return 0;
}
