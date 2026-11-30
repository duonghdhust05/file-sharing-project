#ifndef FSP_CLIENT_NET_H
#define FSP_CLIENT_NET_H

/*
 * ============================================================================
 * FSP Client Multi-threaded Network Layer (M4.2 - NFR-F1, SDD §7.1)
 * ============================================================================
 * Tách luồng mạng (pthread + hàng đợi FIFO) khỏi luồng GTK UI.
 * Luồng UI gọi client_net_post(); worker thread chạy fsp_client_api và gọi
 * dispatch_fn(ev, ui_ctx) — ở GTK chỉ bọc g_idle_add(), ở CTest kiểm thử
 * headless 100% dưới ASan+UBSan và TSan.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "client/fsp_client_api.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CMD_CONNECT = 0,
    CMD_DISCONNECT,
    CMD_PING,
    CMD_REGISTER,
    CMD_LOGIN,
    CMD_LOGOUT,
    CMD_PWD,
    CMD_LIST,
    CMD_CD,
    CMD_MKDIR,
    CMD_DELETE,
    CMD_RENAME,
    CMD_UPLOAD,
    CMD_DOWNLOAD,
    CMD_UPLOAD_DIR,
    CMD_DOWNLOAD_DIR,
    CMD_SEARCH,
    CMD_PERM_GET,
    CMD_PERM_SET,
    CMD_PERM_GRANT,
    CMD_PERM_REVOKE
} client_cmd_type_t;

typedef struct {
    uint64_t req_id;
    client_cmd_type_t type;
    char arg1[512]; /* host / username / path / local_path / keyword */
    char arg2[512]; /* password / remote_path / new_name / ext / mode / target_user */
    char arg3[64];  /* level: PRIVATE / SHARED / PUBLIC */
    uint16_t port;
    uint8_t perm_mask; /* FSP_ACCESS_READ | WRITE | SHARE cho CMD_PERM_GRANT */
    bool recursive;
} client_cmd_t;

typedef enum { CLIENT_EV_RESULT = 0, CLIENT_EV_PROGRESS = 1 } client_net_event_type_t;

typedef struct {
    client_net_event_type_t ev_type;
    client_cmd_type_t cmd_type;
    uint64_t req_id;
    int status;
    char message[256];
    char path[512];
    fsp_dir_entry_t *dir_entries;
    size_t dir_count;
    fsp_search_entry_t *search_entries;
    size_t search_count;
    fsp_perm_info_t perm_info;
    size_t skipped;
    size_t bytes_done;
    size_t bytes_total;
    int percent;
} client_net_event_t;

/**
 * Callback nhận quyền sở hữu con trỏ ev (cấp phát heap).
 * Người nhận phải gọi client_net_event_free(ev) sau khi xử lý xong.
 */
typedef void (*client_net_dispatch_fn)(client_net_event_t *ev, void *ui_ctx);

typedef struct client_net client_net_t;

/** Khởi động worker thread mạng; trả NULL nếu dispatch_fn == NULL hoặc lỗi tài nguyên. */
client_net_t *client_net_start(client_net_dispatch_fn dispatch_fn, void *ui_ctx);

/**
 * Đẩy một lệnh vào hàng đợi FIFO của worker thread.
 * @return req_id (> 0) nếu hợp lệ, 0 nếu tham số lỗi hoặc đang dừng.
 */
uint64_t client_net_post(client_net_t *net, const client_cmd_t *cmd);

/** Dừng worker thread an toàn, join thread, giải phóng lệnh tồn đọng và đóng socket. */
void client_net_stop(client_net_t *net);

/** Giải phóng sự kiện và các mảng kết quả đi kèm (an toàn với NULL). */
void client_net_event_free(client_net_event_t *ev);

#ifdef __cplusplus
}
#endif

#endif /* FSP_CLIENT_NET_H */
