/*
 * ============================================================================
 * Headless Tests for Login & Register GUI Logic (M4.3)
 * @covers: UC01, UC02, FR-1.1, FR-7.1, NFR-F1, NFR-F2, NFR-F3
 * ============================================================================
 */

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "client/client_net.h"
#include "client/gui_login_logic.h"
#include "common/FSPProtocol.h"
#include "server/fsp_auth_handler.h"
#include "server/fsp_dispatcher.h"
#include "server/fsp_perm.h"
#include "server/fsp_server.h"
#include "server/fsp_session.h"
#include "server/fsp_user.h"
#include "test_util.h"

/* ---------------------------------------------------------------------------
 * Thread-safe event collector (thay cho GTK g_idle_add trong test headless)
 * ------------------------------------------------------------------------- */
#define MAX_COLLECTED_EVENTS 64

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    client_net_event_t *events[MAX_COLLECTED_EVENTS];
    size_t count;
} gui_ev_collector_t;

static void collector_init(gui_ev_collector_t *c) {
    pthread_mutex_init(&c->mu, NULL);
    pthread_cond_init(&c->cv, NULL);
    c->count = 0;
}

static void collector_destroy(gui_ev_collector_t *c) {
    pthread_mutex_lock(&c->mu);
    for (size_t i = 0; i < c->count; ++i) {
        client_net_event_free(c->events[i]);
        c->events[i] = NULL;
    }
    c->count = 0;
    pthread_mutex_unlock(&c->mu);
    pthread_cond_destroy(&c->cv);
    pthread_mutex_destroy(&c->mu);
}

static void collect_cb(client_net_event_t *ev, void *ui_ctx) {
    gui_ev_collector_t *c = (gui_ev_collector_t *)ui_ctx;
    pthread_mutex_lock(&c->mu);
    if (c->count < MAX_COLLECTED_EVENTS) {
        c->events[c->count++] = ev;
        pthread_cond_broadcast(&c->cv);
    } else {
        client_net_event_free(ev);
    }
    pthread_mutex_unlock(&c->mu);
}

static int collector_wait_result(gui_ev_collector_t *c, uint64_t req_id,
                                 client_net_event_t *out_copy) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 10;

    pthread_mutex_lock(&c->mu);
    for (;;) {
        for (size_t i = 0; i < c->count; ++i) {
            client_net_event_t *e = c->events[i];
            if (e && e->ev_type == CLIENT_EV_RESULT && e->req_id == req_id) {
                if (out_copy)
                    *out_copy = *e;
                pthread_mutex_unlock(&c->mu);
                return 0;
            }
        }
        if (pthread_cond_timedwait(&c->cv, &c->mu, &ts) != 0) {
            pthread_mutex_unlock(&c->mu);
            return -1;
        }
    }
}

/* ---------------------------------------------------------------------------
 * Layer 1 (Sans-IO): Kiểm tra đầu vào, thông báo lỗi & state machine NFR-F3
 * @covers: UC01, UC02, FR-1.1, NFR-F2, NFR-F3
 * ------------------------------------------------------------------------- */
