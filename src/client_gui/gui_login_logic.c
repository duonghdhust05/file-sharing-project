#include "client/gui_login_logic.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static void set_str_safe(char *dst, size_t dst_size, const char *src) {
    if (!dst || dst_size == 0)
        return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dst_size, "%s", src);
}

static bool trim_copy(const char *src, char *dst, size_t dst_size) {
    if (!dst || dst_size == 0)
        return false;
    dst[0] = '\0';
    if (!src)
        return false;

    const char *start = src;
    while (*start && isspace((unsigned char)*start)) {
        ++start;
    }
    size_t len = strlen(start);
    while (len > 0 && isspace((unsigned char)start[len - 1])) {
        --len;
    }
    if (len >= dst_size)
        return false;
    if (len > 0)
        memcpy(dst, start, len);
    dst[len] = '\0';
    return true;
}

static bool is_valid_reg_username(const char *u, size_t len) {
    if (len < 3 || len > 32)
        return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)u[i];
        if (!isalnum(c) && c != '_')
            return false;
    }
    return true;
}

void gui_login_state_init(gui_login_state_t *st) {
    if (!st)
        return;
    memset(st, 0, sizeof(*st));
}

static void clear_pending(gui_login_state_t *st) {
    st->busy = false;
    st->pending_action = GUI_AUTH_NONE;
    st->pending_req_id = 0;
    memset(st->password, 0, sizeof(st->password));
}

bool gui_login_validate_input(gui_auth_action_t action, const char *host, const char *port_str,
                              const char *username, const char *password, uint16_t *out_port,
                              char *err_buf, size_t err_size) {
    if (err_buf && err_size > 0)
        err_buf[0] = '\0';
    if (out_port)
        *out_port = 0;

    if (action != GUI_AUTH_LOGIN && action != GUI_AUTH_REGISTER) {
        set_str_safe(err_buf, err_size, "Hành động xác thực không hợp lệ.");
        return false;
    }

    char host_trim[GUI_HOST_MAX];
    if (!trim_copy(host, host_trim, sizeof(host_trim)) || host_trim[0] == '\0') {
        set_str_safe(err_buf, err_size, "Vui lòng nhập địa chỉ máy chủ (IP hoặc tên miền).");
        return false;
    }
    for (size_t i = 0; host_trim[i] != '\0'; ++i) {
        if (isspace((unsigned char)host_trim[i])) {
            set_str_safe(err_buf, err_size, "Địa chỉ máy chủ không được chứa khoảng trắng.");
            return false;
        }
    }

    char port_trim[32];
    if (!trim_copy(port_str, port_trim, sizeof(port_trim)) || port_trim[0] == '\0') {
        set_str_safe(err_buf, err_size, "Vui lòng nhập số cổng (1 - 65535).");
        return false;
    }
    unsigned long port_val = 0;
    for (size_t i = 0; port_trim[i] != '\0'; ++i) {
        if (!isdigit((unsigned char)port_trim[i])) {
            set_str_safe(err_buf, err_size, "Cổng kết nối phải là số nguyên từ 1 đến 65535.");
            return false;
        }
        port_val = port_val * 10u + (unsigned long)(port_trim[i] - '0');
        if (port_val > 65535u) {
            set_str_safe(err_buf, err_size, "Cổng kết nối phải nằm trong khoảng 1 đến 65535.");
            return false;
        }
    }
    if (port_val == 0) {
        set_str_safe(err_buf, err_size, "Cổng kết nối phải nằm trong khoảng 1 đến 65535.");
        return false;
    }

    char user_trim[GUI_USER_MAX];
    if (!trim_copy(username, user_trim, sizeof(user_trim)) || user_trim[0] == '\0') {
        set_str_safe(err_buf, err_size, "Vui lòng nhập tên đăng nhập.");
        return false;
    }
    size_t ulen = strlen(user_trim);
    if (action == GUI_AUTH_REGISTER && !is_valid_reg_username(user_trim, ulen)) {
        set_str_safe(err_buf, err_size,
                     "Tên đăng ký phải dài 3-32 ký tự và chỉ gồm chữ cái, số hoặc '_'.");
        return false;
    }

    if (!password || password[0] == '\0') {
        set_str_safe(err_buf, err_size, "Vui lòng nhập mật khẩu.");
        return false;
    }
    size_t plen = strlen(password);
    if (action == GUI_AUTH_REGISTER) {
        if (plen < 6 || plen >= GUI_PASS_MAX) {
            set_str_safe(err_buf, err_size, "Mật khẩu đăng ký phải dài từ 6 đến 127 ký tự.");
            return false;
        }
    } else if (plen >= GUI_PASS_MAX) {
        set_str_safe(err_buf, err_size, "Mật khẩu vượt quá độ dài tối đa cho phép.");
        return false;
    }

    if (out_port)
        *out_port = (uint16_t)port_val;
    return true;
}

