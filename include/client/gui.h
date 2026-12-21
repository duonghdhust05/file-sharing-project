#ifndef FSP_GUI_H
#define FSP_GUI_H

/*
 * ============================================================================
 * FSP Desktop Client GUI (GTK 3) - M4.3 -> M4.4
 * ============================================================================
 * Giao diện GTK 3 chạy trên main thread, giao tiếp bất đồng bộ với worker
 * client_net thông qua g_idle_add() (NFR-F1).
 */

#include <gtk/gtk.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "client/client_net.h"
#include "client/fsp_i18n.h"
#include "client/gui_login_logic.h"
#include "client/gui_main_logic.h"

typedef enum {
    GUI_STATUS_INFO = 0,
    GUI_STATUS_SUCCESS = 1,
    GUI_STATUS_ERROR = 2
} gui_status_kind_t;

typedef struct fsp_gui_app {
    client_net_t *net;
    atomic_bool closing;
    fsp_lang_t lang;
    bool syncing_lang_ui;

    /* Màn hình Đăng nhập / Đăng ký (M4.3 - SRS §6.1) */
    GtkWidget *login_window;
    GtkWidget *login_lbl_title;
    GtkWidget *login_lbl_host;
    GtkWidget *login_lbl_port;
    GtkWidget *login_lbl_user;
    GtkWidget *login_lbl_pass;
    GtkWidget *login_lbl_lang;
    GtkWidget *login_combo_lang;
    GtkWidget *entry_host;
    GtkWidget *entry_port;
    GtkWidget *entry_user;
    GtkWidget *entry_pass;
    GtkWidget *btn_login;
    GtkWidget *btn_register;
    GtkWidget *lbl_login_status;
    gui_login_state_t login_state;

    /* Màn hình chính 2 ngăn & vùng nhật ký (M4.4 - SRS §6.2) */
    GtkWidget *main_window;
    GtkWidget *lbl_conn_info;
    GtkWidget *main_lbl_lang;
    GtkWidget *main_combo_lang;
    GtkWidget *btn_search; /* Dành cho M4.6 */
    GtkWidget *btn_refresh;
    GtkWidget *btn_logout;
    GtkWidget *log_frame;
    GtkWidget *txt_log;

    /* Ngăn Local */
    GtkWidget *lbl_local;
    GtkWidget *entry_local_path;
    GtkWidget *btn_local_up;
    GtkWidget *tree_local;
    GtkTreeViewColumn *local_col_name;
    GtkTreeViewColumn *local_col_size;
    GtkListStore *store_local;
    GtkWidget *btn_upload;

    /* Ngăn Remote */
    GtkWidget *lbl_remote;
    GtkWidget *entry_remote_path;
    GtkWidget *btn_remote_up;
    GtkWidget *btn_remote_home;
    GtkWidget *btn_remote_group;
    GtkWidget *tree_remote;
    GtkTreeViewColumn *remote_col_name;
    GtkTreeViewColumn *remote_col_size;
    GtkTreeViewColumn *remote_col_perm;
    GtkTreeViewColumn *remote_col_level;
    GtkListStore *store_remote;
    GtkWidget *btn_download;
    GtkWidget *btn_mkdir;
    GtkWidget *btn_rename;
    GtkWidget *btn_copy;
    GtkWidget *btn_move;
    GtkWidget *btn_delete;
    GtkWidget *btn_perm; /* Dành cho M4.6 */

    /* Bảng Hàng đợi truyền tải (M4.5 - NFR-F4) */
    GtkWidget *queue_frame;
    GtkWidget *tree_queue;
    GtkTreeViewColumn *queue_col_dir;
    GtkTreeViewColumn *queue_col_name;
    GtkTreeViewColumn *queue_col_progress;
    GtkTreeViewColumn *queue_col_status;
    GtkListStore *store_queue;
    gui_transfer_queue_t transfer_queue;

    /* Hộp thoại Phân quyền (M4.6 - UC13 - kiểu Google Drive) */
    GtkWidget *perm_dialog;
    GtkWidget *perm_lbl_path;
    GtkWidget *perm_lbl_level_desc;
    GtkWidget *perm_chk_readonly;
    GtkWidget *perm_rb_private;
    GtkWidget *perm_rb_shared;
    GtkWidget *perm_rb_public;
    GtkWidget *perm_chk_recursive;
    GtkWidget *perm_btn_save;
    GtkWidget *perm_share_box;
    GtkWidget *perm_share_tree;
    GtkListStore *perm_share_store;
    GtkWidget *perm_entry_user;
    GtkWidget *perm_combo_role;
    GtkWidget *perm_btn_add;
    GtkWidget *perm_btn_remove;
    char perm_pending_user[64];
    uint8_t perm_pending_mask;
    bool perm_target_is_dir;
    bool perm_can_edit_owner;
    bool perm_can_share;
    bool perm_orig_ow_s;
    fsp_sharing_level_t perm_initial_level;
    char perm_target_path[GUI_PATH_MAX];
    uint64_t perm_get_req_id;
    uint64_t perm_set_req_id;

    /* Hộp thoại Tìm kiếm (M4.6 - UC12) */
    GtkWidget *search_dialog;
    GtkWidget *search_entry_kw;
    GtkWidget *search_entry_ext;
    GtkWidget *search_btn_find;
    GtkWidget *search_btn_download;
    GtkWidget *search_tree;
    GtkListStore *search_store;
    uint64_t search_req_id;

    /* Hộp thoại Cây thư mục Đích (Copy / Move kiểu Google Drive / WinRAR) */
    GtkWidget *picker_dialog;
    GtkWidget *picker_tree;
    GtkTreeStore *picker_store;
    GtkWidget *picker_lbl_dest;
    GtkWidget *picker_entry_name;
    GtkWidget *picker_btn_mkdir;
    GtkWidget *picker_btn_ok;
    bool picker_is_move;
    bool picker_src_is_dir;
    bool picker_pending_same_path;
    char picker_src_path[GUI_PATH_MAX];
    char picker_src_name[GUI_NAME_MAX];
    char picker_dest_dir[GUI_PATH_MAX];
    char picker_pending_dest[GUI_PATH_MAX];
    char picker_list_path[GUI_PATH_MAX];
    char picker_list_tree_path[128];
    char picker_mkdir_parent_tree_path[128];
    char picker_mkdir_parent_dir[GUI_PATH_MAX];
    uint64_t picker_list_req_id;
    uint64_t picker_mkdir_req_id;
    uint64_t picker_op_req_id;

    gui_main_state_t main_state;
    uint64_t logout_req_id;

    char connected_host[GUI_HOST_MAX];
    uint16_t connected_port;
    char current_user[GUI_USER_MAX];
    uint32_t current_user_id;
} fsp_gui_app_t;

