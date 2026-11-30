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
#include <stdbool.h>
#include <stdint.h>

#include "client/client_net.h"
#include "client/gui_login_logic.h"
#include "client/gui_main_logic.h"

typedef enum {
    GUI_STATUS_INFO = 0,
    GUI_STATUS_SUCCESS = 1,
    GUI_STATUS_ERROR = 2
} gui_status_kind_t;

typedef struct fsp_gui_app {
    client_net_t *net;
    bool closing;

    /* Màn hình Đăng nhập / Đăng ký (M4.3 - SRS §6.1) */
    GtkWidget *login_window;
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
    GtkWidget *btn_search; /* Dành cho M4.6 */
    GtkWidget *btn_refresh;
    GtkWidget *btn_logout;
    GtkWidget *txt_log;

    /* Ngăn Local */
    GtkWidget *entry_local_path;
    GtkWidget *btn_local_up;
    GtkWidget *tree_local;
    GtkListStore *store_local;
    GtkWidget *btn_upload;

    /* Ngăn Remote */
    GtkWidget *entry_remote_path;
    GtkWidget *btn_remote_up;
    GtkWidget *tree_remote;
    GtkListStore *store_remote;
    GtkWidget *btn_download;
    GtkWidget *btn_mkdir;
    GtkWidget *btn_rename;
    GtkWidget *btn_delete;
    GtkWidget *btn_perm; /* Dành cho M4.6 */

    gui_main_state_t main_state;
    uint64_t logout_req_id;

    char connected_host[GUI_HOST_MAX];
    uint16_t connected_port;
    char current_user[GUI_USER_MAX];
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
void gui_main_show_session(fsp_gui_app_t *app, const char *username, const char *host,
                           uint16_t port, const char *cwd);

/** Xử lý sự kiện mạng từ worker trên main thread GTK cho cửa sổ chính. */
void gui_main_on_net_event(fsp_gui_app_t *app, const client_net_event_t *ev);

#endif /* FSP_GUI_H */