static int test_login_validate_input(void) {
    uint16_t port = 0;
    char err[GUI_MSG_MAX];

    /* Hợp lệ kèm trim khoảng trắng ở host, port, username */
    CHECK(gui_login_validate_input(GUI_AUTH_LOGIN, " 127.0.0.1 ", " 8088 ", " alice_1 ", "secret12",
                                   &port, err, sizeof(err)),
          "login input hop le sau khi trim");
    CHECK(port == 8088u, "port parse dung 8088");
    CHECK(err[0] == '\0', "err rong khi hop le");

    /* Host rỗng hoặc chứa khoảng trắng bên trong */
    CHECK(!gui_login_validate_input(GUI_AUTH_LOGIN, "   ", "8088", "an", "123456", &port, err,
                                    sizeof(err)),
          "host rong bi tu choi");
    CHECK(err[0] != '\0', "co thong bao loi tieng Viet cho host rong");

    CHECK(!gui_login_validate_input(GUI_AUTH_LOGIN, "192.168.1.10 bad", "8088", "an", "123456",
                                    &port, err, sizeof(err)),
          "host co khoang trang bi tu choi");

    /* Port không hợp lệ: 0, 65536, chữ cái */
    CHECK(!gui_login_validate_input(GUI_AUTH_LOGIN, "127.0.0.1", "0", "an", "123456", &port, err,
                                    sizeof(err)),
          "port 0 bi tu choi");
    CHECK(!gui_login_validate_input(GUI_AUTH_LOGIN, "127.0.0.1", "65536", "an", "123456", &port,
                                    err, sizeof(err)),
          "port > 65535 bi tu choi");
    CHECK(!gui_login_validate_input(GUI_AUTH_LOGIN, "127.0.0.1", "abc", "an", "123456", &port, err,
                                    sizeof(err)),
          "port khong phai so bi tu choi");

    /* Quy tắc đăng ký (FR-1.1): username 3-32 [A-Za-z0-9_], password 6-127 */
    CHECK(!gui_login_validate_input(GUI_AUTH_REGISTER, "127.0.0.1", "8088", "ab", "secret12", &port,
                                    err, sizeof(err)),
          "register username < 3 bi tu choi");
    CHECK(!gui_login_validate_input(GUI_AUTH_REGISTER, "127.0.0.1", "8088",
                                    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "secret12", &port, err,
                                    sizeof(err)),
          "register username > 32 bi tu choi");
    CHECK(!gui_login_validate_input(GUI_AUTH_REGISTER, "127.0.0.1", "8088", "../../etc", "secret12",
                                    &port, err, sizeof(err)),
          "register username chua ky tu dac biet bi tu choi");
    CHECK(!gui_login_validate_input(GUI_AUTH_REGISTER, "127.0.0.1", "8088", "alice", "12345", &port,
                                    err, sizeof(err)),
          "register password < 6 bi tu choi");

    /* Đăng nhập cho phép mật khẩu ngắn hơn 6 để server tự trả 401 nếu sai */
    CHECK(gui_login_validate_input(GUI_AUTH_LOGIN, "127.0.0.1", "8088", "alice", "123", &port, err,
                                   sizeof(err)),
          "login password ngan van cho phep gui de server xac thuc");

    return 0;
}

static int test_login_error_formatting(void) {
    char msg[GUI_MSG_MAX];

    gui_login_format_error(CMD_CONNECT, -1, "", msg, sizeof(msg));
    CHECK(strstr(msg, "kết nối") != NULL, "loi connect co thong diep ro nghia");

    gui_login_format_error(CMD_LOGIN, FSP_STATUS_UNAUTHORIZED, "Sai ten dang nhap hoac mat khau",
                           msg, sizeof(msg));
    CHECK(strcmp(msg, "Sai tên đăng nhập hoặc mật khẩu.") == 0, "loi 401 login khop SRS §6.1");

    gui_login_format_error(CMD_LOGIN, FSP_STATUS_UNAUTHORIZED,
                           "Tai khoan bi tam khoa do dang nhap sai qua 5 lan. Thu lai sau 5 phut.",
                           msg, sizeof(msg));
    CHECK(strstr(msg, "tạm khóa 5 phút") != NULL, "loi 401 lockout hien dung thong bao khoa");

    gui_login_format_error(CMD_LOGIN, FSP_STATUS_BAD_REQUEST, "", msg, sizeof(msg));
    CHECK(strstr(msg, "định dạng") != NULL, "loi 400 login co tieng Viet");

    gui_login_format_error(CMD_LOGIN, -1, "", msg, sizeof(msg));
    CHECK(strstr(msg, "Mất kết nối") != NULL, "loi mang khi login");

    gui_login_format_error(CMD_REGISTER, FSP_STATUS_CONFLICT, "Ten nguoi dung da ton tai", msg,
                           sizeof(msg));
    CHECK(strstr(msg, "đã tồn tại") != NULL, "loi 409 register ro nghia");

    gui_login_format_error(CMD_REGISTER, FSP_STATUS_BAD_REQUEST, "", msg, sizeof(msg));
    CHECK(strstr(msg, "3-32") != NULL, "loi 400 register neu ro rang buoc");

    gui_login_format_error(CMD_REGISTER, FSP_STATUS_INTERNAL_SERVER_ERROR, "", msg, sizeof(msg));
    CHECK(strstr(msg, "máy chủ") != NULL, "loi 500 register");

    gui_login_format_error(CMD_REGISTER, -1, "", msg, sizeof(msg));
    CHECK(strstr(msg, "Mất kết nối") != NULL, "loi mang khi register");

    gui_login_format_error(CMD_PING, FSP_STATUS_FORBIDDEN, "", msg, sizeof(msg));
    CHECK(strstr(msg, "403") != NULL, "fallback 403");
    gui_login_format_error(CMD_PING, FSP_STATUS_NOT_FOUND, "", msg, sizeof(msg));
    CHECK(strstr(msg, "404") != NULL, "fallback 404");

    return 0;
}

