#ifndef FSP_CLI_H
#define FSP_CLI_H

/*
 * ============================================================================
 * FSP CLI Client Command Parser & Dispatcher (M4.1 - NFR-H2)
 * ============================================================================
 * Tách logic phân tách dòng lệnh và điều phối lệnh khỏi vòng lặp REPL stdin
 * (Sans-IO Seam) để kiểm thử độc lập, không phụ thuộc X11/GTK.
 */

#include <stdio.h>

#include "client/fsp_client_api.h"
#include "client/fsp_i18n.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FSP_CLI_MAX_ARGS 8
#define FSP_CLI_MAX_ARG_LEN 512

typedef enum { FSP_CLI_OK = 0, FSP_CLI_QUIT = 1, FSP_CLI_ERR = -1 } fsp_cli_status_t;

/** Đặt ngôn ngữ hiển thị cho CLI (mặc định FSP_LANG_EN). */
void fsp_cli_set_lang(fsp_lang_t lang);

/** Lấy ngôn ngữ hiển thị hiện tại của CLI. */
fsp_lang_t fsp_cli_get_lang(void);

/**
 * Tách một dòng lệnh thành danh sách đối số, hỗ trợ dấu ngoặc kép ("my file.txt")
 * và escape (\" \\). Dòng trống hoặc bắt đầu bằng '#' trả về 0.
 * @return số lượng token (>= 0), hoặc -1 nếu lỗi cú pháp / vượt giới hạn.
 */
int fsp_cli_tokenize(const char *line, char argv[][FSP_CLI_MAX_ARG_LEN], int max_args);

/**
 * Thực thi một dòng lệnh CLI qua fsp_client_api và ghi kết quả/lỗi ra out/err.
 */
fsp_cli_status_t fsp_cli_exec_line(fsp_client_t *cli, const char *line, FILE *out, FILE *err);

#ifdef __cplusplus
}
#endif

#endif /* FSP_CLI_H */