bool gui_login_begin_request(gui_login_state_t *st, gui_auth_action_t action, const char *host,
                             uint16_t port, const char *username, const char *password,
                             uint64_t connect_req_id) {
    if (!st || st->busy || connect_req_id == 0 || port == 0)
        return false;
    if (action != GUI_AUTH_LOGIN && action != GUI_AUTH_REGISTER)
        return false;

    char host_trim[GUI_HOST_MAX];
    char user_trim[GUI_USER_MAX];
    if (!trim_copy(host, host_trim, sizeof(host_trim)) || host_trim[0] == '\0')
        return false;
    if (!trim_copy(username, user_trim, sizeof(user_trim)) || user_trim[0] == '\0')
        return false;
    if (!password || password[0] == '\0' || strlen(password) >= GUI_PASS_MAX)
        return false;

    st->busy = true;
    st->pending_action = action;
    st->pending_req_id = connect_req_id;
    st->port = port;
    set_str_safe(st->host, sizeof(st->host), host_trim);
    set_str_safe(st->username, sizeof(st->username), user_trim);
    set_str_safe(st->password, sizeof(st->password), password);
    return true;
}

void gui_login_set_auth_req_id(gui_login_state_t *st, uint64_t auth_req_id) {
    if (!st)
        return;
    if (auth_req_id == 0) {
        clear_pending(st);
        return;
    }
    st->pending_req_id = auth_req_id;
}

void gui_login_format_error(client_cmd_type_t cmd_type, int status, const char *server_msg,
                            char *out_msg, size_t out_size) {
    if (!out_msg || out_size == 0)
        return;

    if (cmd_type == CMD_CONNECT) {
        set_str_safe(out_msg, out_size,
                     "Không thể kết nối tới máy chủ. Vui lòng kiểm tra địa chỉ IP, cổng và "
                     "trạng thái server.");
        return;
    }

    if (cmd_type == CMD_LOGIN) {
        if (status == (int)FSP_STATUS_UNAUTHORIZED) {
            if (server_msg &&
                (strstr(server_msg, "tam khoa") != NULL || strstr(server_msg, "khoa") != NULL)) {
                set_str_safe(out_msg, out_size,
                             "Tài khoản bị tạm khóa 5 phút do đăng nhập sai quá 5 lần.");
            } else {
                set_str_safe(out_msg, out_size, "Sai tên đăng nhập hoặc mật khẩu.");
            }
            return;
        }
        if (status == (int)FSP_STATUS_BAD_REQUEST) {
            set_str_safe(out_msg, out_size, "Thiếu hoặc sai định dạng tên đăng nhập / mật khẩu.");
            return;
        }
        if (status < 0) {
            set_str_safe(out_msg, out_size, "Mất kết nối tới máy chủ khi đang đăng nhập.");
            return;
        }
    }

    if (cmd_type == CMD_REGISTER) {
        if (status == (int)FSP_STATUS_CONFLICT) {
            set_str_safe(out_msg, out_size, "Tên đăng nhập đã tồn tại. Vui lòng chọn tên khác.");
            return;
        }
        if (status == (int)FSP_STATUS_BAD_REQUEST) {
            set_str_safe(out_msg, out_size,
                         "Thông tin đăng ký không hợp lệ (tên 3-32 ký tự chữ/số/_, mật khẩu "
                         "6-127 ký tự).");
            return;
        }
        if (status == (int)FSP_STATUS_INTERNAL_SERVER_ERROR) {
            set_str_safe(out_msg, out_size, "Lỗi máy chủ khi tạo tài khoản mới.");
            return;
        }
        if (status < 0) {
            set_str_safe(out_msg, out_size, "Mất kết nối tới máy chủ khi đang đăng ký.");
            return;
        }
    }

    switch (status) {
        case FSP_STATUS_BAD_REQUEST:
            set_str_safe(out_msg, out_size, "Yêu cầu không hợp lệ (400).");
            break;
        case FSP_STATUS_UNAUTHORIZED:
            set_str_safe(out_msg, out_size, "Chưa xác thực hoặc phiên đã hết hạn (401).");
            break;
        case FSP_STATUS_FORBIDDEN:
            set_str_safe(out_msg, out_size, "Không có quyền thực hiện thao tác (403).");
            break;
        case FSP_STATUS_NOT_FOUND:
            set_str_safe(out_msg, out_size, "Không tìm thấy tài nguyên yêu cầu (404).");
            break;
        case FSP_STATUS_CONFLICT:
            set_str_safe(out_msg, out_size, "Dữ liệu bị xung đột hoặc đã tồn tại (409).");
            break;
        case FSP_STATUS_PAYLOAD_TOO_LARGE:
            set_str_safe(out_msg, out_size, "Dữ liệu vượt quá kích thước cho phép (413).");
            break;
        case FSP_STATUS_INTERNAL_SERVER_ERROR:
            set_str_safe(out_msg, out_size, "Lỗi nội bộ máy chủ (500).");
            break;
        default:
            if (status < 0) {
                set_str_safe(out_msg, out_size, "Lỗi kết nối mạng tới máy chủ.");
            } else {
                snprintf(out_msg, out_size, "Thao tác thất bại (mã lỗi %d).", status);
            }
            break;
    }
}

