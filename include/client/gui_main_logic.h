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
#include "client/fsp_i18n.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GUI_PATH_MAX 512
#define GUI_NAME_MAX 256
#define GUI_QUEUE_MAX 64

typedef struct {
    uint64_t req_id;
    bool active;
    bool is_upload;
    bool is_dir;
    bool done;
    bool failed;
    int percent;
    size_t bytes_done;
    size_t bytes_total;
    int result_status;
    size_t skipped;
    char raw_error[128];
    char name[GUI_NAME_MAX];
    char status_text[128];
} gui_transfer_item_t;

typedef struct {
    gui_transfer_item_t items[GUI_QUEUE_MAX];
    size_t count;
} gui_transfer_queue_t;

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
    char remote_home[GUI_PATH_MAX];
    char remote_group[GUI_PATH_MAX];
} gui_main_state_t;

typedef enum {
    GUI_MAIN_EV_NONE = 0,
    GUI_MAIN_EV_SESSION_EXPIRED,
    GUI_MAIN_EV_REMOTE_LIST_OK,
    GUI_MAIN_EV_REMOTE_CD_OK,
    GUI_MAIN_EV_OP_OK_REFRESH_REMOTE,
    GUI_MAIN_EV_OP_OK_REFRESH_LOCAL,
    GUI_MAIN_EV_ERROR,
    GUI_MAIN_EV_RECONNECTING,
    GUI_MAIN_EV_RECONNECTED,
    GUI_MAIN_EV_CONN_LOST
} gui_main_outcome_t;

/** Khởi tạo trạng thái màn hình chính (không bận, local_cwd & remote_cwd hợp lệ). */
void gui_main_state_init(gui_main_state_t *st, const char *local_cwd, const char *remote_cwd);

/** Lưu đường dẫn thư mục cá nhân (Home) và không gian nhóm (Group Workspace, rỗng nếu không có). */
void gui_main_state_set_workspaces(gui_main_state_t *st, const char *home_dir,
                                   const char *group_dir);

/** Kiểm tra tài khoản hiện tại có không gian làm việc chung của nhóm hay không. */
bool gui_main_has_group_workspace(const gui_main_state_t *st);

/**
 * Xóa toàn bộ yêu cầu đang chờ (nav_busy/op_busy và list/cd/op req_id) khi đăng xuất hoặc
 * hết phiên để chặn phản hồi cũ bật hộp thoại lỗi trên cửa sổ đã ẩn (UC03, NFR-F3).
 */
void gui_main_state_reset_pending(gui_main_state_t *st);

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

gui_main_outcome_t gui_main_handle_event_lang(gui_main_state_t *st, const client_net_event_t *ev,
                                              char *out_err, size_t out_err_size, fsp_lang_t lang);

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

/** Kiểm tra candidate có trùng hoặc nằm bên trong cây thư mục parent hay không. */
bool gui_path_is_same_or_descendant(const char *parent, const char *candidate);

typedef enum {
    GUI_PICKER_OK = 0,
    GUI_PICKER_ERR_INVALID_NAME = 1,
    GUI_PICKER_ERR_SELF_SUBTREE = 2,
    GUI_PICKER_ERR_SAME_LOCATION = 3
} gui_picker_check_t;

/**
 * Kiểm tra đường dẫn đích hợp lệ trong hộp thoại Folder Picker (Copy / Move).
 * Ghép dest_dir + dest_name vào out_full_dest; đặt *out_same_path = true nếu src == dst.
 */
gui_picker_check_t gui_picker_validate_dest(const char *src_path, bool src_is_dir,
                                            const char *dest_dir, const char *dest_name,
                                            bool is_move, char *out_full_dest, size_t out_size,
                                            bool *out_same_path);

/** Định dạng kích thước hiển thị ("--" cho thư mục, "B", "KB", "MB", "GB"). */
void gui_format_size(bool is_dir, uint64_t size, char *out, size_t out_size);

/** Định dạng 9 bit quyền (0..0777) thành chuỗi 9 ký tự (VD "rwsr-sr-s"). */
void gui_format_perm_str(uint16_t perm_bits, char out[10]);

/** Chuyển fsp_sharing_level_t sang nhãn ngắn 3 ký tự ("PRV", "SHR", "PUB"). */
const char *gui_format_sharing_level(int level);