static int test_login_state_machine_and_double_submit(void) {
    gui_login_state_t st;
    gui_login_state_init(&st);
    CHECK(!st.busy && st.pending_action == GUI_AUTH_NONE, "init state khong ban");

    /* Bắt đầu request đầu tiên */
    CHECK(gui_login_begin_request(&st, GUI_AUTH_LOGIN, " 127.0.0.1 ", 8088, " alice ", "pass1234",
                                  10u),
          "begin_request lan 1 thanh cong");
    CHECK(st.busy && st.pending_req_id == 10u, "state chuyen sang busy");
    CHECK(strcmp(st.host, "127.0.0.1") == 0 && strcmp(st.username, "alice") == 0,
          "host va username da duoc trim");

    /* NFR-F3: chặn double-submit khi đang bận */
    CHECK(
        !gui_login_begin_request(&st, GUI_AUTH_LOGIN, "127.0.0.1", 8088, "alice", "pass1234", 11u),
        "chan double-submit khi dang busy");

    /* Bỏ qua event không khớp req_id hoặc event progress */
    client_net_event_t ev;
    client_cmd_t next_cmd;
    char msg[GUI_MSG_MAX];

    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_PROGRESS;
    ev.req_id = 10u;
    CHECK(gui_login_handle_event(&st, &ev, &next_cmd, msg, sizeof(msg)) == GUI_LOGIN_OUTCOME_IGNORE,
          "bo qua CLIENT_EV_PROGRESS");

    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_CONNECT;
    ev.req_id = 999u;
    CHECK(gui_login_handle_event(&st, &ev, &next_cmd, msg, sizeof(msg)) == GUI_LOGIN_OUTCOME_IGNORE,
          "bo qua event lech req_id");
    CHECK(st.busy, "van giu trang thai busy khi bo qua event");

    /* CONNECT thành công -> phát CMD_LOGIN */
    ev.req_id = 10u;
    ev.status = 0;
    CHECK(gui_login_handle_event(&st, &ev, &next_cmd, msg, sizeof(msg)) ==
              GUI_LOGIN_OUTCOME_SEND_AUTH,
          "CONNECT OK -> SEND_AUTH");
    CHECK(st.busy && next_cmd.type == CMD_LOGIN, "tiep tuc busy va dung lenh CMD_LOGIN");
    CHECK(strcmp(next_cmd.arg1, "alice") == 0 && strcmp(next_cmd.arg2, "pass1234") == 0,
          "next_cmd mang dung username va password");

    gui_login_set_auth_req_id(&st, 11u);

    /* LOGIN thành công -> mở khóa và xóa password trong RAM */
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_LOGIN;
    ev.req_id = 11u;
    ev.status = FSP_STATUS_OK;
    CHECK(
        gui_login_handle_event(&st, &ev, &next_cmd, msg, sizeof(msg)) == GUI_LOGIN_OUTCOME_LOGIN_OK,
        "LOGIN 200 -> LOGIN_OK");
    CHECK(!st.busy && st.password[0] == '\0', "da mo khoa va xoa mat khau khoi state");

    /* REGISTER thành công -> REGISTER_OK + mở khóa */
    CHECK(
        gui_login_begin_request(&st, GUI_AUTH_REGISTER, "127.0.0.1", 8088, "bob", "pass1234", 20u),
        "begin_request register");
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_CONNECT;
    ev.req_id = 20u;
    ev.status = 0;
    CHECK(gui_login_handle_event(&st, &ev, &next_cmd, msg, sizeof(msg)) ==
              GUI_LOGIN_OUTCOME_SEND_AUTH,
          "CONNECT OK -> SEND_AUTH register");
    CHECK(next_cmd.type == CMD_REGISTER, "lenh ke tiep la CMD_REGISTER");
    gui_login_set_auth_req_id(&st, 21u);

    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_REGISTER;
    ev.req_id = 21u;
    ev.status = FSP_STATUS_CREATED;
    CHECK(gui_login_handle_event(&st, &ev, &next_cmd, msg, sizeof(msg)) ==
              GUI_LOGIN_OUTCOME_REGISTER_OK,
          "REGISTER 201 -> REGISTER_OK");
    CHECK(!st.busy && st.password[0] == '\0', "register xong mo khoa va xoa password");

    /* Nếu post auth thất bại (req_id == 0) thì hồi phục không kẹt busy */
    CHECK(gui_login_begin_request(&st, GUI_AUTH_LOGIN, "127.0.0.1", 8088, "bob", "pass1234", 30u),
          "begin_request lan 3");
    gui_login_set_auth_req_id(&st, 0);
    CHECK(!st.busy, "auth_req_id == 0 phai mo khoa busy");

    return 0;
}

