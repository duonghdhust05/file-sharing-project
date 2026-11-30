#ifndef FSP_GUI_LOGIN_LOGIC_H
#define FSP_GUI_LOGIN_LOGIC_H

/*
 * ============================================================================
 * FSP Client Login & Register Sans-IO Logic (M4.3 - UC01, UC02, NFR-F1/F2/F3)
 * ============================================================================
 * Tách hoàn toàn logic kiểm tra đầu vào, chuyển trạng thái và định dạng lỗi
 * tiếng Việt khỏi widget GTK 3 để kiểm thử headless 100% dưới ASan/UBSan/TSan.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "client/client_net.h"
#include "client/fsp_i18n.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GUI_HOST_MAX 256
#define GUI_USER_MAX 64
#define GUI_PASS_MAX 128
#define GUI_MSG_MAX 256

typedef enum { GUI_AUTH_NONE = 0, GUI_AUTH_LOGIN = 1, GUI_AUTH_REGISTER = 2 } gui_auth_action_t;

typedef struct {
    bool busy;
    gui_auth_action_t pending_action;
    uint64_t pending_req_id;
    char host[GUI_HOST_MAX];
    uint16_t port;
    char username[GUI_USER_MAX];
    char password[GUI_PASS_MAX];
} gui_login_state_t;

typedef enum {
    GUI_LOGIN_OUTCOME_IGNORE = 0,
    GUI_LOGIN_OUTCOME_SEND_AUTH = 1,
    GUI_LOGIN_OUTCOME_LOGIN_OK = 2,
    GUI_LOGIN_OUTCOME_REGISTER_OK = 3,
    GUI_LOGIN_OUTCOME_ERROR = 4
} gui_login_outcome_t;

/** Khởi tạo trạng thái màn hình đăng nhập ở trạng thái rỗng, không bận. */
void gui_login_state_init(gui_login_state_t *st);

/**
 * Kiểm tra hợp lệ dữ liệu nhập từ màn hình đăng nhập/đăng ký (SRS §6.1, UC01/UC02).
 * Cắt khoảng trắng đầu/cuối ở host, port_str và username (không cắt password).
 * @return true nếu hợp lệ và ghi out_port; false nếu lỗi và ghi err_buf bằng tiếng Việt.
 */
bool gui_login_validate_input(gui_auth_action_t action, const char *host, const char *port_str,
                              const char *username, const char *password, uint16_t *out_port,
                              char *err_buf, size_t err_size);

bool gui_login_validate_input_lang(gui_auth_action_t action, const char *host, const char *port_str,
                                   const char *username, const char *password, uint16_t *out_port,
                                   char *err_buf, size_t err_size, fsp_lang_t lang);

/**
 * Bắt đầu phiên yêu cầu nối tiếp CONNECT -> LOGIN/REGISTER (NFR-F3).
 * Fail-closed nếu st == NULL, đang bận, tham số rỗng hoặc connect_req_id == 0.
 */
bool gui_login_begin_request(gui_login_state_t *st, gui_auth_action_t action, const char *host,
                             uint16_t port, const char *username, const char *password,
                             uint64_t connect_req_id);

/**
 * Cập nhật req_id của bước AUTH_LOGIN / AUTH_REGISTER sau khi CONNECT thành công.
 * Nếu auth_req_id == 0, mở khóa trạng thái bận để UI hồi phục an toàn.
 */
void gui_login_set_auth_req_id(gui_login_state_t *st, uint64_t auth_req_id);

/** Định dạng thông báo lỗi rõ nghĩa theo loại lệnh, mã trạng thái FSP và ngôn ngữ (NFR-F2). */
void gui_login_format_error(client_cmd_type_t cmd_type, int status, const char *server_msg,
                            char *out_msg, size_t out_size);

void gui_login_format_error_lang(client_cmd_type_t cmd_type, int status, const char *server_msg,
                                 char *out_msg, size_t out_size, fsp_lang_t lang);

/**
 * Xử lý sự kiện trả về từ client_net cho luồng Đăng nhập / Đăng ký.
 * Khi trả về GUI_LOGIN_OUTCOME_SEND_AUTH, điền sẵn out_next_cmd để UI gửi tiếp.
 */
gui_login_outcome_t gui_login_handle_event(gui_login_state_t *st, const client_net_event_t *ev,
                                           client_cmd_t *out_next_cmd, char *out_msg,
                                           size_t out_msg_size);

gui_login_outcome_t gui_login_handle_event_lang(gui_login_state_t *st, const client_net_event_t *ev,
                                                client_cmd_t *out_next_cmd, char *out_msg,
                                                size_t out_msg_size, fsp_lang_t lang);

#ifdef __cplusplus
}
#endif

#endif /* FSP_GUI_LOGIN_LOGIC_H */