/** Định dạng thông báo lỗi rõ nghĩa cho các lệnh màn hình chính theo ngôn ngữ (NFR-F2). */
void gui_main_format_error(client_cmd_type_t cmd_type, int status, const char *server_msg,
                           char *out_msg, size_t out_size);

void gui_main_format_error_lang(client_cmd_type_t cmd_type, int status, const char *server_msg,
                                char *out_msg, size_t out_size, fsp_lang_t lang);

/** Định dạng một dòng nhật ký lệnh kiểu FileZilla (NFR-F4). */
void gui_format_log_line(const client_net_event_t *ev, char *out, size_t out_size);

void gui_format_log_line_lang(const client_net_event_t *ev, char *out, size_t out_size,
                              fsp_lang_t lang);

/** Khởi tạo hàng đợi truyền tải rỗng (M4.5 - NFR-F4). */
void gui_transfer_queue_init(gui_transfer_queue_t *q);

/**
 * Thêm một mục truyền tải mới vào hàng đợi (nếu đầy GUI_QUEUE_MAX sẽ đẩy mục cũ nhất đã xong).
 * @return Chỉ số phần tử vừa thêm, hoặc -1 nếu tham số lỗi hoặc cả hàng đợi đều đang chạy.
 */
int gui_transfer_queue_add(gui_transfer_queue_t *q, uint64_t req_id, bool is_upload, bool is_dir,
                           const char *name);

int gui_transfer_queue_add_lang(gui_transfer_queue_t *q, uint64_t req_id, bool is_upload,
                                bool is_dir, const char *name, fsp_lang_t lang);

/** Cập nhật % tiến trình cho req_id; trả về chỉ số phần tử hoặc -1 nếu không tìm thấy. */
int gui_transfer_queue_on_progress(gui_transfer_queue_t *q, uint64_t req_id, int percent,
                                   size_t bytes_done, size_t bytes_total);

int gui_transfer_queue_on_progress_lang(gui_transfer_queue_t *q, uint64_t req_id, int percent,
                                        size_t bytes_done, size_t bytes_total, fsp_lang_t lang);

/** Cập nhật kết quả hoàn thành/lỗi cho req_id; trả về chỉ số phần tử hoặc -1 nếu không tìm thấy. */
int gui_transfer_queue_on_result(gui_transfer_queue_t *q, uint64_t req_id, int status,
                                 const char *server_msg, size_t skipped);

int gui_transfer_queue_on_result_lang(gui_transfer_queue_t *q, uint64_t req_id, int status,
                                      const char *server_msg, size_t skipped, fsp_lang_t lang);

/** Cập nhật lại status_text toàn bộ mục trong hàng đợi khi đổi ngôn ngữ EN/VI. */
void gui_transfer_queue_retranslate(gui_transfer_queue_t *q, fsp_lang_t lang);

/** Đóng gói 9 cờ r/w/s của Owner/Group/Others thành perm_bits (0..0777) (M4.6 - UC13). */
uint16_t gui_perm_bits_from_flags(bool ow_r, bool ow_w, bool ow_s, bool gr_r, bool gr_w, bool gr_s,
                                  bool ot_r, bool ot_w, bool ot_s);

/** Giải mã perm_bits thành 9 cờ r/w/s của Owner/Group/Others (cho phép con trỏ NULL). */
void gui_perm_flags_from_bits(uint16_t perm_bits, bool *ow_r, bool *ow_w, bool *ow_s, bool *gr_r,
                              bool *gr_w, bool *gr_s, bool *ot_r, bool *ot_w, bool *ot_s);

/** Định dạng perm_bits (đã lọc mask 0777) thành chuỗi bát phân 4 ký tự (VD "0644"). */
void gui_perm_format_octal(uint16_t perm_bits, char out[8]);

/** Chuyển fsp_sharing_level_t sang chuỗi giao thức ("PRIVATE", "SHARED", "PUBLIC"). */
const char *gui_perm_level_to_str(int level);

/**
 * Chuẩn hóa đầu vào tìm kiếm (cắt khoảng trắng, thêm tiền tố '.' cho ext nếu thiếu) (M4.6 - UC12).
 * @return true nếu có ít nhất keyword hoặc ext hợp lệ; false nếu cả 2 rỗng.
 */
bool gui_search_normalize_input(const char *raw_kw, const char *raw_ext, char *out_kw,
                                size_t out_kw_size, char *out_ext, size_t out_ext_size);

#ifdef __cplusplus
}
#endif

#endif /* FSP_GUI_MAIN_LOGIC_H */