/* ---------------------------------------------------------------------------
 * Layer 3: Tích hợp qua TCP Loopback thật với fsp_server + client_net
 * @covers: UC01, UC02, NFR-F1, NFR-F2, NFR-F3, NFR-G1, NFR-C3
 * ------------------------------------------------------------------------- */
static void *run_real_server(void *arg) {
    fsp_server_run((fsp_server_t *)arg);
    return NULL;
}

static int drive_login_flow(client_net_t *net, gui_ev_collector_t *col, gui_auth_action_t action,
                            const char *host, uint16_t port, const char *user, const char *pass,
                            gui_login_outcome_t *out_outcome, char *out_msg, size_t out_msg_size) {
    gui_login_state_t st;
    gui_login_state_init(&st);

    client_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_CONNECT;
    snprintf(cmd.arg1, sizeof(cmd.arg1), "%s", host);
    cmd.port = port;

    uint64_t conn_id = client_net_post(net, &cmd);
    if (conn_id == 0)
        return -1;
    if (!gui_login_begin_request(&st, action, host, port, user, pass, conn_id))
        return -1;

    client_net_event_t ev;
    if (collector_wait_result(col, conn_id, &ev) != 0)
        return -1;

    client_cmd_t next_cmd;
    gui_login_outcome_t outcome =
        gui_login_handle_event(&st, &ev, &next_cmd, out_msg, out_msg_size);
    if (outcome == GUI_LOGIN_OUTCOME_SEND_AUTH) {
        uint64_t auth_id = client_net_post(net, &next_cmd);
        if (auth_id == 0)
            return -1;
        gui_login_set_auth_req_id(&st, auth_id);
        if (collector_wait_result(col, auth_id, &ev) != 0)
            return -1;
        outcome = gui_login_handle_event(&st, &ev, NULL, out_msg, out_msg_size);
    }

    if (st.busy)
        return -1;
    *out_outcome = outcome;
    return 0;
}

static uint16_t find_unused_loopback_port(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return 0;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    uint16_t port = 0;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
        socklen_t alen = sizeof(addr);
        if (getsockname(fd, (struct sockaddr *)&addr, &alen) == 0) {
            port = ntohs(addr.sin_port);
        }
    }
    close(fd);
    return port;
}

