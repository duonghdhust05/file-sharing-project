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

    /* CMD_CD OK cập nhật remote_cwd; sự kiện nhiễu/lệch req_id giữ nguyên nav_busy */
    CHECK(gui_main_begin_nav(&st, CMD_CD, 30), "begin CD nav");
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_PROGRESS;
    ev.req_id = 30;
    CHECK(gui_main_handle_event(&st, &ev, err, sizeof(err)) == GUI_MAIN_EV_NONE,
          "progress event ignored by main state");
    CHECK(st.nav_busy, "nav_busy stays locked on progress event");

    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_CD;
    ev.req_id = 999;
    ev.status = FSP_STATUS_OK;
    CHECK(gui_main_handle_event(&st, &ev, err, sizeof(err)) == GUI_MAIN_EV_NONE,
          "mismatched req_id ignored");
    CHECK(st.nav_busy, "nav_busy stays locked on mismatched req_id");

    ev.req_id = 30;
    snprintf(ev.path, sizeof(ev.path), "/home/an/docs");
    CHECK(gui_main_handle_event(&st, &ev, err, sizeof(err)) == GUI_MAIN_EV_REMOTE_CD_OK,
          "CD OK returns GUI_MAIN_EV_REMOTE_CD_OK");
    CHECK(!st.nav_busy && strcmp(st.remote_cwd, "/home/an/docs") == 0,
          "remote_cwd updated on CD OK");

    /* Lỗi nghiệp vụ 403 -> GUI_MAIN_EV_ERROR (mở khóa op_busy, không đá về login) */
    CHECK(gui_main_begin_op(&st, 31), "begin delete op");
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_DELETE;
    ev.req_id = 31;
    ev.status = FSP_STATUS_FORBIDDEN;
    CHECK(gui_main_handle_event(&st, &ev, err, sizeof(err)) == GUI_MAIN_EV_ERROR,
          "403 returns GUI_MAIN_EV_ERROR");
    CHECK(!st.op_busy && strstr(err, "403") != NULL, "op_busy cleared and 403 formatted");
    return 0;
}

/* @covers: UC08, UC09, UC10, UC11, FR-7.4, NFR-F2, NFR-F4 */
static int test_transfer_queue_lifecycle_and_errors(void) {
    gui_transfer_queue_t q;
    gui_transfer_queue_init(&q);
    CHECK(q.count == 0u, "queue initialized empty");

    /* Fail-closed đầu vào không hợp lệ */
    CHECK(gui_transfer_queue_add(&q, 0, true, false, "a.txt") == -1, "req_id 0 rejected");
    CHECK(gui_transfer_queue_add(&q, 100, true, false, "") == -1, "empty name rejected");
    CHECK(gui_transfer_queue_add(&q, 100, true, false, NULL) == -1, "NULL name rejected");
    CHECK(q.count == 0u, "count remains 0 on invalid add");

    /* Upload 1 file + progress clamping + hoàn tất 200 OK */
    int idx0 = gui_transfer_queue_add(&q, 101, true, false, "slide.pptx");
    CHECK(idx0 == 0, "first item at index 0");
    CHECK(q.count == 1u, "count is 1");
    CHECK(q.items[0].active && !q.items[0].done && q.items[0].percent == 0,
          "new item active at 0%");

    CHECK(gui_transfer_queue_on_progress(&q, 101, 62, 6200, 10000) == 0, "progress 62%");
    CHECK(q.items[0].percent == 62, "percent updated to 62");
    CHECK(strstr(q.items[0].status_text, "Đang truyền") != NULL,
          "status_text reflects active transfer");

    CHECK(gui_transfer_queue_on_progress(&q, 101, -5, 0, 10000) == 0, "negative pct clamped");
    CHECK(q.items[0].percent == 0, "clamped to 0");
    CHECK(gui_transfer_queue_on_progress(&q, 101, 150, 10000, 10000) == 0, "over 100% clamped");
    CHECK(q.items[0].percent == 100, "clamped to 100");

    CHECK(gui_transfer_queue_on_result(&q, 101, FSP_STATUS_OK, NULL, 0) == 0, "result OK");
    CHECK(!q.items[0].active && q.items[0].done && !q.items[0].failed, "item marked succeeded");
    CHECK(q.items[0].percent == 100, "percent 100 on success");
    CHECK(strcmp(q.items[0].status_text, "Thành công") == 0, "exact success status");

    /* Download thư mục có skipped > 0 */
    int idx1 = gui_transfer_queue_add(&q, 102, false, true, "Docs");
    CHECK(idx1 == 1, "second item at index 1");
    CHECK(gui_transfer_queue_on_result(&q, 102, FSP_STATUS_OK, NULL, 2) == 1, "folder result OK");
    CHECK(q.items[1].done && !q.items[1].failed && q.items[1].percent == 100, "folder marked done");
    CHECK(strstr(q.items[1].status_text, "2") != NULL, "skipped count shown in status");

    /* Download lỗi 403 -> failed + thông điệp tiếng Việt (NFR-F2) */
    int idx2 = gui_transfer_queue_add(&q, 103, false, false, "secret.txt");
    CHECK(idx2 == 2, "third item at index 2");
    CHECK(gui_transfer_queue_on_result(&q, 103, FSP_STATUS_FORBIDDEN, "Denied", 0) == 2,
          "403 result recorded");
    CHECK(q.items[2].done && q.items[2].failed, "item marked failed");
    CHECK(strstr(q.items[2].status_text, "403") != NULL, "403 code in status_text");

    /* req_id lạ trả -1 */
    CHECK(gui_transfer_queue_on_progress(&q, 9999, 10, 10, 100) == -1,
          "unknown req_id progress returns -1");
    CHECK(gui_transfer_queue_on_result(&q, 9999, FSP_STATUS_OK, NULL, 0) == -1,
          "unknown req_id result returns -1");
    return 0;
}