/** Khởi tạo cửa sổ Đăng nhập / Đăng ký (M4.3). */
void gui_login_create(fsp_gui_app_t *app);

/** Hiển thị lại màn hình Đăng nhập với thông điệp tùy chọn (VD sau khi đăng xuất). */
void gui_login_show(fsp_gui_app_t *app, const char *status_msg, gui_status_kind_t kind);

/** Khóa hoặc mở lại các ô nhập và nút bấm trên màn hình Đăng nhập (NFR-F3). */
void gui_login_set_busy(fsp_gui_app_t *app, bool busy);

/** Hiển thị thông báo trạng thái / lỗi tiếng Việt có màu sắc trên màn hình Đăng nhập (NFR-F2). */
void gui_login_set_status(fsp_gui_app_t *app, const char *msg, gui_status_kind_t kind);

/** Xử lý sự kiện mạng từ worker trên main thread GTK cho màn hình Đăng nhập. */
void gui_login_on_net_event(fsp_gui_app_t *app, const client_net_event_t *ev);

/** Khởi tạo cửa sổ chính 2 ngăn sau đăng nhập (M4.4). */
void gui_main_create(fsp_gui_app_t *app);

/** Cập nhật thông tin phiên, nạp Local/Remote và hiển thị cửa sổ chính khi đăng nhập thành công. */
void gui_main_show_session(fsp_gui_app_t *app, uint32_t user_id, const char *username,
                           const char *host, uint16_t port, const char *cwd,
                           const char *group_workspace);

/** Xử lý sự kiện mạng từ worker trên main thread GTK cho cửa sổ chính. */
void gui_main_on_net_event(fsp_gui_app_t *app, const client_net_event_t *ev);

/** Yêu cầu làm mới danh sách thư mục Remote hiện tại. */
void gui_main_request_remote_list(fsp_gui_app_t *app);

/** Bắt đầu tải một tệp hoặc thư mục từ Remote về local_cwd và đưa vào hàng đợi truyền tải. */
void gui_main_start_download(fsp_gui_app_t *app, const char *remote_path, bool is_dir);

/* ---- Hộp thoại Phân quyền & Tìm kiếm (M4.6) ---- */
void gui_dialog_show_error(GtkWindow *parent, const char *title, const char *msg);
void gui_dialog_perm_open(fsp_gui_app_t *app, const char *remote_path, const fsp_perm_info_t *info);
void gui_dialog_perm_on_result(fsp_gui_app_t *app, const client_net_event_t *ev);
void gui_dialog_search_open(fsp_gui_app_t *app);
void gui_dialog_search_on_result(fsp_gui_app_t *app, const client_net_event_t *ev);
void gui_dialog_picker_open(fsp_gui_app_t *app, bool is_move, const char *src_path,
                            const char *src_name, bool src_is_dir);
void gui_dialog_picker_on_list_result(fsp_gui_app_t *app, const client_net_event_t *ev);
void gui_dialog_picker_on_mkdir_result(fsp_gui_app_t *app, const client_net_event_t *ev);
void gui_dialog_picker_on_op_result(fsp_gui_app_t *app, const client_net_event_t *ev);
void gui_dialogs_close_all(fsp_gui_app_t *app);

/** Áp dụng ngôn ngữ hiển thị (FSP_LANG_EN hoặc FSP_LANG_VI) cho toàn bộ cửa sổ GTK 3. */
void gui_apply_language(fsp_gui_app_t *app, fsp_lang_t lang);

#endif /* FSP_GUI_H */
