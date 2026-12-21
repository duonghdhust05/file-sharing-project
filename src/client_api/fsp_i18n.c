#include "client/fsp_i18n.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *en;
    const char *vi;
} i18n_pair_t;

static const i18n_pair_t g_dict[FSP_MSG_COUNT] = {
    [FSP_MSG_LANG_LABEL] = {"Language:", "Ngôn ngữ:"},
    [FSP_MSG_LANG_EN] = {"English", "Tiếng Anh"},
    [FSP_MSG_LANG_VI] = {"Vietnamese", "Tiếng Việt"},

    [FSP_MSG_LOGIN_WIN_TITLE] = {"FSP Client - Sign In", "FSP Client - Đăng nhập"},
    [FSP_MSG_LOGIN_HEADER] = {"FILE SHARING CLIENT - Sign In", "FILE SHARING CLIENT - Đăng nhập"},
    [FSP_MSG_LBL_SERVER] = {"Server:", "Máy chủ:"},
    [FSP_MSG_LBL_PORT] = {"Port:", "Cổng:"},
    [FSP_MSG_LBL_USERNAME] = {"Username:", "Tài khoản:"},
    [FSP_MSG_LBL_PASSWORD] = {"Password:", "Mật khẩu:"},
    [FSP_MSG_BTN_LOGIN] = {"Sign In", "Đăng nhập"},
    [FSP_MSG_BTN_REGISTER] = {"Register", "Đăng ký"},
    [FSP_MSG_CONNECTING_FMT] = {"Connecting to %s:%u...", "Đang kết nối tới %s:%u..."},
    [FSP_MSG_SENDING_REGISTER] = {"Sending registration request...", "Đang gửi yêu cầu đăng ký..."},
    [FSP_MSG_AUTHENTICATING] = {"Authenticating...", "Đang xác thực đăng nhập..."},
    [FSP_MSG_REGISTER_OK] = {"Registration successful! You can now click Sign In.",
                             "Đăng ký thành công! Bạn có thể bấm «Đăng nhập» ngay bây giờ."},
    [FSP_MSG_LOGIN_OK] = {"Signed in successfully.", "Đăng nhập thành công."},
    [FSP_MSG_LOGGED_OUT] = {"Signed out.", "Đã đăng xuất."},
    [FSP_MSG_ERR_NET_POST_AUTH] = {"Failed to dispatch authentication request to network thread.",
                                   "Không thể gửi yêu cầu xác thực tới luồng mạng."},

    [FSP_MSG_VAL_INVALID_ACTION] = {"Invalid authentication action.",
                                    "Hành động xác thực không hợp lệ."},
    [FSP_MSG_VAL_EMPTY_HOST] = {"Please enter the server address (IP or hostname).",
                                "Vui lòng nhập địa chỉ máy chủ (IP hoặc tên miền)."},
    [FSP_MSG_VAL_SPACE_HOST] = {"Server address must not contain spaces.",
                                "Địa chỉ máy chủ không được chứa khoảng trắng."},
    [FSP_MSG_VAL_EMPTY_PORT] = {"Please enter a port number (1 - 65535).",
                                "Vui lòng nhập số cổng (1 - 65535)."},
    [FSP_MSG_VAL_BAD_PORT] = {"Port must be an integer between 1 and 65535.",
                              "Cổng kết nối phải là số nguyên từ 1 đến 65535."},
    [FSP_MSG_VAL_EMPTY_USER] = {"Please enter your username.", "Vui lòng nhập tên đăng nhập."},
    [FSP_MSG_VAL_BAD_REG_USER] =
        {"Username must be 3-32 characters (letters, digits, or '_').",
         "Tên đăng ký phải dài 3-32 ký tự và chỉ gồm chữ cái, số hoặc '_'."},
    [FSP_MSG_VAL_EMPTY_PASS] = {"Please enter your password.", "Vui lòng nhập mật khẩu."},
    [FSP_MSG_VAL_BAD_REG_PASS] = {"Password must be 6 to 128 characters long.",
                                  "Mật khẩu đăng ký phải dài từ 6 đến 128 ký tự."},
    [FSP_MSG_VAL_LONG_PASS] = {"Password exceeds the maximum allowed length.",
                               "Mật khẩu vượt quá độ dài tối đa cho phép."},

    [FSP_MSG_MAIN_WIN_TITLE] = {"FSP Client - File Manager", "FSP Client - Quản lý tệp"},
    [FSP_MSG_NOT_CONNECTED] = {"Not connected", "Chưa kết nối"},
    [FSP_MSG_CONNECTED_HEADER_FMT] = {"Connected: %s@%s:%u   |   Remote CWD: %s",
                                      "Đã kết nối: %s@%s:%u   |   Thư mục máy chủ: %s"},
    [FSP_MSG_CONNECTED_LOG_FMT] = {"> Connected to %s@%s:%u", "> Đã kết nối tới %s@%s:%u"},
    [FSP_MSG_BTN_SEARCH] = {"Search", "Tìm kiếm"},
    [FSP_MSG_BTN_REFRESH] = {"Refresh", "Làm mới"},
    [FSP_MSG_BTN_LOGOUT] = {"Sign Out", "Đăng xuất"},
    [FSP_MSG_FRAME_LOG] = {"COMMAND LOG", "NHẬT KÝ LỆNH"},
    [FSP_MSG_LBL_LOCAL] = {"LOCAL:", "CỤC BỘ:"},
    [FSP_MSG_LBL_REMOTE] = {"REMOTE:", "MÁY CHỦ:"},
    [FSP_MSG_BTN_HOME] = {"Home", "Cá nhân"},
    [FSP_MSG_BTN_GROUP] = {"Group", "Nhóm"},
    [FSP_MSG_COL_NAME] = {"Name", "Tên"},
    [FSP_MSG_COL_SIZE] = {"Size", "Kích thước"},
    [FSP_MSG_COL_PERM] = {"Permissions", "Quyền"},
    [FSP_MSG_COL_LEVEL] = {"Sharing", "Mức"},
    [FSP_MSG_BTN_UPLOAD] = {"Upload →", "Tải lên →"},
    [FSP_MSG_BTN_DOWNLOAD] = {"← Download", "← Tải về"},
    [FSP_MSG_BTN_MKDIR] = {"New Folder", "Thư mục mới"},
    [FSP_MSG_BTN_RENAME] = {"Rename", "Đổi tên"},
    [FSP_MSG_BTN_COPY] = {"Copy", "Sao chép"},
    [FSP_MSG_BTN_MOVE] = {"Move", "Di chuyển"},
    [FSP_MSG_BTN_DELETE] = {"Delete", "Xóa"},
    [FSP_MSG_BTN_PERM] = {"Permissions", "Quyền"},
    [FSP_MSG_FRAME_QUEUE] = {"TRANSFER QUEUE", "HÀNG ĐỢI TRUYỀN TẢI"},
    [FSP_MSG_COL_DIR] = {"Dir", "Hướng"},
    [FSP_MSG_COL_PROGRESS] = {"Progress", "Tiến trình"},
    [FSP_MSG_COL_STATUS] = {"Status", "Trạng thái"},
    [FSP_MSG_DIR_UP] = {"↑ Upload", "↑ Tải lên"},
    [FSP_MSG_DIR_DOWN] = {"↓ Download", "↓ Tải về"},

    [FSP_MSG_LVL_PRIVATE] = {"PRV", "RIÊNG TƯ"},
    [FSP_MSG_LVL_SHARED] = {"SHR", "CHIA SẺ"},
    [FSP_MSG_LVL_PUBLIC] = {"PUB", "CÔNG KHAI"},

    [FSP_MSG_LOG_LIST_OK_FMT] = {"> %s %s ... %d OK (%zu items)", "> %s %s ... %d OK (%zu mục)"},
    [FSP_MSG_LOG_SEARCH_OK_FMT] = {"> %s ... %d OK (%zu results)", "> %s ... %d OK (%zu kết quả)"},
    [FSP_MSG_LOG_DL_DIR_SKIP_FMT] = {"> %s ... %d OK (skipped %zu unauthorized items)",
                                     "> %s ... %d OK (bỏ qua %zu mục thiếu quyền)"},
    [FSP_MSG_LOG_OK_FMT] = {"> %s ... %d OK", "> %s ... %d OK"},
    [FSP_MSG_LOG_ERR_FMT] = {"> %s ... Error (%d): %s", "> %s ... Lỗi (%d): %s"},
    [FSP_MSG_Q_WAITING] = {"Waiting...", "Đang chờ..."},
    [FSP_MSG_Q_TRANSFERRING_BYTES_FMT] = {"Transferring (%s / %s)", "Đang truyền (%s / %s)"},
    [FSP_MSG_Q_TRANSFERRING_PCT_FMT] = {"Transferring (%d%%)", "Đang truyền (%d%%)"},
    [FSP_MSG_Q_DONE] = {"Completed", "Thành công"},
    [FSP_MSG_Q_DONE_SKIPPED_FMT] = {"Completed (skipped %zu items)", "Thành công (bỏ qua %zu mục)"},
    [FSP_MSG_Q_FAILED_FMT] = {"Error: %s", "Lỗi: %s"},

    [FSP_MSG_DLG_ERROR_TITLE] = {"Error", "Lỗi"},
    [FSP_MSG_DLG_NOTICE_TITLE] = {"Notice", "Thông báo"},
    [FSP_MSG_DLG_BUSY_TITLE] = {"Busy", "Đang bận"},
    [FSP_MSG_DLG_BUSY_TRANSFER] = {"Another transfer operation is in progress. Please wait.",
                                   "Đang có thao tác truyền tệp khác, vui lòng chờ hoàn tất."},
    [FSP_MSG_DLG_LOCAL_DIR_ERR_TITLE] = {"Local Path Error", "Lỗi đường dẫn cục bộ"},
    [FSP_MSG_DLG_LOCAL_DIR_ERR] = {"The local directory does not exist or cannot be accessed.",
                                   "Thư mục cục bộ không tồn tại hoặc không thể truy cập."},
    [FSP_MSG_DLG_SELECT_UPLOAD] = {"Please select a file or folder in the Local pane to upload.",
                                   "Vui lòng chọn một tệp hoặc thư mục ở ngăn Cục bộ để tải lên."},
    [FSP_MSG_DLG_SELECT_DOWNLOAD] =
        {"Please select a file or folder in the Remote pane to download.",
         "Vui lòng chọn một tệp hoặc thư mục ở ngăn Máy chủ để tải về."},
    [FSP_MSG_DLG_MKDIR_TITLE] = {"Create New Folder", "Tạo thư mục mới"},
    [FSP_MSG_DLG_MKDIR_PROMPT] = {"Enter new folder name:", "Nhập tên thư mục mới:"},
    [FSP_MSG_DLG_RENAME_TITLE] = {"Rename", "Đổi tên"},
    [FSP_MSG_DLG_RENAME_PROMPT] = {"Enter new name:", "Nhập tên mới:"},
    [FSP_MSG_DLG_SELECT_RENAME] = {"Please select an item to rename in the Remote pane.",
                                   "Vui lòng chọn mục cần đổi tên ở ngăn Máy chủ."},
    [FSP_MSG_DLG_COPY_TITLE] = {"Copy", "Sao chép"},
    [FSP_MSG_DLG_COPY_PROMPT] = {"Enter destination path (e.g. /home/user/folder/name):",
                                 "Nhập đường dẫn đích (VD: /home/user/folder/ten):"},
    [FSP_MSG_DLG_SELECT_COPY] = {"Please select an item to copy in the Remote pane.",
                                 "Vui lòng chọn mục cần sao chép ở ngăn Máy chủ."},
    [FSP_MSG_DLG_MOVE_TITLE] = {"Move", "Di chuyển"},
    [FSP_MSG_DLG_MOVE_PROMPT] = {"Enter destination path (e.g. /home/user/folder/name):",
                                 "Nhập đường dẫn đích (VD: /home/user/folder/ten):"},
    [FSP_MSG_DLG_SELECT_MOVE] = {"Please select an item to move in the Remote pane.",
                                 "Vui lòng chọn mục cần di chuyển ở ngăn Máy chủ."},
    [FSP_MSG_PICKER_COPY_TITLE] = {"Copy to...", "Sao chép tới..."},
    [FSP_MSG_PICKER_MOVE_TITLE] = {"Move to...", "Di chuyển tới..."},
    [FSP_MSG_PICKER_HEADER_FMT] = {"Item: %s", "Mục đang chọn: %s"},
    [FSP_MSG_PICKER_LBL_TREE] = {"Select destination folder:", "Chọn thư mục đích:"},
    [FSP_MSG_PICKER_ROOT_HOME_FMT] = {"Home (%s)", "Cá nhân (%s)"},
    [FSP_MSG_PICKER_ROOT_SERVER] = {"Server Root (/)", "Thư mục gốc (/)"},
    [FSP_MSG_PICKER_LOADING] = {"Loading...", "Đang tải..."},
    [FSP_MSG_PICKER_LBL_DEST] = {"Destination:", "Thư mục đích:"},
    [FSP_MSG_PICKER_LBL_NAME] = {"Name:", "Tên mới:"},
    [FSP_MSG_PICKER_BTN_NEW_FOLDER] = {"+ New Folder", "+ Thư mục mới"},
    [FSP_MSG_PICKER_BTN_COPY_HERE] = {"Copy Here", "Sao chép vào đây"},
    [FSP_MSG_PICKER_BTN_MOVE_HERE] = {"Move Here", "Di chuyển vào đây"},
    [FSP_MSG_PICKER_ERR_NAME] =
        {"Please enter a valid name (no '/', '\\', '.', '..', or '.part').",
         "Vui lòng nhập tên hợp lệ (không chứa '/', '\\', '.', '..' hoặc đuôi '.part')."},
    [FSP_MSG_PICKER_ERR_SUBTREE] =
        {"Cannot copy or move a folder into itself or its subfolder.",
         "Không thể sao chép hoặc di chuyển thư mục vào chính nó hoặc thư mục con."},
    [FSP_MSG_PICKER_ERR_SAME_LOC] = {"This item is already at the selected destination.",
                                     "Mục này đã nằm đúng tại đường dẫn đích đã chọn."},
    [FSP_MSG_CONFLICT_TITLE] = {"Duplicate Name", "Trùng tên tệp / thư mục"},
    [FSP_MSG_CONFLICT_MSG_FMT] = {"'%s' already exists in '%s'.\nHow would you like to proceed?",
                                  "'%s' đã tồn tại trong '%s'.\nBạn muốn xử lý như thế nào?"},
    [FSP_MSG_CONFLICT_MSG_SAME_FMT] =
        {"'%s' already exists here (same source and destination).\nCreate a copy with an automatic "
         "suffix?",
         "'%s' đã tồn tại tại đây (trùng nguồn và đích).\nTạo bản sao khác tên với hậu tố tự "
         "động?"},
    [FSP_MSG_CONFLICT_BTN_RENAME] = {"Keep Both (Auto-rename)", "Tạo bản sao khác tên"},
    [FSP_MSG_CONFLICT_BTN_OVERWRITE] = {"Overwrite", "Ghi đè"},
    [FSP_MSG_DLG_DELETE_TITLE] = {"Confirm Delete", "Xác nhận xóa"},
    [FSP_MSG_DLG_DELETE_CONFIRM_FMT] = {"Are you sure you want to delete '%s'?",
                                        "Bạn có chắc chắn muốn xóa '%s'?"},
    [FSP_MSG_DLG_SELECT_DELETE] = {"Please select an item to delete in the Remote pane.",
                                   "Vui lòng chọn mục cần xóa ở ngăn Máy chủ."},
    [FSP_MSG_DLG_SELECT_PERM] =
        {"Please select a file or folder in the Remote pane to view/edit permissions.",
         "Vui lòng chọn tệp hoặc thư mục ở ngăn Máy chủ để xem/đặt quyền."},
    [FSP_MSG_DLG_NET_UPLOAD_ERR] = {"Unable to send upload request to the network thread.",
                                    "Không thể gửi yêu cầu tải lên tới luồng mạng."},
    [FSP_MSG_DLG_NET_DOWNLOAD_ERR] = {"Unable to send download request to the network thread.",
                                      "Không thể gửi yêu cầu tải về tới luồng mạng."},
    [FSP_MSG_DLG_NET_MKDIR_ERR] = {"Unable to send folder creation request.",
                                   "Không thể gửi yêu cầu tạo thư mục."},
    [FSP_MSG_DLG_NET_RENAME_ERR] = {"Unable to send rename request.",
                                    "Không thể gửi yêu cầu đổi tên."},
    [FSP_MSG_DLG_NET_COPY_ERR] = {"Unable to send copy request.",
                                  "Không thể gửi yêu cầu sao chép."},
    [FSP_MSG_DLG_NET_MOVE_ERR] = {"Unable to send move request.",
                                  "Không thể gửi yêu cầu di chuyển."},
    [FSP_MSG_DLG_NET_DELETE_ERR] = {"Unable to send delete request.", "Không thể gửi yêu cầu xóa."},
    [FSP_MSG_DLG_NET_PERM_GET_ERR] = {"Unable to send permission lookup request.",
                                      "Không thể gửi yêu cầu xem phân quyền."},
    [FSP_MSG_DLG_PERM_GET_ERR_TITLE] = {"Permission Lookup Error", "Lỗi xem phân quyền"},
    [FSP_MSG_DLG_OP_FAILED_TITLE] = {"Operation Failed", "Thao tác thất bại"},

    [FSP_MSG_PERM_TITLE] = {"Permissions & Sharing", "Phân quyền & Chia sẻ"},
    [FSP_MSG_PERM_HEADER_OWNER_FMT] = {"Path: %s   (Owner: %s)",
                                       "Đường dẫn: %s   (Chủ sở hữu: %s)"},
    [FSP_MSG_PERM_HEADER_ID_FMT] = {"Path: %s   (Owner ID: %u)",
                                    "Đường dẫn: %s   (Mã chủ sở hữu: %u)"},
    [FSP_MSG_PERM_COL_READ] = {"Read (r)", "Đọc (r)"},
    [FSP_MSG_PERM_COL_WRITE] = {"Write (w)", "Ghi (w)"},
    [FSP_MSG_PERM_COL_SHARE] = {"Share (s)", "Chia sẻ (s)"},
    [FSP_MSG_PERM_ROW_OWNER] = {"Owner", "Chủ sở hữu"},
    [FSP_MSG_PERM_ROW_GROUP] = {"Group", "Nhóm"},
    [FSP_MSG_PERM_ROW_OTHERS] = {"Others", "Người khác"},
    [FSP_MSG_PERM_LBL_LEVEL] = {"Sharing level:", "Mức chia sẻ:"},
    [FSP_MSG_PERM_RB_PRIVATE] = {"Private", "Riêng tư"},
    [FSP_MSG_PERM_RB_SHARED] = {"Shared", "Chia sẻ"},
    [FSP_MSG_PERM_RB_PUBLIC] = {"Public", "Công khai"},
    [FSP_MSG_PERM_LBL_SHARE_LIST] = {"Shared with (when level is Shared):",
                                     "Chia sẻ đích danh (khi chọn mức Chia sẻ):"},
    [FSP_MSG_PERM_COL_USER] = {"User", "Người dùng"},
    [FSP_MSG_PERM_COL_RIGHTS] = {"Rights", "Quyền"},
    [FSP_MSG_PERM_BTN_ADD] = {"Add", "Thêm"},
    [FSP_MSG_PERM_BTN_REMOVE] = {"Remove", "Xóa"},
    [FSP_MSG_PERM_CHK_RECURSIVE] = {"Apply recursively to all contents inside folder",
                                    "Áp dụng cho toàn bộ bên trong thư mục"},
    [FSP_MSG_PERM_HINT_OWNER] = {"Owner always has Read & Share; toggle Write for read-only.",
                                 "Chủ sở hữu luôn có Đọc & Chia sẻ; tắt Ghi để đặt chỉ đọc."},
    [FSP_MSG_PERM_HINT_GROUP] =
        {"Group bits apply to same-group members when Shared or Public.",
         "Quyền Nhóm áp dụng cho thành viên cùng nhóm khi chọn Chia sẻ / Công khai."},
    [FSP_MSG_PERM_HINT_OTHERS] =
        {"Others access is controlled by Sharing Level (Public = read-only) or Share list.",
         "Người ngoài được điều khiển qua Mức chia sẻ (Công khai = chỉ đọc) hoặc Danh sách chia "
         "sẻ."},
    [FSP_MSG_PERM_CHK_READONLY] = {"Read-only protection (lock edit/delete by owner)",
                                   "Bảo vệ chỉ đọc (chặn tự sửa hoặc xóa nhầm)"},
    [FSP_MSG_PERM_DESC_PRIVATE] = {"Only you (the owner) can access this item.",
                                   "Chỉ mình bạn (chủ sở hữu) mới truy cập được mục này."},
    [FSP_MSG_PERM_DESC_SHARED] = {"Only people added to the list below can access this item.",
                                  "Chỉ những người trong danh sách bên dưới mới truy cập được."},
    [FSP_MSG_PERM_DESC_PUBLIC] =
        {"Anyone signed in on this server can view and download (read-only).",
         "Mọi người dùng trên máy chủ đều xem và tải về được (chỉ đọc)."},
    [FSP_MSG_PERM_ROLE_VIEWER] = {"Viewer (Read)", "Người xem (Đọc)"},
    [FSP_MSG_PERM_ROLE_EDITOR] = {"Editor (Read & Write)", "Người chỉnh sửa (Đọc & Ghi)"},
    [FSP_MSG_PERM_ROLE_MANAGER] = {"Manager (Full)", "Quản lý (Đầy đủ)"},
    [FSP_MSG_PERM_BTN_SAVE] = {"Save", "Lưu"},
    [FSP_MSG_PERM_BTN_CANCEL] = {"Cancel", "Hủy"},
    [FSP_MSG_PERM_ERR_TITLE] = {"Permission Error", "Lỗi phân quyền"},
    [FSP_MSG_PERM_MISSING_INFO_TITLE] = {"Missing Information", "Thiếu thông tin"},
    [FSP_MSG_PERM_MISSING_USER] = {"Please enter a username to share with.",
                                   "Vui lòng nhập tên đăng nhập cần chia sẻ."},
    [FSP_MSG_PERM_MISSING_MASK_TITLE] = {"Missing Rights", "Thiếu quyền"},
    [FSP_MSG_PERM_MISSING_MASK] = {"Please select at least one permission (r, w, or s).",
                                   "Vui lòng chọn ít nhất một quyền (r, w hoặc s)."},
    [FSP_MSG_PERM_NO_SEL_TITLE] = {"No User Selected", "Chưa chọn người dùng"},
    [FSP_MSG_PERM_NO_SEL_REMOVE] = {"Please select a user in the share list to remove.",
                                    "Vui lòng chọn một người dùng trong danh sách chia sẻ để xóa."},
    [FSP_MSG_PERM_SEND_SAVE_ERR] = {"Unable to send permission update request.",
                                    "Không thể gửi yêu cầu cập nhật phân quyền."},
    [FSP_MSG_PERM_SEND_ADD_ERR] = {"Unable to send share grant request.",
                                   "Không thể gửi yêu cầu chia sẻ."},
    [FSP_MSG_PERM_SEND_REMOVE_ERR] = {"Unable to send share revoke request.",
                                      "Không thể gửi yêu cầu thu hồi chia sẻ."},

    [FSP_MSG_SEARCH_TITLE] = {"Search Files", "Tìm kiếm tệp"},
    [FSP_MSG_SEARCH_LBL_KW] = {"Keyword:", "Từ khóa:"},
    [FSP_MSG_SEARCH_LBL_EXT] = {"Ext:", "Đuôi:"},
    [FSP_MSG_SEARCH_BTN_FIND] = {"Find", "Tìm"},
    [FSP_MSG_SEARCH_COL_PATH] = {"Path", "Đường dẫn"},
    [FSP_MSG_SEARCH_COL_SIZE] = {"Size", "Kích thước"},
    [FSP_MSG_SEARCH_COL_OWNER] = {"Owner", "Chủ sở hữu"},
    [FSP_MSG_SEARCH_BTN_DOWNLOAD] = {"Download Selected", "Tải về mục đã chọn"},
    [FSP_MSG_SEARCH_BTN_CLOSE] = {"Close", "Đóng"},
    [FSP_MSG_SEARCH_MISSING_TITLE] = {"Missing Criteria", "Thiếu điều kiện"},
    [FSP_MSG_SEARCH_MISSING_INPUT] = {"Please enter a keyword or file extension.",
                                      "Vui lòng nhập từ khóa hoặc đuôi tệp."},
    [FSP_MSG_SEARCH_SEND_ERR] = {"Unable to send search request.",
                                 "Không thể gửi yêu cầu tìm kiếm."},
    [FSP_MSG_SEARCH_ERR_TITLE] = {"Search Error", "Lỗi tìm kiếm"},
    [FSP_MSG_SEARCH_NO_RESULTS] = {"No matching readable files found.",
                                   "Không tìm thấy tệp nào khớp và có quyền đọc."},
    [FSP_MSG_SEARCH_COUNT_FMT] = {"Found %zu results.", "Tìm thấy %zu kết quả."},
    [FSP_MSG_SEARCH_NO_SEL] = {"Please select a result row to download.",
                               "Vui lòng chọn một dòng kết quả để tải về."},

    [FSP_MSG_BTN_OK] = {"OK", "Đồng ý"},

    [FSP_MSG_CLI_USAGE_FMT] = {"Usage: %s [host [port]] [--host <host>] [--port <port>] [--backup "
                               "<host:port>] [--lang en|vi]\n",
                               "Sử dụng: %s [host [port]] [--host <host>] [--port <port>] "
                               "[--backup <host:port>] [--lang en|vi]\n"},
    [FSP_MSG_CLI_BAD_PORT] = {"[Error] Invalid port number\n", "[Lỗi] Cổng không hợp lệ\n"},
    [FSP_MSG_CLI_BAD_ARG_FMT] = {"[Error] Invalid argument: %s\n",
                                 "[Lỗi] Tham số không hợp lệ: %s\n"},
    [FSP_MSG_CLI_BAD_LANG_FMT] = {"[Error] Invalid language '%s' (use 'en' or 'vi')\n",
                                  "[Lỗi] Ngôn ngữ không hợp lệ '%s' (dùng 'en' hoặc 'vi')\n"},
    [FSP_MSG_CLI_CONNECT_FAIL] = {"Unable to connect to server", "Không thể kết nối tới máy chủ"},
    [FSP_MSG_CLI_BANNER_FMT] =
        {"Connected to FSP server %s:%u. Type 'help' to list commands.\n",
         "Đã kết nối tới máy chủ FSP %s:%u. Gõ 'help' để xem danh sách lệnh.\n"},
    [FSP_MSG_CLI_HELP] =
        {"FSP CLI Commands:\n"
         "  register <user> <pass>             Register a new account\n"
         "  login <user> <pass>                Sign in\n"
         "  logout                             Sign out\n"
         "  ping                               Check connection (PING/PONG)\n"
         "  pwd                                Print current remote directory\n"
         "  cd <path>                          Change remote directory\n"
         "  ls [path]                          List directory contents\n"
         "  mkdir <path>                       Create a new directory\n"
         "  rm <path>                          Delete file or empty directory\n"
         "  mv [-f|-r] <src> <name|dest>       Rename/move (-f overwrite, -r auto-rename)\n"
         "  cp [-f|-r] <src> <dest>            Copy on server (-f overwrite, -r auto-rename)\n"
         "  put <local_path> <remote_path>     Upload file (64KB/chunk)\n"
         "  get <remote_path> <local_path>     Download file\n"
         "  putdir <local_dir> <remote_dir>    Upload directory\n"
         "  getdir <remote_dir> <local_dir>    Download directory\n"
         "  find <keyword> [ext]               Search files by name/extension\n"
         "  chmod <path> <mode> [level] [-R]   Update mode/level (e.g. 0644 PUBLIC -R)\n"
         "  share <path> <user> <rws> [-R]     Grant user ACL share rights\n"
         "  unshare <path> <user> [-R]         Revoke user ACL share rights\n"
         "  getperm <path>                     Show permissions and share list\n"
         "  lang [en|vi]                       Get or switch CLI language\n"
         "  help                               Show this help\n"
         "  quit | exit                        Exit CLI\n",
         "Danh sách lệnh FSP CLI:\n"
         "  register <user> <pass>             Đăng ký tài khoản mới\n"
         "  login <user> <pass>                Đăng nhập\n"
         "  logout                             Đăng xuất\n"
         "  ping                               Kiểm tra kết nối (PING/PONG)\n"
         "  pwd                                Hiển thị thư mục hiện tại\n"
         "  cd <path>                          Đổi thư mục hiện tại\n"
         "  ls [path]                          Liệt kê thư mục\n"
         "  mkdir <path>                       Tạo thư mục mới\n"
         "  rm <path>                          Xóa tệp hoặc thư mục rỗng\n"
         "  mv [-f|-r] <nguon> <ten|dich>      Đổi tên/di chuyển (-f ghi đè, -r thêm hậu tố)\n"
         "  cp [-f|-r] <nguon> <dich>          Sao chép trên máy chủ (-f ghi đè, -r thêm hậu tố)\n"
         "  put <local_path> <remote_path>     Tải tệp lên máy chủ (64 KB/khối)\n"
         "  get <remote_path> <local_path>     Tải tệp từ máy chủ về máy\n"
         "  putdir <local_dir> <remote_dir>    Tải thư mục lên máy chủ\n"
         "  getdir <remote_dir> <local_dir>    Tải thư mục từ máy chủ về máy\n"
         "  find <keyword> [ext]               Tìm kiếm tệp theo tên/đuôi\n"
         "  chmod <path> <mode> [level] [-R]   Đổi quyền (VD: 0644 PUBLIC -R)\n"
         "  share <path> <user> <rws> [-R]     Cấp quyền chia sẻ đích danh\n"
         "  unshare <path> <user> [-R]         Thu hồi quyền chia sẻ đích danh\n"
         "  getperm <path>                     Xem quyền của tệp/thư mục\n"
         "  lang [en|vi]                       Xem hoặc đổi ngôn ngữ CLI\n"
         "  help                               Hiển thị hướng dẫn này\n"
         "  quit | exit                        Thoát CLI\n"},
    [FSP_MSG_CLI_SYNTAX_ERR] = {"[Syntax Error] Unclosed quote or too many arguments\n",
                                "[Lỗi cú pháp] Ngoặc kép không hợp lệ hoặc quá nhiều tham số\n"},
    [FSP_MSG_CLI_NOT_CONNECTED] = {"[Error] Not connected to FSP server\n",
                                   "[Lỗi] Chưa kết nối tới máy chủ FSP\n"},
    [FSP_MSG_CLI_OOM] = {"[Error] Out of memory\n", "[Lỗi] Không đủ bộ nhớ\n"},
    [FSP_MSG_CLI_NO_RESULTS] = {"(No results found)\n", "(Không tìm thấy kết quả)\n"},
    [FSP_MSG_CLI_BAD_CMD_FMT] =
        {"[Error] Invalid command or missing arguments: '%s'. Type 'help' for usage.\n",
         "[Lỗi] Lệnh không hợp lệ hoặc thiếu tham số: '%s'. Gõ 'help' để xem cú pháp.\n"},
    [FSP_MSG_CLI_NET_ERR_FMT] = {"[Network Error] Disconnected or I/O failure (%d)\n",
                                 "[Lỗi mạng] Mất kết nối hoặc lỗi I/O (%d)\n"},
    [FSP_MSG_CLI_ERR_PREFIX_FMT] = {"[Error %d] %s\n", "[Lỗi %d] %s\n"},
    [FSP_MSG_CLI_ERR_GENERIC_FMT] = {"[Error %d] Request failed\n", "[Lỗi %d] Yêu cầu thất bại\n"},
    [FSP_MSG_CLI_REG_OK_FMT] = {"Registered successfully (%s)\n", "Đăng ký thành công (%s)\n"},
    [FSP_MSG_CLI_LOGIN_OK_FMT] = {"Signed in successfully (%s)\n", "Đăng nhập thành công (%s)\n"},
    [FSP_MSG_CLI_LOGOUT_OK] = {"Signed out\n", "Đã đăng xuất\n"},
    [FSP_MSG_CLI_CD_OK_FMT] = {"Current directory: %s\n", "Thư mục hiện tại: %s\n"},
    [FSP_MSG_CLI_MKDIR_OK_FMT] = {"Created directory: %s\n", "Đã tạo thư mục: %s\n"},
    [FSP_MSG_CLI_RM_OK_FMT] = {"Deleted: %s\n", "Đã xóa: %s\n"},
    [FSP_MSG_CLI_MV_OK_FMT] = {"Renamed: %s -> %s\n", "Đã đổi tên: %s -> %s\n"},
    [FSP_MSG_CLI_MOVE_OK_FMT] = {"Moved: %s -> %s\n", "Đã di chuyển: %s -> %s\n"},
    [FSP_MSG_CLI_CP_OK_FMT] = {"Copied: %s -> %s (copied=%zu, skipped=%zu)\n",
                               "Đã sao chép: %s -> %s (đã chép=%zu, bỏ qua=%zu)\n"},
    [FSP_MSG_CLI_PUT_OK_FMT] = {"Uploaded successfully: %s\n", "Tải lên thành công: %s\n"},
    [FSP_MSG_CLI_GET_OK_FMT] = {"Downloaded successfully: %s\n", "Tải về thành công: %s\n"},
    [FSP_MSG_CLI_PUTDIR_OK_FMT] = {"Uploaded folder successfully: %s\n",
                                   "Tải thư mục lên thành công: %s\n"},
    [FSP_MSG_CLI_GETDIR_OK_FMT] =
        {"Downloaded folder successfully: %s (skipped %zu unauthorized items)\n",
         "Tải thư mục về thành công: %s (bỏ qua %zu mục không có quyền)\n"},
    [FSP_MSG_CLI_CHMOD_OK_FMT] = {"Updated permissions: %s (%s %s)\n",
                                  "Đã cập nhật quyền thành công: %s (%s %s)\n"},
    [FSP_MSG_CLI_SHARE_USAGE] = {"[Error] Usage: share <path> <user> <rws|1..7> [-R]\n",
                                 "[Lỗi] Cú pháp: share <path> <user> <rws|1..7> [-R]\n"},
    [FSP_MSG_CLI_SHARE_OK_FMT] = {"Shared %s with %s (mask=%u)\n",
                                  "Đã chia sẻ %s với %s (quyền=%u)\n"},
    [FSP_MSG_CLI_UNSHARE_USAGE] = {"[Error] Usage: unshare <path> <user> [-R]\n",
                                   "[Lỗi] Cú pháp: unshare <path> <user> [-R]\n"},
    [FSP_MSG_CLI_UNSHARE_OK_FMT] = {"Revoked share on %s from %s\n",
                                    "Đã thu hồi chia sẻ %s của %s\n"},
    [FSP_MSG_CLI_LANG_SET_FMT] = {"CLI language set to: %s\n", "Đã đổi ngôn ngữ CLI sang: %s\n"},
    [FSP_MSG_CLI_LANG_CUR_FMT] = {"Current CLI language: %s\n", "Ngôn ngữ CLI hiện tại: %s\n"},
    [FSP_MSG_CLI_BAD_BACKUP_FMT] =
        {"[Error] Invalid --backup endpoint '%s' (expected host:port)\n",
         "[Lỗi] Địa chỉ --backup không hợp lệ '%s' (đúng dạng host:port)\n"},

    [FSP_MSG_CONN_RECONNECTING_HEADER_FMT] = {"Reconnecting (%u/%u) to %s:%u...",
                                              "Đang kết nối lại (%u/%u) tới %s:%u..."},
    [FSP_MSG_CONN_RECONNECTING_LOG_FMT] = {"> RECONNECT (%u/%u) %s:%u ...",
                                           "> RECONNECT (%u/%u) %s:%u ..."},
    [FSP_MSG_CONN_RECONNECTED_LOG_FMT] = {"> RECONNECTED to %s:%u (CWD: %s)",
                                          "> Đã kết nối lại tới %s:%u (Thư mục: %s)"},
    [FSP_MSG_CONN_DISCONNECTED_ERR] =
        {"Connection lost and automatic reconnect failed. Please sign in again.",
         "Mất kết nối và tự động kết nối lại thất bại. Vui lòng đăng nhập lại."},
    [FSP_MSG_CONN_AUTH_FAILED_ERR] =
        {"Automatic re-authentication failed (401). Please sign in again.",
         "Xác thực lại tự động thất bại (401). Vui lòng đăng nhập lại."},
};