static int test_login_integration_with_server(void) {
    int fds_before = fsp_test_count_open_fds();
    char tmp_dir[] = "/tmp/fsp_gui_login_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "tao thu muc tam cho test_gui_login");

    char users_path[256], perm_path[256];
    snprintf(users_path, sizeof(users_path), "%s/users.json", tmp_dir);
    snprintf(perm_path, sizeof(perm_path), "%s/permissions.json", tmp_dir);

    CHECK(fsp_user_db_init(users_path) == 0, "init user db");
    CHECK(fsp_session_init() == 0, "init session");
    CHECK(fsp_perm_db_init(perm_path) == 0, "init perm db");

    dispatcher_reset();
    fsp_auth_register_handlers();

    fsp_server_t *srv = fsp_server_create(0, 16);
    CHECK(srv != NULL, "tao server port 0");
    fsp_server_set_verbose(srv, 0);
    uint16_t port = fsp_server_port(srv);

    pthread_t srv_th;
    CHECK(pthread_create(&srv_th, NULL, run_real_server, srv) == 0, "start server thread");

    gui_ev_collector_t col;
    collector_init(&col);
    client_net_t *net = client_net_start(collect_cb, &col);
    CHECK(net != NULL, "start client_net");

    gui_login_outcome_t outcome = GUI_LOGIN_OUTCOME_IGNORE;
    char msg[GUI_MSG_MAX];

    /* 1. Đăng ký tài khoản mới thành công */
    CHECK(drive_login_flow(net, &col, GUI_AUTH_REGISTER, "127.0.0.1", port, "gui_user", "secret123",
                           &outcome, msg, sizeof(msg)) == 0,
          "chay luong dang ky moi");
    CHECK(outcome == GUI_LOGIN_OUTCOME_REGISTER_OK, "dang ky moi thanh cong");

    /* 2. Đăng ký trùng tên -> 409 với thông báo tiếng Việt */
    CHECK(drive_login_flow(net, &col, GUI_AUTH_REGISTER, "127.0.0.1", port, "gui_user", "secret123",
                           &outcome, msg, sizeof(msg)) == 0,
          "chay luong dang ky trung");
    CHECK(outcome == GUI_LOGIN_OUTCOME_ERROR && strstr(msg, "đã tồn tại") != NULL,
          "dang ky trung bao loi 409 tieng Viet");

    /* 3. Đăng nhập sai mật khẩu -> 401 */
    CHECK(drive_login_flow(net, &col, GUI_AUTH_LOGIN, "127.0.0.1", port, "gui_user", "wrongpass",
                           &outcome, msg, sizeof(msg)) == 0,
          "chay luong dang nhap sai mat khau");
    CHECK(
        outcome == GUI_LOGIN_OUTCOME_ERROR && strcmp(msg, "Sai tên đăng nhập hoặc mật khẩu.") == 0,
        "sai mat khau bao dung thong diep 401");

    /* 4. Đăng nhập đúng -> 200 OK */
    CHECK(drive_login_flow(net, &col, GUI_AUTH_LOGIN, "127.0.0.1", port, "gui_user", "secret123",
                           &outcome, msg, sizeof(msg)) == 0,
          "chay luong dang nhap dung");
    CHECK(outcome == GUI_LOGIN_OUTCOME_LOGIN_OK, "dang nhap dung tra LOGIN_OK");

    /* 5. Kết nối tới cổng không lắng nghe -> ERROR */
    uint16_t closed_port = find_unused_loopback_port();
    CHECK(closed_port != 0 && closed_port != port, "lay cong dong de test loi ket noi");
    CHECK(drive_login_flow(net, &col, GUI_AUTH_LOGIN, "127.0.0.1", closed_port, "gui_user",
                           "secret123", &outcome, msg, sizeof(msg)) == 0,
          "chay luong connect toi cong dong");
    CHECK(outcome == GUI_LOGIN_OUTCOME_ERROR && strstr(msg, "Không thể kết nối") != NULL,
          "cong dong bao loi ket noi tieng Viet");

    client_net_stop(net);
    collector_destroy(&col);

    fsp_server_request_stop(srv);
    pthread_join(srv_th, NULL);
    fsp_server_destroy(srv);
    fsp_perm_db_destroy();
    fsp_session_destroy_all();
    fsp_user_db_destroy();

    unlink(users_path);
    unlink(perm_path);
    rmdir(tmp_dir);
    CHECK_NO_FD_LEAK(fds_before);
    return 0;
}

