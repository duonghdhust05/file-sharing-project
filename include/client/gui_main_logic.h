#ifndef FSP_GUI_MAIN_LOGIC_H
#define FSP_GUI_MAIN_LOGIC_H

/*
 * ============================================================================
 * FSP Client Main Window 2-Pane & Log Sans-IO Logic (M4.4)
 * ============================================================================
 * Tách logic duyệt thư mục cục bộ (opendir/readdir/stat), xử lý đường dẫn,
 * định dạng hiển thị, nhật ký kiểu FileZilla và trạng thái bận/lỗi tiếng Việt
 * khỏi widget GTK 3 để kiểm thử headless 100% dưới ASan+UBSan và TSan.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "client/client_net.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GUI_PATH_MAX 512
#define GUI_NAME_MAX 256

typedef struct {
    char name[GUI_NAME_MAX];
    bool is_dir;
    uint64_t size;
} gui_local_entry_t;

typedef struct {
    bool nav_busy;
    bool op_busy;
    uint64_t list_req_id;
    uint64_t cd_req_id;
    uint64_t op_req_id;
    char local_cwd[GUI_PATH_MAX];
    char remote_cwd[GUI_PATH_MAX];
} gui_main_state_t;

typedef enum {
    GUI_MAIN_EV_NONE = 0,
    GUI_MAIN_EV_SESSION_EXPIRED,
    GUI_MAIN_EV_REMOTE_LIST_OK,
    GUI_MAIN_EV_REMOTE_CD_OK,
    GUI_MAIN_EV_OP_OK_REFRESH_REMOTE,
    GUI_MAIN_EV_OP_OK_REFRESH_LOCAL,
    GUI_MAIN_EV_ERROR
} gui_main_outcome_t;

/** Khởi tạo trạng thái màn hình chính (không bận, local_cwd & remote_cwd hợp lệ). */
void gui_main_state_init(gui_main_state_t *st, const char *local_cwd, const char *remote_cwd);

/**
 * Đánh dấu bắt đầu thao tác điều hướng Remote (LIST/CD) để khóa nút chống bấm lặp (NFR-F3).
 * @return true nếu chấp nhận, false nếu đang bận hoặc req_id == 0.
 */
bool gui_main_begin_nav(gui_main_state_t *st, client_cmd_type_t cmd_type, uint64_t req_id);

/**
 * Đánh dấu bắt đầu thao tác tệp/thư mục (MKDIR/RENAME/DELETE/UPLOAD/DOWNLOAD).
 * @return true nếu chấp nhận, false nếu đang bận hoặc req_id == 0.
 */
bool gui_main_begin_op(gui_main_state_t *st, uint64_t req_id);

/**
 * Xử lý sự kiện CLIENT_EV_RESULT từ client_net cho màn hình chính M4.4.
 * Tự mở khóa trạng thái bận tương ứng, phát hiện 401 hết phiên và định dạng thông điệp lỗi.
 */
gui_main_outcome_t gui_main_handle_event(gui_main_state_t *st, const client_net_event_t *ev,
                                         char *out_err, size_t out_err_size);

/**
 * Liệt kê thư mục cục bộ bằng opendir/readdir/stat (bỏ qua "." và "..").
 * Sắp xếp thư mục lên trước, sau đó theo thứ tự tên tăng dần không phân biệt hoa thường.
 * @return 0 nếu thành công, -1 nếu đường dẫn không hợp lệ hoặc không mở được thư mục.
 */
int gui_local_list_dir(const char *dir_path, gui_local_entry_t *out, size_t max_out,
                       size_t *out_count);

/** Lấy thư mục cha của path ("/a/b" -> "/a", "/a" -> "/", "/" -> "/"). */
void gui_path_parent(const char *path, char *out, size_t out_size);

/** Nối base và name thành đường dẫn chuẩn không dư dấu '/'. */
void gui_path_join(const char *base, const char *name, char *out, size_t out_size);

/** Lấy tên thành phần cuối của path ("/a/b.txt" -> "b.txt", "/" -> "/"). */
void gui_path_basename(const char *path, char *out, size_t out_size);

/** Định dạng kích thước hiển thị ("--" cho thư mục, "B", "KB", "MB", "GB"). */
void gui_format_size(bool is_dir, uint64_t size, char *out, size_t out_size);

/** Định dạng 9 bit quyền (0..0777) thành chuỗi 9 ký tự (VD "rwsr-sr-s"). */
void gui_format_perm_str(uint16_t perm_bits, char out[10]);

/** Chuyển fsp_sharing_level_t sang nhãn ngắn 3 ký tự ("PRV", "SHR", "PUB"). */
const char *gui_format_sharing_level(int level);

/** Định dạng thông báo lỗi tiếng Việt rõ nghĩa cho các lệnh màn hình chính (NFR-F2). */
void gui_main_format_error(client_cmd_type_t cmd_type, int status, const char *server_msg,
                           char *out_msg, size_t out_size);

/** Định dạng một dòng nhật ký lệnh kiểu FileZilla (NFR-F4). */
void gui_format_log_line(const client_net_event_t *ev, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* FSP_GUI_MAIN_LOGIC_H */
