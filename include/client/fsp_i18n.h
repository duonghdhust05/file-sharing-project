#ifndef FSP_I18N_H
#define FSP_I18N_H

/*
 * ============================================================================
 * FSP Client Bilingual Dictionary & Error Localizer (EN / VI)
 * ============================================================================
 * Nguồn sự thật duy nhất cho chuỗi hiển thị phía Client (GTK 3 GUI & CLI).
 * Mặc định giao diện sử dụng tiếng Anh (FSP_LANG_EN), hỗ trợ chuyển đổi
 * hoàn chỉnh sang tiếng Việt (FSP_LANG_VI) không trộn lẫn Anh-Việt.
 */

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { FSP_LANG_EN = 0, FSP_LANG_VI = 1 } fsp_lang_t;

typedef enum {
    FSP_ERR_CTX_GENERAL = 0,
    FSP_ERR_CTX_CONNECT,
    FSP_ERR_CTX_LOGIN,
    FSP_ERR_CTX_REGISTER,
    FSP_ERR_CTX_PERM,
    FSP_ERR_CTX_TRANSFER
} fsp_err_ctx_t;

typedef enum {
    /* Chung & Ngôn ngữ */
    FSP_MSG_LANG_LABEL = 0,
    FSP_MSG_LANG_EN,
    FSP_MSG_LANG_VI,

    /* Login Window */
    FSP_MSG_LOGIN_WIN_TITLE,
    FSP_MSG_LOGIN_HEADER,
    FSP_MSG_LBL_SERVER,
    FSP_MSG_LBL_PORT,
    FSP_MSG_LBL_USERNAME,
    FSP_MSG_LBL_PASSWORD,
    FSP_MSG_BTN_LOGIN,
    FSP_MSG_BTN_REGISTER,
    FSP_MSG_CONNECTING_FMT,
    FSP_MSG_SENDING_REGISTER,
    FSP_MSG_AUTHENTICATING,
    FSP_MSG_REGISTER_OK,
    FSP_MSG_LOGIN_OK,
    FSP_MSG_LOGGED_OUT,
    FSP_MSG_ERR_NET_POST_AUTH,

    /* Login Validation */
    FSP_MSG_VAL_INVALID_ACTION,
    FSP_MSG_VAL_EMPTY_HOST,
    FSP_MSG_VAL_SPACE_HOST,
    FSP_MSG_VAL_EMPTY_PORT,
    FSP_MSG_VAL_BAD_PORT,
    FSP_MSG_VAL_EMPTY_USER,
    FSP_MSG_VAL_BAD_REG_USER,
    FSP_MSG_VAL_EMPTY_PASS,
    FSP_MSG_VAL_BAD_REG_PASS,
    FSP_MSG_VAL_LONG_PASS,

    /* Main Window */
    FSP_MSG_MAIN_WIN_TITLE,
    FSP_MSG_NOT_CONNECTED,
    FSP_MSG_CONNECTED_HEADER_FMT,
    FSP_MSG_CONNECTED_LOG_FMT,
    FSP_MSG_BTN_SEARCH,
    FSP_MSG_BTN_REFRESH,
    FSP_MSG_BTN_LOGOUT,
    FSP_MSG_FRAME_LOG,
    FSP_MSG_LBL_LOCAL,
    FSP_MSG_LBL_REMOTE,
    FSP_MSG_COL_NAME,
    FSP_MSG_COL_SIZE,
    FSP_MSG_COL_PERM,
    FSP_MSG_COL_LEVEL,
    FSP_MSG_BTN_UPLOAD,
    FSP_MSG_BTN_DOWNLOAD,
    FSP_MSG_BTN_MKDIR,
    FSP_MSG_BTN_RENAME,
    FSP_MSG_BTN_DELETE,
    FSP_MSG_BTN_PERM,
    FSP_MSG_FRAME_QUEUE,
    FSP_MSG_COL_DIR,
    FSP_MSG_COL_PROGRESS,
    FSP_MSG_COL_STATUS,
    FSP_MSG_DIR_UP,
    FSP_MSG_DIR_DOWN,

    /* Sharing level display */
    FSP_MSG_LVL_PRIVATE,
    FSP_MSG_LVL_SHARED,
    FSP_MSG_LVL_PUBLIC,

    /* Log & Queue status */
    FSP_MSG_LOG_LIST_OK_FMT,
    FSP_MSG_LOG_SEARCH_OK_FMT,
    FSP_MSG_LOG_DL_DIR_SKIP_FMT,
    FSP_MSG_LOG_OK_FMT,
    FSP_MSG_LOG_ERR_FMT,
    FSP_MSG_Q_WAITING,
    FSP_MSG_Q_TRANSFERRING_BYTES_FMT,
    FSP_MSG_Q_TRANSFERRING_PCT_FMT,
    FSP_MSG_Q_DONE,
    FSP_MSG_Q_DONE_SKIPPED_FMT,
    FSP_MSG_Q_FAILED_FMT,

    /* Dialogs & Prompts */
    FSP_MSG_DLG_ERROR_TITLE,
    FSP_MSG_DLG_NOTICE_TITLE,
    FSP_MSG_DLG_BUSY_TITLE,
    FSP_MSG_DLG_BUSY_TRANSFER,
    FSP_MSG_DLG_LOCAL_DIR_ERR_TITLE,
    FSP_MSG_DLG_LOCAL_DIR_ERR,
    FSP_MSG_DLG_SELECT_UPLOAD,
    FSP_MSG_DLG_SELECT_DOWNLOAD,
    FSP_MSG_DLG_MKDIR_TITLE,
    FSP_MSG_DLG_MKDIR_PROMPT,
    FSP_MSG_DLG_RENAME_TITLE,
    FSP_MSG_DLG_RENAME_PROMPT,
    FSP_MSG_DLG_SELECT_RENAME,
    FSP_MSG_DLG_DELETE_TITLE,
    FSP_MSG_DLG_DELETE_CONFIRM_FMT,
    FSP_MSG_DLG_SELECT_DELETE,
    FSP_MSG_DLG_SELECT_PERM,
    FSP_MSG_DLG_NET_UPLOAD_ERR,
    FSP_MSG_DLG_NET_DOWNLOAD_ERR,
    FSP_MSG_DLG_NET_MKDIR_ERR,
    FSP_MSG_DLG_NET_RENAME_ERR,
    FSP_MSG_DLG_NET_DELETE_ERR,
    FSP_MSG_DLG_NET_PERM_GET_ERR,
    FSP_MSG_DLG_PERM_GET_ERR_TITLE,
    FSP_MSG_DLG_OP_FAILED_TITLE,

    /* Permission Dialog */
    FSP_MSG_PERM_TITLE,
    FSP_MSG_PERM_HEADER_OWNER_FMT,
    FSP_MSG_PERM_HEADER_ID_FMT,
    FSP_MSG_PERM_COL_READ,
    FSP_MSG_PERM_COL_WRITE,
    FSP_MSG_PERM_COL_SHARE,
    FSP_MSG_PERM_ROW_OWNER,
    FSP_MSG_PERM_ROW_GROUP,
    FSP_MSG_PERM_ROW_OTHERS,
    FSP_MSG_PERM_LBL_LEVEL,
    FSP_MSG_PERM_RB_PRIVATE,
    FSP_MSG_PERM_RB_SHARED,
    FSP_MSG_PERM_RB_PUBLIC,
    FSP_MSG_PERM_LBL_SHARE_LIST,
    FSP_MSG_PERM_COL_USER,
    FSP_MSG_PERM_COL_RIGHTS,
    FSP_MSG_PERM_BTN_ADD,
    FSP_MSG_PERM_BTN_REMOVE,
    FSP_MSG_PERM_CHK_RECURSIVE,
    FSP_MSG_PERM_BTN_SAVE,
    FSP_MSG_PERM_BTN_CANCEL,
    FSP_MSG_PERM_ERR_TITLE,
    FSP_MSG_PERM_MISSING_INFO_TITLE,
    FSP_MSG_PERM_MISSING_USER,
    FSP_MSG_PERM_MISSING_MASK_TITLE,
    FSP_MSG_PERM_MISSING_MASK,
    FSP_MSG_PERM_NO_SEL_TITLE,
    FSP_MSG_PERM_NO_SEL_REMOVE,
    FSP_MSG_PERM_SEND_SAVE_ERR,
    FSP_MSG_PERM_SEND_ADD_ERR,
    FSP_MSG_PERM_SEND_REMOVE_ERR,

    /* Search Dialog */
    FSP_MSG_SEARCH_TITLE,
    FSP_MSG_SEARCH_LBL_KW,
    FSP_MSG_SEARCH_LBL_EXT,
    FSP_MSG_SEARCH_BTN_FIND,
    FSP_MSG_SEARCH_COL_PATH,
    FSP_MSG_SEARCH_COL_SIZE,
    FSP_MSG_SEARCH_COL_OWNER,
    FSP_MSG_SEARCH_BTN_DOWNLOAD,
    FSP_MSG_SEARCH_BTN_CLOSE,
    FSP_MSG_SEARCH_MISSING_TITLE,
    FSP_MSG_SEARCH_MISSING_INPUT,
    FSP_MSG_SEARCH_SEND_ERR,
    FSP_MSG_SEARCH_ERR_TITLE,
    FSP_MSG_SEARCH_NO_RESULTS,
    FSP_MSG_SEARCH_COUNT_FMT,
    FSP_MSG_SEARCH_NO_SEL,

    /* Generic Buttons */
    FSP_MSG_BTN_OK,

    /* CLI Strings */
    FSP_MSG_CLI_USAGE_FMT,
    FSP_MSG_CLI_BAD_PORT,
    FSP_MSG_CLI_BAD_ARG_FMT,
    FSP_MSG_CLI_BAD_LANG_FMT,
    FSP_MSG_CLI_CONNECT_FAIL,
    FSP_MSG_CLI_BANNER_FMT,
    FSP_MSG_CLI_HELP,
    FSP_MSG_CLI_SYNTAX_ERR,
    FSP_MSG_CLI_NOT_CONNECTED,
    FSP_MSG_CLI_OOM,
    FSP_MSG_CLI_NO_RESULTS,
    FSP_MSG_CLI_BAD_CMD_FMT,
    FSP_MSG_CLI_NET_ERR_FMT,
    FSP_MSG_CLI_ERR_PREFIX_FMT,
    FSP_MSG_CLI_ERR_GENERIC_FMT,
    FSP_MSG_CLI_REG_OK_FMT,
    FSP_MSG_CLI_LOGIN_OK_FMT,
    FSP_MSG_CLI_LOGOUT_OK,
    FSP_MSG_CLI_CD_OK_FMT,
    FSP_MSG_CLI_MKDIR_OK_FMT,
    FSP_MSG_CLI_RM_OK_FMT,
    FSP_MSG_CLI_MV_OK_FMT,
    FSP_MSG_CLI_PUT_OK_FMT,
    FSP_MSG_CLI_GET_OK_FMT,
    FSP_MSG_CLI_PUTDIR_OK_FMT,
    FSP_MSG_CLI_GETDIR_OK_FMT,
    FSP_MSG_CLI_CHMOD_OK_FMT,
    FSP_MSG_CLI_SHARE_USAGE,
    FSP_MSG_CLI_SHARE_OK_FMT,
    FSP_MSG_CLI_UNSHARE_USAGE,
    FSP_MSG_CLI_UNSHARE_OK_FMT,
    FSP_MSG_CLI_LANG_SET_FMT,
    FSP_MSG_CLI_LANG_CUR_FMT,
    FSP_MSG_CLI_BAD_BACKUP_FMT,

    /* Connection Resilience (NFR-D4) */
    FSP_MSG_CONN_RECONNECTING_HEADER_FMT,
    FSP_MSG_CONN_RECONNECTING_LOG_FMT,
    FSP_MSG_CONN_RECONNECTED_LOG_FMT,
    FSP_MSG_CONN_DISCONNECTED_ERR,
    FSP_MSG_CONN_AUTH_FAILED_ERR,

    FSP_MSG_COUNT
} fsp_msg_id_t;

/** Trả về chuỗi đã bản địa hóa theo lang (fallback về FSP_LANG_EN nếu tham số ngoài biên). */
const char *fsp_i18n_tr(fsp_lang_t lang, fsp_msg_id_t id);

/** Trả về số lượng khóa thông điệp trong từ điển. */
size_t fsp_i18n_count(void);

/** Trả về mã ngôn ngữ ("en" hoặc "vi"). */
const char *fsp_i18n_lang_code(fsp_lang_t lang);

/** Phân tích "en"/"vi" (không phân biệt hoa thường); trả về 0 nếu hợp lệ, -1 nếu sai. */
int fsp_i18n_parse_lang(const char *code, fsp_lang_t *out_lang);

/**
 * Định dạng thông báo lỗi sạch 100% theo lang từ (op_ctx, status, raw_detail).
 * Không nối chuỗi thô từ server vào text hiển thị để chống trộn Anh-Việt.
 */
void fsp_i18n_format_error(fsp_lang_t lang, fsp_err_ctx_t op_ctx, int status,
                           const char *raw_detail, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* FSP_I18N_H */