/* @covers: NFR-F2, NFR-F5 */
static int test_i18n_dictionary_and_login_english(void) {
    fsp_lang_t parsed = FSP_LANG_VI;
    CHECK(fsp_i18n_parse_lang("en", &parsed) == 0 && parsed == FSP_LANG_EN, "parse en");
    CHECK(fsp_i18n_parse_lang("VI", &parsed) == 0 && parsed == FSP_LANG_VI, "parse VI");
    CHECK(fsp_i18n_parse_lang("fr", &parsed) == -1, "reject unsupported lang");

    size_t n = fsp_i18n_count();
    CHECK(n > 50, "i18n dictionary populated");
    for (size_t i = 0; i < n; ++i) {
        const char *en = fsp_i18n_tr(FSP_LANG_EN, (fsp_msg_id_t)i);
        const char *vi = fsp_i18n_tr(FSP_LANG_VI, (fsp_msg_id_t)i);
        CHECK(en != NULL && en[0] != '\0', "EN entry non-empty");
        CHECK(vi != NULL && vi[0] != '\0', "VI entry non-empty");
        for (const unsigned char *p = (const unsigned char *)en; *p; ++p) {
            if (p[0] == 0xE2u && p[1] == 0x86u && p[2] >= 0x90u && p[2] <= 0x93u) {
                p += 2;
                continue;
            }
            CHECK(*p < 0x80u, "EN entry must not contain Vietnamese UTF-8 characters");
        }
    }

    char err[GUI_MSG_MAX];
    uint16_t port = 0;
    CHECK(!gui_login_validate_input_lang(GUI_AUTH_LOGIN, "", "8088", "alice", "pass1234", &port,
                                         err, sizeof(err), FSP_LANG_EN),
          "empty host rejected in EN");
    CHECK(strstr(err, "server") != NULL || strstr(err, "Server") != NULL,
          "EN validation error message");

    gui_login_format_error_lang(CMD_LOGIN, FSP_STATUS_UNAUTHORIZED,
                                "Sai ten dang nhap hoac mat khau", err, sizeof(err), FSP_LANG_EN);
    CHECK(strcmp(err, "Incorrect username or password.") == 0,
          "EN 401 login never leaks Vietnamese server text");

    gui_login_format_error_lang(CMD_LOGIN, FSP_STATUS_UNAUTHORIZED,
                                "Tai khoan bi tam khoa do dang nhap sai qua 5 lan", err,
                                sizeof(err), FSP_LANG_EN);
    CHECK(strstr(err, "locked") != NULL, "EN lockout error message");

    /* Slice 1 (PA1): 409 on LOGIN must explain concurrent session cap (not file exists) */
    gui_login_format_error_lang(CMD_LOGIN, FSP_STATUS_CONFLICT, NULL, err, sizeof(err),
                                FSP_LANG_EN);
    CHECK(strstr(err, "409") != NULL && strstr(err, "session") != NULL &&
              strstr(err, "directory") == NULL,
          "EN login 409 explains concurrent session limit");
    gui_login_format_error_lang(CMD_LOGIN, FSP_STATUS_CONFLICT, NULL, err, sizeof(err),
                                FSP_LANG_VI);
    CHECK(strstr(err, "409") != NULL && strstr(err, "phiên") != NULL &&
              strstr(err, "thư mục") == NULL,
          "VI login 409 explains concurrent session limit");

    /* Verify FSP_ERR_CTX_TRANSFER and timeout error localization (EN & VI) */
    fsp_i18n_format_error(FSP_LANG_VI, FSP_ERR_CTX_TRANSFER, FSP_STATUS_CONFLICT, NULL, err,
                          sizeof(err));
    CHECK(strstr(err, "409") != NULL && strstr(err, "tồn tại") != NULL, "VI transfer 409 message");
    fsp_i18n_format_error(FSP_LANG_EN, FSP_ERR_CTX_TRANSFER, FSP_STATUS_PAYLOAD_TOO_LARGE, NULL,
                          err, sizeof(err));
    CHECK(strstr(err, "413") != NULL && strstr(err, "manifest") != NULL, "EN transfer 413 message");
    fsp_i18n_format_error(FSP_LANG_VI, FSP_ERR_CTX_GENERAL, -1, "socket timed out", err,
                          sizeof(err));
    CHECK(strstr(err, "Hết thời gian chờ") != NULL, "VI timeout message");
    return 0;
}