static bool contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || needle[0] == '\0')
        return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] != '\0' &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            ++i;
        }
        if (i == nlen)
            return true;
    }
    return false;
}

const char *fsp_i18n_tr(fsp_lang_t lang, fsp_msg_id_t id) {
    if ((int)id < 0 || id >= FSP_MSG_COUNT)
        return "";
    return (lang == FSP_LANG_VI) ? g_dict[id].vi : g_dict[id].en;
}

size_t fsp_i18n_count(void) {
    return (size_t)FSP_MSG_COUNT;
}

const char *fsp_i18n_lang_code(fsp_lang_t lang) {
    return (lang == FSP_LANG_VI) ? "vi" : "en";
}

int fsp_i18n_parse_lang(const char *code, fsp_lang_t *out_lang) {
    if (!code || !out_lang)
        return -1;
    if ((tolower((unsigned char)code[0]) == 'e' && tolower((unsigned char)code[1]) == 'n' &&
         code[2] == '\0') ||
        contains_ci(code, "english")) {
        *out_lang = FSP_LANG_EN;
        return 0;
    }
    if ((tolower((unsigned char)code[0]) == 'v' && tolower((unsigned char)code[1]) == 'i' &&
         code[2] == '\0') ||
        contains_ci(code, "viet")) {
        *out_lang = FSP_LANG_VI;
        return 0;
    }
    return -1;
}