/* @covers: UC08, UC09, NFR-F4 */
static int test_transfer_queue_capacity_and_eviction(void) {
    gui_transfer_queue_t q;
    gui_transfer_queue_init(&q);

    for (size_t i = 0; i < GUI_QUEUE_MAX; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "file_%zu.bin", i + 1);
        int idx = gui_transfer_queue_add(&q, (uint64_t)(i + 1), true, false, name);
        CHECK(idx == (int)i, "sequential add succeeds up to GUI_QUEUE_MAX");
    }
    CHECK(q.count == GUI_QUEUE_MAX, "queue full");

    /* Toàn bộ đang active -> từ chối fail-closed */
    CHECK(gui_transfer_queue_add(&q, 65, true, false, "overflow.bin") == -1,
          "full active queue rejects new item");
    CHECK(q.count == GUI_QUEUE_MAX, "count unchanged on rejection");

    /* Đánh dấu mục 1 hoàn tất -> thêm mục 65 phải đẩy mục 1 ra */
    CHECK(gui_transfer_queue_on_result(&q, 1, FSP_STATUS_OK, NULL, 0) == 0, "complete item 1");
    int idx_new = gui_transfer_queue_add(&q, 65, true, false, "next.bin");
    CHECK(idx_new == (int)(GUI_QUEUE_MAX - 1), "evicted completed item and appended at tail");
    CHECK(q.count == GUI_QUEUE_MAX, "count stays GUI_QUEUE_MAX");
    CHECK(q.items[GUI_QUEUE_MAX - 1].req_id == 65, "tail item has req_id 65");
    return 0;
}