gui_login_outcome_t gui_login_handle_event(gui_login_state_t *st, const client_net_event_t *ev,
                                           client_cmd_t *out_next_cmd, char *out_msg,
                                           size_t out_msg_size) {
    if (out_msg && out_msg_size > 0)
        out_msg[0] = '\0';
    if (!st || !ev || ev->ev_type != CLIENT_EV_RESULT)
        return GUI_LOGIN_OUTCOME_IGNORE;
    if (!st->busy || ev->req_id != st->pending_req_id)
        return GUI_LOGIN_OUTCOME_IGNORE;

    if (ev->cmd_type == CMD_CONNECT) {
        if (ev->status != 0) {
            gui_login_format_error(CMD_CONNECT, ev->status, ev->message, out_msg, out_msg_size);
            clear_pending(st);
            return GUI_LOGIN_OUTCOME_ERROR;
        }
        if (out_next_cmd) {
            memset(out_next_cmd, 0, sizeof(*out_next_cmd));
            out_next_cmd->type =
                (st->pending_action == GUI_AUTH_REGISTER) ? CMD_REGISTER : CMD_LOGIN;
            snprintf(out_next_cmd->arg1, sizeof(out_next_cmd->arg1), "%s", st->username);
            snprintf(out_next_cmd->arg2, sizeof(out_next_cmd->arg2), "%s", st->password);
        }
        if (st->pending_action == GUI_AUTH_REGISTER) {
            set_str_safe(out_msg, out_msg_size, "Đang gửi yêu cầu đăng ký...");
        } else {
            set_str_safe(out_msg, out_msg_size, "Đang xác thực đăng nhập...");
        }
        return GUI_LOGIN_OUTCOME_SEND_AUTH;
    }

    if (ev->cmd_type == CMD_LOGIN) {
        clear_pending(st);
        if (ev->status == (int)FSP_STATUS_OK) {
            set_str_safe(out_msg, out_msg_size, "Đăng nhập thành công.");
            return GUI_LOGIN_OUTCOME_LOGIN_OK;
        }
        gui_login_format_error(CMD_LOGIN, ev->status, ev->message, out_msg, out_msg_size);
        return GUI_LOGIN_OUTCOME_ERROR;
    }

    if (ev->cmd_type == CMD_REGISTER) {
        clear_pending(st);
        if (ev->status == (int)FSP_STATUS_OK || ev->status == (int)FSP_STATUS_CREATED) {
            set_str_safe(out_msg, out_msg_size,
                         "Đăng ký thành công! Bạn có thể bấm «Đăng nhập» ngay bây giờ.");
            return GUI_LOGIN_OUTCOME_REGISTER_OK;
        }
        gui_login_format_error(CMD_REGISTER, ev->status, ev->message, out_msg, out_msg_size);
        return GUI_LOGIN_OUTCOME_ERROR;
    }

    return GUI_LOGIN_OUTCOME_IGNORE;
}
