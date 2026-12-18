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

static void secure_zero(void *ptr, size_t len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len--) {
        *p++ = 0u;
    }
}

static void clear_pending(gui_login_state_t *st) {
    st->busy = false;
    st->pending_action = GUI_AUTH_NONE;
    st->pending_req_id = 0;
    secure_zero(st->password, sizeof(st->password));
}

bool gui_login_validate_input_lang(gui_auth_action_t action, const char *host, const char *port_str,
                                   const char *username, const char *password, uint16_t *out_port,
                                   char *err_buf, size_t err_size, fsp_lang_t lang) {
    if (err_buf && err_size > 0)
        err_buf[0] = '\0';
    if (out_port)
        *out_port = 0;

    if (action != GUI_AUTH_LOGIN && action != GUI_AUTH_REGISTER) {
        set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_INVALID_ACTION));
        return false;
    }

    char host_trim[GUI_HOST_MAX];
    if (!trim_copy(host, host_trim, sizeof(host_trim)) || host_trim[0] == '\0') {
        set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_EMPTY_HOST));
        return false;
    }
    for (size_t i = 0; host_trim[i] != '\0'; ++i) {
        if (isspace((unsigned char)host_trim[i])) {
            set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_SPACE_HOST));
            return false;
        }
    }

    char port_trim[32];
    if (!trim_copy(port_str, port_trim, sizeof(port_trim)) || port_trim[0] == '\0') {
        set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_EMPTY_PORT));
        return false;
    }
    unsigned long port_val = 0;
    for (size_t i = 0; port_trim[i] != '\0'; ++i) {
        if (!isdigit((unsigned char)port_trim[i])) {
            set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_BAD_PORT));
            return false;
        }
        port_val = port_val * 10u + (unsigned long)(port_trim[i] - '0');
        if (port_val > 65535u) {
            set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_BAD_PORT));
            return false;
        }
    }
    if (port_val == 0) {
        set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_BAD_PORT));
        return false;
    }

    char user_trim[GUI_USER_MAX];
    if (!trim_copy(username, user_trim, sizeof(user_trim)) || user_trim[0] == '\0') {
        set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_EMPTY_USER));
        return false;
    }
    size_t ulen = strlen(user_trim);
    if (action == GUI_AUTH_REGISTER && !is_valid_reg_username(user_trim, ulen)) {
        set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_BAD_REG_USER));
        return false;
    }

    if (!password || password[0] == '\0') {
        set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_EMPTY_PASS));
        return false;
    }
    size_t plen = strlen(password);
    if (action == GUI_AUTH_REGISTER) {
        if (plen < 6 || plen >= GUI_PASS_MAX) {
            set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_BAD_REG_PASS));
            return false;
        }
    } else if (plen >= GUI_PASS_MAX) {
        set_str_safe(err_buf, err_size, fsp_i18n_tr(lang, FSP_MSG_VAL_LONG_PASS));
        return false;
    }

    if (out_port)
        *out_port = (uint16_t)port_val;
    return true;
}

bool gui_login_validate_input(gui_auth_action_t action, const char *host, const char *port_str,
                              const char *username, const char *password, uint16_t *out_port,
                              char *err_buf, size_t err_size) {
    return gui_login_validate_input_lang(action, host, port_str, username, password, out_port,
                                         err_buf, err_size, FSP_LANG_VI);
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

void gui_login_format_error_lang(client_cmd_type_t cmd_type, int status, const char *server_msg,
                                 char *out_msg, size_t out_size, fsp_lang_t lang) {
    if (!out_msg || out_size == 0)
        return;

    fsp_err_ctx_t ctx = FSP_ERR_CTX_GENERAL;
    if (cmd_type == CMD_CONNECT)
        ctx = FSP_ERR_CTX_CONNECT;
    else if (cmd_type == CMD_LOGIN)
        ctx = FSP_ERR_CTX_LOGIN;
    else if (cmd_type == CMD_REGISTER)
        ctx = FSP_ERR_CTX_REGISTER;

    fsp_i18n_format_error(lang, ctx, status, server_msg, out_msg, out_size);
}

void gui_login_format_error(client_cmd_type_t cmd_type, int status, const char *server_msg,
                            char *out_msg, size_t out_size) {
    gui_login_format_error_lang(cmd_type, status, server_msg, out_msg, out_size, FSP_LANG_VI);
}

gui_login_outcome_t gui_login_handle_event_lang(gui_login_state_t *st, const client_net_event_t *ev,
                                                client_cmd_t *out_next_cmd, char *out_msg,
                                                size_t out_msg_size, fsp_lang_t lang) {
    if (out_msg && out_msg_size > 0)
        out_msg[0] = '\0';
    if (!st || !ev || ev->ev_type != CLIENT_EV_RESULT)
        return GUI_LOGIN_OUTCOME_IGNORE;
    if (!st->busy || ev->req_id != st->pending_req_id)
        return GUI_LOGIN_OUTCOME_IGNORE;

    if (ev->cmd_type == CMD_CONNECT) {
        if (ev->status != 0) {
            gui_login_format_error_lang(CMD_CONNECT, ev->status, ev->message, out_msg, out_msg_size,
                                        lang);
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
            set_str_safe(out_msg, out_msg_size, fsp_i18n_tr(lang, FSP_MSG_SENDING_REGISTER));
        } else {
            set_str_safe(out_msg, out_msg_size, fsp_i18n_tr(lang, FSP_MSG_AUTHENTICATING));
        }
        return GUI_LOGIN_OUTCOME_SEND_AUTH;
    }

    if (ev->cmd_type == CMD_LOGIN) {
        clear_pending(st);
        if (ev->status == (int)FSP_STATUS_OK) {
            set_str_safe(out_msg, out_msg_size, fsp_i18n_tr(lang, FSP_MSG_LOGIN_OK));
            return GUI_LOGIN_OUTCOME_LOGIN_OK;
        }
        gui_login_format_error_lang(CMD_LOGIN, ev->status, ev->message, out_msg, out_msg_size,
                                    lang);
        return GUI_LOGIN_OUTCOME_ERROR;
    }

    if (ev->cmd_type == CMD_REGISTER) {
        clear_pending(st);
        if (ev->status == (int)FSP_STATUS_OK || ev->status == (int)FSP_STATUS_CREATED) {
            set_str_safe(out_msg, out_msg_size, fsp_i18n_tr(lang, FSP_MSG_REGISTER_OK));
            return GUI_LOGIN_OUTCOME_REGISTER_OK;
        }
        gui_login_format_error_lang(CMD_REGISTER, ev->status, ev->message, out_msg, out_msg_size,
                                    lang);
        return GUI_LOGIN_OUTCOME_ERROR;
    }

    return GUI_LOGIN_OUTCOME_IGNORE;
}

gui_login_outcome_t gui_login_handle_event(gui_login_state_t *st, const client_net_event_t *ev,
                                           client_cmd_t *out_next_cmd, char *out_msg,
                                           size_t out_msg_size) {
    return gui_login_handle_event_lang(st, ev, out_next_cmd, out_msg, out_msg_size, FSP_LANG_VI);
}