/* @covers: UC13, FR-7.6 */
static int test_perm_dialog_bit_mapping_and_level(void) {
    uint16_t bits =
        gui_perm_bits_from_flags(true, true, false, true, false, false, false, false, true);
    CHECK(bits == 0641u, "flags -> 0641");

    char oct[8];
    gui_perm_format_octal(bits, oct);
    CHECK(strcmp(oct, "0641") == 0, "octal 0641");

    gui_perm_format_octal(01755u, oct);
    CHECK(strcmp(oct, "0755") == 0, "high bits masked to 0755");

    bool ow_r, ow_w, ow_s, gr_r, gr_w, gr_s, ot_r, ot_w, ot_s;
    gui_perm_flags_from_bits(bits, &ow_r, &ow_w, &ow_s, &gr_r, &gr_w, &gr_s, &ot_r, &ot_w, &ot_s);
    CHECK(ow_r && ow_w && !ow_s, "owner flags roundtrip");
    CHECK(gr_r && !gr_w && !gr_s, "group flags roundtrip");
    CHECK(!ot_r && !ot_w && ot_s, "other flags roundtrip");

    /* NULL pointer tolerance */
    gui_perm_flags_from_bits(0700u, &ow_r, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    CHECK(ow_r, "owner read decoded with NULL siblings");

    CHECK(strcmp(gui_perm_level_to_str(FSP_LEVEL_PRIVATE), "PRIVATE") == 0, "PRIVATE str");
    CHECK(strcmp(gui_perm_level_to_str(FSP_LEVEL_SHARED), "SHARED") == 0, "SHARED str");
    CHECK(strcmp(gui_perm_level_to_str(FSP_LEVEL_PUBLIC), "PUBLIC") == 0, "PUBLIC str");
    CHECK(strcmp(gui_perm_level_to_str(99), "PRIVATE") == 0, "unknown level defaults PRIVATE");
    return 0;
}

/* @covers: UC12, FR-7.5 */
static int test_search_input_normalization(void) {
    char kw[128];
    char ext[32];

    CHECK(gui_search_normalize_input("  baocao  ", "  pdf  ", kw, sizeof(kw), ext, sizeof(ext)),
          "trim spaces and add dot prefix");
    CHECK(strcmp(kw, "baocao") == 0 && strcmp(ext, ".pdf") == 0, "baocao + .pdf");

    CHECK(gui_search_normalize_input("slide", ".pptx", kw, sizeof(kw), ext, sizeof(ext)),
          "keep existing dot prefix");
    CHECK(strcmp(kw, "slide") == 0 && strcmp(ext, ".pptx") == 0, "slide + .pptx");

    CHECK(gui_search_normalize_input("report", "", kw, sizeof(kw), ext, sizeof(ext)),
          "keyword only allowed");
    CHECK(strcmp(kw, "report") == 0 && strcmp(ext, "") == 0, "report + empty ext");

    CHECK(gui_search_normalize_input("", "txt", kw, sizeof(kw), ext, sizeof(ext)),
          "ext only allowed");
    CHECK(strcmp(kw, "") == 0 && strcmp(ext, ".txt") == 0, "empty kw + .txt");

    CHECK(!gui_search_normalize_input("   ", " . ", kw, sizeof(kw), ext, sizeof(ext)),
          "empty kw and dot-only ext rejected fail-closed");
    CHECK(!gui_search_normalize_input(NULL, NULL, kw, sizeof(kw), ext, sizeof(ext)),
          "NULL inputs rejected fail-closed");
    return 0;
}

/* @covers: NFR-F2, NFR-F4, NFR-F5 */
static int test_i18n_english_errors_log_and_queue(void) {
    char msg[256];
    /* Server VI message must become 100% EN in EN mode */
    gui_main_format_error_lang(CMD_PERM_SET, FSP_STATUS_FORBIDDEN,
                               "Tu choi truy cap (Khong co quyen SHARE)", msg, sizeof(msg),
                               FSP_LANG_EN);
    CHECK(strstr(msg, "403") != NULL && strstr(msg, "permission") != NULL &&
              strstr(msg, "Tu choi") == NULL,
          "EN 403 error has zero Vietnamese mixing");

    /* Server EN message must become 100% VI in VI mode */
    gui_main_format_error_lang(CMD_DELETE, FSP_STATUS_FORBIDDEN,
                               "Permission denied, reserved path or unsafe symlink", msg,
                               sizeof(msg), FSP_LANG_VI);
    CHECK(strstr(msg, "403") != NULL && strstr(msg, "quyền") != NULL &&
              strstr(msg, "Permission denied") == NULL,
          "VI 403 error has zero English mixing");

    /* Slice M4-2 (RT-M4-05b): FSP_ERR_CTX_PERM 413 must explain 32-user ACL cap in EN & VI */
    gui_main_format_error_lang(CMD_PERM_GRANT, FSP_STATUS_PAYLOAD_TOO_LARGE,
                               "Share list full (max 32)", msg, sizeof(msg), FSP_LANG_EN);
    CHECK(strstr(msg, "413") != NULL && strstr(msg, "32") != NULL,
          "EN 413 perm error explains 32-user share limit");
    gui_main_format_error_lang(CMD_PERM_GRANT, FSP_STATUS_PAYLOAD_TOO_LARGE,
                               "Share list full (max 32)", msg, sizeof(msg), FSP_LANG_VI);
    CHECK(strstr(msg, "413") != NULL && strstr(msg, "32") != NULL && strstr(msg, "chia sẻ") != NULL,
          "VI 413 perm error explains 32-user share limit");

    client_net_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_LIST;
    ev.status = FSP_STATUS_OK;
    ev.dir_count = 5;
    snprintf(ev.path, sizeof(ev.path), "/home/an");

    char log_line[512];
    gui_format_log_line_lang(&ev, log_line, sizeof(log_line), FSP_LANG_EN);
    CHECK(strstr(log_line, "DIR_LIST /home/an ... 200 OK (5 items)") != NULL,
          "EN log keeps protocol name and translates summary");

    gui_transfer_queue_t q;
    gui_transfer_queue_init(&q);
    CHECK(gui_transfer_queue_add_lang(&q, 10, true, false, "report.bin", FSP_LANG_EN) == 0,
          "add EN queue item");
    CHECK(strstr(q.items[0].status_text, "Waiting") != NULL, "EN waiting status");
    CHECK(gui_transfer_queue_on_progress_lang(&q, 10, 50, 500, 1000, FSP_LANG_EN) == 0,
          "EN progress");
    CHECK(strstr(q.items[0].status_text, "Transferring") != NULL, "EN transferring status");
    CHECK(gui_transfer_queue_on_result_lang(&q, 10, FSP_STATUS_OK, NULL, 0, FSP_LANG_EN) == 0,
          "EN done");
    CHECK(strcmp(q.items[0].status_text, "Completed") == 0, "EN completed status");

    gui_transfer_queue_retranslate(&q, FSP_LANG_VI);
    CHECK(strcmp(q.items[0].status_text, "Thành công") == 0, "retranslate queue item to VI");
    return 0;
}

/* @covers: UC02, UC03, NFR-D4, NFR-F1, NFR-F2, NFR-F4 */
static int test_nfr_d4_conn_state_events_and_i18n(void) {
    /* Kiem tra toan ven tu dien EN/VI cho moi khoa i18n */
    for (size_t i = 0; i < fsp_i18n_count(); ++i) {
        const char *en = fsp_i18n_tr(FSP_LANG_EN, (fsp_msg_id_t)i);
        const char *vi = fsp_i18n_tr(FSP_LANG_VI, (fsp_msg_id_t)i);
        CHECK(en != NULL && en[0] != '\0', "moi khoa i18n EN phai co gia tri");
        CHECK(vi != NULL && vi[0] != '\0', "moi khoa i18n VI phai co gia tri");
    }

    gui_main_state_t st;
    gui_main_state_init(&st, "/tmp", "/home/an");
    CHECK(gui_main_begin_nav(&st, CMD_LIST, 55), "lock nav_busy");
    CHECK(gui_main_begin_op(&st, 66), "lock op_busy");

    client_net_event_t ev;
    char msg[256];
    char log_line[512];

    /* 1. CLIENT_CONN_RECONNECTING khong duoc mo khoa nav_busy/op_busy */
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_CONN_STATE;
    ev.conn_state = CLIENT_CONN_RECONNECTING;
    ev.retry_attempt = 2u;
    ev.retry_max = 4u;
    snprintf(ev.endpoint_host, sizeof(ev.endpoint_host), "127.0.0.1");
    ev.endpoint_port = 8089u;

    CHECK(gui_main_handle_event_lang(&st, &ev, msg, sizeof(msg), FSP_LANG_EN) ==
              GUI_MAIN_EV_RECONNECTING,
          "RECONNECTING outcome");
    CHECK(st.nav_busy && st.op_busy, "RECONNECTING khong pha vo nav_busy/op_busy");
    CHECK(strstr(msg, "2/4") != NULL && strstr(msg, "127.0.0.1:8089") != NULL &&
              strstr(msg, "Reconnecting") != NULL,
          "EN reconnecting banner");

    CHECK(gui_main_handle_event_lang(&st, &ev, msg, sizeof(msg), FSP_LANG_VI) ==
              GUI_MAIN_EV_RECONNECTING,
          "VI RECONNECTING outcome");
    CHECK(strstr(msg, "2/4") != NULL && strstr(msg, "127.0.0.1:8089") != NULL &&
              strstr(msg, "kết nối lại") != NULL,
          "VI reconnecting banner");

    gui_format_log_line_lang(&ev, log_line, sizeof(log_line), FSP_LANG_EN);
    CHECK(strstr(log_line, "RECONNECT") != NULL && strstr(log_line, "127.0.0.1:8089") != NULL,
          "RECONNECTING log line");

    /* 2. CLIENT_CONN_RECONNECTED cap nhat remote_cwd & format log EN/VI */
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_CONN_STATE;
    ev.conn_state = CLIENT_CONN_RECONNECTED;
    snprintf(ev.endpoint_host, sizeof(ev.endpoint_host), "127.0.0.1");
    ev.endpoint_port = 8089u;
    snprintf(ev.path, sizeof(ev.path), "/home/an/docs");

    CHECK(gui_main_handle_event_lang(&st, &ev, msg, sizeof(msg), FSP_LANG_EN) ==
              GUI_MAIN_EV_RECONNECTED,
          "RECONNECTED outcome");
    CHECK(strcmp(st.remote_cwd, "/home/an/docs") == 0, "RECONNECTED cap nhat remote_cwd");
    CHECK(st.nav_busy && st.op_busy, "RECONNECTED khong mo khoa nham busy");

    gui_format_log_line_lang(&ev, log_line, sizeof(log_line), FSP_LANG_EN);
    CHECK(strstr(log_line, "127.0.0.1:8089") != NULL && strstr(log_line, "/home/an/docs") != NULL,
          "EN RECONNECTED log line");
    gui_format_log_line_lang(&ev, log_line, sizeof(log_line), FSP_LANG_VI);
    CHECK(strstr(log_line, "127.0.0.1:8089") != NULL && strstr(log_line, "/home/an/docs") != NULL &&
              strstr(log_line, "kết nối lại") != NULL,
          "VI RECONNECTED log line");

    /* 3. CLIENT_CONN_AUTH_FAILED giai phong busy va bao loi 401 ro nghia */
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_CONN_STATE;
    ev.conn_state = CLIENT_CONN_AUTH_FAILED;
    snprintf(ev.endpoint_host, sizeof(ev.endpoint_host), "127.0.0.1");
    ev.endpoint_port = 8089u;

    CHECK(gui_main_handle_event_lang(&st, &ev, msg, sizeof(msg), FSP_LANG_EN) ==
              GUI_MAIN_EV_CONN_LOST,
          "AUTH_FAILED -> GUI_MAIN_EV_CONN_LOST");
    CHECK(!st.nav_busy && !st.op_busy, "AUTH_FAILED giai phong busy");
    CHECK(strstr(msg, "401") != NULL, "EN AUTH_FAILED co ma 401");

    CHECK(gui_main_handle_event_lang(&st, &ev, msg, sizeof(msg), FSP_LANG_VI) ==
              GUI_MAIN_EV_CONN_LOST,
          "VI AUTH_FAILED -> GUI_MAIN_EV_CONN_LOST");
    CHECK(strstr(msg, "401") != NULL && strstr(msg, "Xác thực") != NULL, "VI AUTH_FAILED sach VI");

    /* 4. CLIENT_CONN_DISCONNECTED giai phong busy va bao mat ket noi */
    CHECK(gui_main_begin_nav(&st, CMD_CD, 77), "re-lock nav_busy");
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_CONN_STATE;
    ev.conn_state = CLIENT_CONN_DISCONNECTED;
    CHECK(gui_main_handle_event_lang(&st, &ev, msg, sizeof(msg), FSP_LANG_EN) ==
              GUI_MAIN_EV_CONN_LOST,
          "DISCONNECTED -> GUI_MAIN_EV_CONN_LOST");
    CHECK(!st.nav_busy && !st.op_busy, "DISCONNECTED giai phong busy");
    CHECK(strstr(msg, "Connection lost") != NULL, "EN DISCONNECTED message");

    CHECK(gui_main_handle_event_lang(&st, &ev, msg, sizeof(msg), FSP_LANG_VI) ==
              GUI_MAIN_EV_CONN_LOST,
          "VI DISCONNECTED -> GUI_MAIN_EV_CONN_LOST");
    CHECK(strstr(msg, "Mất kết nối") != NULL, "VI DISCONNECTED message");

    return 0;
}

/* ---------------------------------------------------------------------------
 * Slice M4-3 (RT-M4-06c, RT-M4-05a): Reset pending reqs on logout & local dir i18n
 * @covers: UC03, NFR-F2, NFR-F3
 * ------------------------------------------------------------------------- */
static int test_m4_slice3_reset_pending_blocks_stale_responses(void) {
    gui_main_state_t st;
    gui_main_state_init(&st, "/tmp/local", "/home/an");

    /* NULL safety */
    gui_main_state_reset_pending(NULL);

    CHECK(gui_main_begin_nav(&st, CMD_LIST, 41), "lock nav_busy with LIST req 41");
    CHECK(gui_main_begin_op(&st, 42), "lock op_busy with UPLOAD req 42");

    /* Simulate logout / session expired clearing in-flight req_ids */
    gui_main_state_reset_pending(&st);
    CHECK(!st.nav_busy && !st.op_busy, "reset_pending clears nav_busy and op_busy");
    CHECK(st.list_req_id == 0 && st.cd_req_id == 0 && st.op_req_id == 0,
          "reset_pending zeroes all pending req_ids");
    CHECK(strcmp(st.local_cwd, "/tmp/local") == 0 && strcmp(st.remote_cwd, "/home/an") == 0,
          "reset_pending preserves local_cwd and remote_cwd");

    /* Late responses from pre-logout commands must be ignored (GUI_MAIN_EV_NONE) */
    client_net_event_t ev;
    char err[256];
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_LIST;
    ev.req_id = 41;
    ev.status = FSP_STATUS_INTERNAL_SERVER_ERROR;
    CHECK(gui_main_handle_event_lang(&st, &ev, err, sizeof(err), FSP_LANG_EN) == GUI_MAIN_EV_NONE,
          "late pre-logout LIST error ignored");

    ev.cmd_type = CMD_UPLOAD;
    ev.req_id = 42;
    ev.status = FSP_STATUS_FORBIDDEN;
    CHECK(gui_main_handle_event_lang(&st, &ev, err, sizeof(err), FSP_LANG_EN) == GUI_MAIN_EV_NONE,
          "late pre-logout UPLOAD error ignored");

    /* Verify local-dir error i18n keys exist cleanly in EN & VI (RT-M4-05a) */
    const char *en_title = fsp_i18n_tr(FSP_LANG_EN, FSP_MSG_DLG_LOCAL_DIR_ERR_TITLE);
    const char *en_body = fsp_i18n_tr(FSP_LANG_EN, FSP_MSG_DLG_LOCAL_DIR_ERR);
    const char *vi_title = fsp_i18n_tr(FSP_LANG_VI, FSP_MSG_DLG_LOCAL_DIR_ERR_TITLE);
    CHECK(strstr(en_title, "Lỗi") == NULL && strstr(en_body, "Thư mục") == NULL,
          "EN local dir error keys contain zero Vietnamese");
    CHECK(strstr(vi_title, "cục bộ") != NULL, "VI local dir error title populated");

    return 0;
}

/* @covers: UC02, UC04, FR-6.7, NFR-F2 */
static int test_gui_main_workspace_shortcuts(void) {
    gui_main_state_t st;
    gui_main_state_init(&st, "/tmp", "/home/an");
    CHECK(strcmp(st.remote_home, "/home/an") == 0, "default remote_home mirrors initial cwd");
    CHECK(!gui_main_has_group_workspace(&st), "solo user has no group workspace initially");

    gui_main_state_set_workspaces(&st, "/home/an", "/groups/group_2");
    CHECK(gui_main_has_group_workspace(&st), "group workspace detected when non-empty");
    CHECK(strcmp(st.remote_group, "/groups/group_2") == 0, "group workspace path stored");

    gui_main_state_set_workspaces(&st, "/home/an", "");
    CHECK(!gui_main_has_group_workspace(&st), "empty group clears group workspace");

    CHECK(strcmp(fsp_i18n_tr(FSP_LANG_EN, FSP_MSG_BTN_HOME), "Home") == 0, "EN Home label");
    CHECK(strcmp(fsp_i18n_tr(FSP_LANG_EN, FSP_MSG_BTN_GROUP), "Group") == 0, "EN Group label");
    CHECK(strcmp(fsp_i18n_tr(FSP_LANG_VI, FSP_MSG_BTN_HOME), "Cá nhân") == 0, "VI Home label");
    CHECK(strcmp(fsp_i18n_tr(FSP_LANG_VI, FSP_MSG_BTN_GROUP), "Nhóm") == 0, "VI Group label");
    return 0;
}

/* @covers: UC09, NFR-F2, NFR-F4 */
static int test_gui_main_copy_and_move_events(void) {
    gui_main_state_t st;
    gui_main_state_init(&st, "/tmp", "/home/an");

    client_net_event_t ev;
    char err[256];
    char log_line[256];

    CHECK(gui_main_begin_op(&st, 81), "begin COPY op");
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_COPY;
    ev.req_id = 81;
    ev.status = FSP_STATUS_CREATED;
    ev.skipped = 2;
    CHECK(gui_main_handle_event_lang(&st, &ev, err, sizeof(err), FSP_LANG_EN) ==
              GUI_MAIN_EV_OP_OK_REFRESH_REMOTE,
          "CMD_COPY 201 triggers remote refresh");
    gui_format_log_line_lang(&ev, log_line, sizeof(log_line), FSP_LANG_EN);
    CHECK(strstr(log_line, "COPY") != NULL && strstr(log_line, "skipped 2") != NULL,
          "EN COPY log includes skipped count");

    CHECK(gui_main_begin_op(&st, 82), "begin MOVE op");
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_MOVE;
    ev.req_id = 82;
    ev.status = FSP_STATUS_OK;
    CHECK(gui_main_handle_event_lang(&st, &ev, err, sizeof(err), FSP_LANG_VI) ==
              GUI_MAIN_EV_OP_OK_REFRESH_REMOTE,
          "CMD_MOVE 200 triggers remote refresh");
    gui_format_log_line_lang(&ev, log_line, sizeof(log_line), FSP_LANG_VI);
    CHECK(strstr(log_line, "MOVE") != NULL && strstr(log_line, "200 OK") != NULL,
          "VI MOVE log includes MOVE 200 OK");

    CHECK(strcmp(fsp_i18n_tr(FSP_LANG_EN, FSP_MSG_BTN_COPY), "Copy") == 0, "EN Copy button");
    CHECK(strcmp(fsp_i18n_tr(FSP_LANG_EN, FSP_MSG_BTN_MOVE), "Move") == 0, "EN Move button");
    CHECK(strcmp(fsp_i18n_tr(FSP_LANG_VI, FSP_MSG_BTN_COPY), "Sao chép") == 0, "VI Copy button");
    CHECK(strcmp(fsp_i18n_tr(FSP_LANG_VI, FSP_MSG_BTN_MOVE), "Di chuyển") == 0, "VI Move button");
    return 0;
}

/* @covers: UC09, NFR-F2, NFR-F4 */
static int test_gui_picker_validation_and_conflict_i18n(void) {
    CHECK(gui_path_is_same_or_descendant("/home/an/docs", "/home/an/docs"), "exact match");
    CHECK(gui_path_is_same_or_descendant("/home/an/docs", "/home/an/docs/sub/a"),
          "descendant match");
    CHECK(!gui_path_is_same_or_descendant("/home/an/docs", "/home/an/docs2"),
          "sibling prefix must NOT match");
    CHECK(gui_path_is_same_or_descendant("/", "/home/an"), "root is ancestor of all");

    char full[GUI_PATH_MAX];
    bool same = false;

    /* Valid move to another folder */
    CHECK(gui_picker_validate_dest("/home/an/a.txt", false, "/home/an/archive", "a.txt", true, full,
                                   sizeof(full), &same) == GUI_PICKER_OK &&
              strcmp(full, "/home/an/archive/a.txt") == 0 && !same,
          "valid move to archive");

    /* Move to same location rejected */
    CHECK(gui_picker_validate_dest("/home/an/a.txt", false, "/home/an", "a.txt", true, full,
                                   sizeof(full), &same) == GUI_PICKER_ERR_SAME_LOCATION &&
              same,
          "move to exact same location rejected");

    /* Copy to same location allowed with same_path=true (so UI disables Overwrite -> Keep Both) */
    CHECK(gui_picker_validate_dest("/home/an/a.txt", false, "/home/an", "a.txt", false, full,
                                   sizeof(full), &same) == GUI_PICKER_OK &&
              same && strcmp(full, "/home/an/a.txt") == 0,
          "copy to same location allowed with same_path=true");

    /* Directory into its own subtree rejected for both move & copy */
    CHECK(gui_picker_validate_dest("/home/an/docs", true, "/home/an/docs/sub", "docs", true, full,
                                   sizeof(full), &same) == GUI_PICKER_ERR_SELF_SUBTREE,
          "move dir into own subtree rejected");
    CHECK(gui_picker_validate_dest("/home/an/docs", true, "/home/an/docs", "subcopy", false, full,
                                   sizeof(full), &same) == GUI_PICKER_ERR_SELF_SUBTREE,
          "copy dir into itself rejected");

    /* Invalid names rejected */
    CHECK(gui_picker_validate_dest("/home/an/a.txt", false, "/home/an", "bad/name", false, full,
                                   sizeof(full), &same) == GUI_PICKER_ERR_INVALID_NAME,
          "slash in name rejected");
    CHECK(gui_picker_validate_dest("/home/an/a.txt", false, "/home/an", "..", false, full,
                                   sizeof(full), &same) == GUI_PICKER_ERR_INVALID_NAME,
          "dotdot name rejected");
    CHECK(gui_picker_validate_dest("/home/an/a.txt", false, "/home/an", "tmp.part", false, full,
                                   sizeof(full), &same) == GUI_PICKER_ERR_INVALID_NAME,
          ".part name rejected");

    /* Resolved path displayed in COPY/MOVE log lines */
    client_net_event_t ev;
    char log_line[512];
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_COPY;
    ev.status = FSP_STATUS_CREATED;
    snprintf(ev.path, sizeof(ev.path), "/home/an/a (1).txt");
    gui_format_log_line_lang(&ev, log_line, sizeof(log_line), FSP_LANG_EN);
    CHECK(strstr(log_line, "/home/an/a (1).txt") != NULL, "COPY log includes resolved dest path");
    return 0;
}

int main(void) {
    int passed = 0;
    RUN_TEST(test_local_list_dir_sorting_and_fd_hygiene, passed);
    RUN_TEST(test_path_parent_join_basename, passed);
    RUN_TEST(test_format_size_perm_and_level, passed);
    RUN_TEST(test_error_vietnamese_and_log_line, passed);
    RUN_TEST(test_main_state_busy_and_event_transitions, passed);
    RUN_TEST(test_transfer_queue_lifecycle_and_errors, passed);
    RUN_TEST(test_transfer_queue_capacity_and_eviction, passed);
    RUN_TEST(test_perm_dialog_bit_mapping_and_level, passed);
    RUN_TEST(test_search_input_normalization, passed);
    RUN_TEST(test_i18n_english_errors_log_and_queue, passed);
    RUN_TEST(test_nfr_d4_conn_state_events_and_i18n, passed);
    RUN_TEST(test_m4_slice3_reset_pending_blocks_stale_responses, passed);
    RUN_TEST(test_gui_main_workspace_shortcuts, passed);
    RUN_TEST(test_gui_main_copy_and_move_events, passed);
    RUN_TEST(test_gui_picker_validation_and_conflict_i18n, passed);
    printf("All %d M4.4-M4.6 GUI main logic tests passed!\n", passed);
    return 0;
}