void fsp_i18n_format_error(fsp_lang_t lang, fsp_err_ctx_t op_ctx, int status,
                           const char *raw_detail, char *out, size_t out_size) {
    if (!out || out_size == 0)
        return;

    bool vi = (lang == FSP_LANG_VI);

    if (op_ctx == FSP_ERR_CTX_CONNECT) {
        snprintf(out, out_size, "%s",
                 vi ? "Không thể kết nối tới máy chủ. Vui lòng kiểm tra địa chỉ IP, cổng và trạng "
                      "thái máy chủ."
                    : "Unable to connect to the server. Please check the IP address, port, and "
                      "server status.");
        return;
    }

    if (op_ctx == FSP_ERR_CTX_LOGIN) {
        if (status == 401) {
            if (contains_ci(raw_detail, "tam khoa") || contains_ci(raw_detail, "khoa") ||
                contains_ci(raw_detail, "lock")) {
                snprintf(
                    out, out_size, "%s",
                    vi ? "Tài khoản bị tạm khóa 5 phút do đăng nhập sai quá 5 lần."
                       : "Account temporarily locked for 5 minutes after 5 failed login attempts.");
            } else {
                snprintf(
                    out, out_size, "%s",
                    vi ? "Sai tên đăng nhập hoặc mật khẩu." : "Incorrect username or password.");
            }
            return;
        }
        if (status == 400) {
            snprintf(out, out_size, "%s",
                     vi ? "Thiếu hoặc sai định dạng tên đăng nhập / mật khẩu."
                        : "Missing or invalid username/password format.");
            return;
        }
        if (status == 409) {
            snprintf(
                out, out_size, "%s",
                vi ? "Tài khoản đã đạt giới hạn phiên đăng nhập đồng thời (409). Vui lòng đăng "
                     "xuất bớt thiết bị hoặc cửa sổ khác."
                   : "Maximum concurrent sessions reached for this account (409). Please sign out "
                     "from another window or device.");
            return;
        }
        if (status < 0) {
            snprintf(out, out_size, "%s",
                     vi ? "Mất kết nối tới máy chủ khi đang đăng nhập."
                        : "Lost connection to the server while signing in.");
            return;
        }
    }

    if (op_ctx == FSP_ERR_CTX_REGISTER) {
        if (status == 409) {
            snprintf(out, out_size, "%s",
                     vi ? "Tên đăng nhập đã tồn tại. Vui lòng chọn tên khác."
                        : "Username already exists. Please choose another one.");
            return;
        }
        if (status == 400) {
            snprintf(out, out_size, "%s",
                     vi ? "Thông tin đăng ký không hợp lệ (tên 3-32 ký tự chữ/số/_, mật khẩu 6-128 "
                          "ký tự)."
                        : "Invalid registration details (username: 3-32 alphanumeric/'_' chars; "
                          "password: 6-128 chars).");
            return;
        }
        if (status == 500) {
            snprintf(out, out_size, "%s",
                     vi ? "Lỗi máy chủ khi tạo tài khoản mới."
                        : "Server error while creating the new account.");
            return;
        }
        if (status < 0) {
            snprintf(out, out_size, "%s",
                     vi ? "Mất kết nối tới máy chủ khi đang đăng ký."
                        : "Lost connection to the server while registering.");
            return;
        }
    }

    if (op_ctx == FSP_ERR_CTX_PERM) {
        if (status == 403) {
            snprintf(out, out_size, "%s",
                     vi ? "Không có quyền thay đổi/xem phân quyền mục này (403)."
                        : "You do not have permission to view or modify permissions for this item "
                          "(403).");
            return;
        }
        if (status == 404) {
            if (contains_ci(raw_detail, "nguoi dung") || contains_ci(raw_detail, "user")) {
                snprintf(out, out_size, "%s",
                         vi ? "Không tìm thấy người dùng được chỉ định (404)."
                            : "Target user was not found (404).");
            } else {
                snprintf(out, out_size, "%s",
                         vi ? "Không tìm thấy tệp hoặc thư mục (404)."
                            : "File or folder was not found (404).");
            }
            return;
        }
        if (status == 413) {
            snprintf(out, out_size, "%s",
                     vi ? "Danh sách chia sẻ đã đạt giới hạn tối đa 32 người dùng (413)."
                        : "Share list has reached the maximum limit of 32 users (413).");
            return;
        }
    }

    if (op_ctx == FSP_ERR_CTX_TRANSFER) {
        if (status == 400) {
            snprintf(out, out_size, "%s",
                     vi ? "Dữ liệu truyền tải hoặc cấu trúc thư mục không hợp lệ (400)."
                        : "Invalid transfer request, manifest, or corrupted chunk (400).");
            return;
        }
        if (status == 409) {
            snprintf(out, out_size, "%s",
                     vi ? "Tệp hoặc thư mục đích đã tồn tại hoặc đang có thao tác truyền trùng "
                          "đích (409)."
                        : "Target file or folder already exists or another transfer is in progress "
                          "(409).");
            return;
        }
        if (status == 413) {
            snprintf(out, out_size, "%s",
                     vi ? "Danh sách thư mục hoặc kích thước truyền vượt giới hạn cho phép (413)."
                        : "Folder manifest or transfer payload exceeds the allowed limit (413).");
            return;
        }
    }

    if (status < 0) {
        if (contains_ci(raw_detail, "CRC32")) {
            snprintf(out, out_size, "%s",
                     vi ? "Kiểm tra CRC32 thất bại khi truyền tệp."
                        : "CRC32 checksum verification failed during file transfer.");
        } else if (contains_ci(raw_detail, "timeout") || contains_ci(raw_detail, "timed out")) {
            snprintf(out, out_size, "%s",
                     vi ? "Hết thời gian chờ phản hồi từ máy chủ."
                        : "Timed out while waiting for the server.");
        } else if (contains_ci(raw_detail, "memory") || contains_ci(raw_detail, "bo nho")) {
            snprintf(out, out_size, "%s", vi ? "Không đủ bộ nhớ." : "Out of memory.");
        } else if (contains_ci(raw_detail, "local") || contains_ci(raw_detail, ".part") ||
                   contains_ci(raw_detail, "open") || contains_ci(raw_detail, "read") ||
                   contains_ci(raw_detail, "write")) {
            snprintf(out, out_size, "%s",
                     vi ? "Lỗi đọc hoặc ghi tệp cục bộ." : "Local file read/write error.");
        } else if (contains_ci(raw_detail, "connect")) {
            snprintf(out, out_size, "%s",
                     vi ? "Không thể kết nối tới máy chủ." : "Unable to connect to the server.");
        } else {
            snprintf(out, out_size, "%s",
                     vi ? "Mất kết nối máy chủ hoặc lỗi đọc/ghi tệp."
                        : "Lost server connection or I/O error.");
        }
        return;
    }

    switch (status) {
        case 400:
            if (contains_ci(raw_detail, "unknown event")) {
                snprintf(out, out_size, "%s",
                         vi ? "Tính năng này chưa được máy chủ hỗ trợ (400)."
                            : "This feature is not supported by the server yet (400).");
            } else {
                snprintf(out, out_size, "%s",
                         vi ? "Yêu cầu không hợp lệ (400)." : "Invalid request (400).");
            }
            break;
        case 401:
            snprintf(out, out_size, "%s",
                     vi ? "Phiên đăng nhập đã hết hạn (401). Vui lòng đăng nhập lại."
                        : "Session expired or unauthorized (401). Please sign in again.");
            break;
        case 403:
            snprintf(out, out_size, "%s",
                     vi ? "Bạn không có quyền thực hiện thao tác này (403)."
                        : "You do not have permission to perform this operation (403).");
            break;
        case 404:
            snprintf(
                out, out_size, "%s",
                vi ? "Không tìm thấy tệp hoặc thư mục (404)." : "File or folder not found (404).");
            break;
        case 409:
            snprintf(out, out_size, "%s",
                     vi ? "Tệp hoặc thư mục đã tồn tại hoặc thư mục chưa rỗng (409)."
                        : "Target already exists or directory is not empty (409).");
            break;
        case 413:
            snprintf(out, out_size, "%s",
                     vi ? "Kích thước dữ liệu vượt quá giới hạn cho phép (413)."
                        : "Payload size exceeds the allowed limit (413).");
            break;
        case 500:
            snprintf(out, out_size, "%s",
                     vi ? "Lỗi nội bộ máy chủ (500)." : "Internal server error (500).");
            break;
        default:
            snprintf(out, out_size,
                     vi ? "Thao tác thất bại (mã lỗi %d)." : "Operation failed (code %d).", status);
            break;
    }
}