/* @covers: UC01, UC02, FR-1.1, NFR-E3b, NFR-F2 */
static int test_password_128_boundary_and_i18n(void) {
    uint16_t port = 0;
    char err[GUI_MSG_MAX];
    char pw128[129];
    memset(pw128, 'p', 127);
    pw128[127] = '9';
    pw128[128] = '\0';

    char pw129[130];
    memset(pw129, 'p', 129);
    pw129[129] = '\0';

    /* Đúng 128 ký tự phải hợp lệ cho cả Register và Login (SRS FR-1.1: 6-128) */
    CHECK(gui_login_validate_input_lang(GUI_AUTH_REGISTER, "127.0.0.1", "8088", "alice_128", pw128,
                                        &port, err, sizeof(err), FSP_LANG_EN),
          "register accepts 128-char password");
    CHECK(gui_login_validate_input_lang(GUI_AUTH_LOGIN, "127.0.0.1", "8088", "alice_128", pw128,
                                        &port, err, sizeof(err), FSP_LANG_EN),
          "login accepts 128-char password");

    gui_login_state_t st;
    gui_login_state_init(&st);
    CHECK(
        gui_login_begin_request(&st, GUI_AUTH_REGISTER, "127.0.0.1", 8088, "alice_128", pw128, 42u),
        "begin_request accepts 128-char password");
    CHECK(strcmp(st.password, pw128) == 0, "state preserves all 128 password chars");

    /* 129 ký tự bị từ chối ở cả validate và begin_request */
    CHECK(!gui_login_validate_input_lang(GUI_AUTH_REGISTER, "127.0.0.1", "8088", "alice_128", pw129,
                                         &port, err, sizeof(err), FSP_LANG_EN),
          "register rejects 129-char password");
    CHECK(strstr(err, "128") != NULL && strstr(err, "127") == NULL,
          "EN validation message aligns with FR-1.1 6-128");
    CHECK(!gui_login_validate_input_lang(GUI_AUTH_LOGIN, "127.0.0.1", "8088", "alice_128", pw129,
                                         &port, err, sizeof(err), FSP_LANG_VI),
          "login rejects 129-char password");

    gui_login_state_init(&st);
    CHECK(!gui_login_begin_request(&st, GUI_AUTH_LOGIN, "127.0.0.1", 8088, "alice_128", pw129, 43u),
          "begin_request rejects 129-char password");

    /* Chuỗi i18n EN & VI đồng bộ 6-128 */
    CHECK(strstr(fsp_i18n_tr(FSP_LANG_VI, FSP_MSG_VAL_BAD_REG_PASS), "128") != NULL,
          "VI validation dict mentions 128");
    fsp_i18n_format_error(FSP_LANG_EN, FSP_ERR_CTX_REGISTER, 400, NULL, err, sizeof(err));
    CHECK(strstr(err, "6-128") != NULL, "EN register 400 mentions 6-128");
    fsp_i18n_format_error(FSP_LANG_VI, FSP_ERR_CTX_REGISTER, 400, NULL, err, sizeof(err));
    CHECK(strstr(err, "6-128") != NULL, "VI register 400 mentions 6-128");
    return 0;
}

/* @covers: UC01, UC02, NFR-E3 */
static int test_m4_slice3_password_buffer_fully_zeroed(void) {
    gui_login_state_t st;
    gui_login_state_init(&st);

    char pw128[129];
    memset(pw128, 'Z', 128);
    pw128[128] = '\0';

    CHECK(gui_login_begin_request(&st, GUI_AUTH_LOGIN, "127.0.0.1", 8088, "alice", pw128, 70u),
          "begin login with 128-char password");

    client_net_event_t ev;
    client_cmd_t next_cmd;
    char msg[GUI_MSG_MAX];
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_CONNECT;
    ev.req_id = 70u;
    ev.status = 0;
    CHECK(gui_login_handle_event(&st, &ev, &next_cmd, msg, sizeof(msg)) ==
              GUI_LOGIN_OUTCOME_SEND_AUTH,
          "connect ok -> send auth");
    gui_login_set_auth_req_id(&st, 71u);

    /* Fail with 401 -> every byte of st.password must be zeroed */
    memset(&ev, 0, sizeof(ev));
    ev.ev_type = CLIENT_EV_RESULT;
    ev.cmd_type = CMD_LOGIN;
    ev.req_id = 71u;
    ev.status = FSP_STATUS_UNAUTHORIZED;
    CHECK(gui_login_handle_event(&st, &ev, &next_cmd, msg, sizeof(msg)) == GUI_LOGIN_OUTCOME_ERROR,
          "401 login -> ERROR");

    for (size_t i = 0; i < sizeof(st.password); ++i) {
        CHECK(st.password[i] == '\0', "every byte of login password buffer wiped to 0");
    }
    return 0;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    int passed = 0;

    RUN_TEST(test_login_validate_input, passed);
    RUN_TEST(test_login_error_formatting, passed);
    RUN_TEST(test_login_state_machine_and_double_submit, passed);
    RUN_TEST(test_login_integration_with_server, passed);
    RUN_TEST(test_i18n_dictionary_and_login_english, passed);
    RUN_TEST(test_password_128_boundary_and_i18n, passed);
    RUN_TEST(test_m4_slice3_password_buffer_fully_zeroed, passed);

    printf("\n=== ALL %d GUI LOGIN TESTS PASSED ===\n", passed);
    return 0;
}
