#ifndef FSP_GUI_H
#define FSP_GUI_H

/*
 * ============================================================================
 * FSP Desktop Client GUI (GTK 3) - M4.3+
 * ============================================================================
 * Giao diện GTK 3 chạy trên main thread, giao tiếp bất đồng bộ với worker
 * client_net thông qua g_idle_add() (NFR-F1).
 */

#include <gtk/gtk.h>
#include <stdbool.h>
#include <stdint.h>

#include "client/client_net.h"
#include "client/gui_login_logic.h"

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

    /* Màn hình chính (khung tối thiểu cho M4.3, mở rộng 2 ngăn ở M4.4) */
    GtkWidget *main_window;
    GtkWidget *lbl_conn_info;
    GtkWidget *btn_logout;
    uint64_t logout_req_id;

    char connected_host[GUI_HOST_MAX];
    uint16_t connected_port;
    char current_user[GUI_USER_MAX];
    char remote_cwd[512];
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

/** Khởi tạo cửa sổ chính sau đăng nhập (khung chờ M4.4). */
void gui_main_create(fsp_gui_app_t *app);

/** Cập nhật thông tin phiên và hiển thị cửa sổ chính khi đăng nhập thành công. */
void gui_main_show_session(fsp_gui_app_t *app, const char *username, const char *host,
                           uint16_t port, const char *cwd);

/** Xử lý sự kiện mạng từ worker trên main thread GTK cho cửa sổ chính. */
void gui_main_on_net_event(fsp_gui_app_t *app, const client_net_event_t *ev);

#endif /* FSP_GUI_H */
