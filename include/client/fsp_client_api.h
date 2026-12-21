#ifndef FSP_CLIENT_API_H
#define FSP_CLIENT_API_H

/*
 * ============================================================================
 * FSP Client API SDK (Tầng Client API dùng chung cho CLI và GTK GUI - M4)
 * ============================================================================
 * Đóng gói toàn bộ logic gọi mạng qua Wire Protocol (Header 42B + Payload).
 * Giao diện cấp cao này giúp CLI và GUI chỉ cần gọi các hàm C11 đơn giản,
 * không cần tự thao tác với socket thô hay tự parse JSON thủ công.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/Config.h"
#include "common/FSPProtocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Cấu trúc phiên làm việc của Client */
typedef struct {
    int fd;
    bool is_connected;
    bool is_logged_in;
    uint32_t user_id;
    char token[65];
    char username[64];
    char current_dir[512];
    char home_dir[512];
    char group_dir[512];
    char last_error[256];
} fsp_client_t;

/** Một mục trong kết quả DIR_LIST (SDD §3.4) */
typedef struct {
    char name[256];
    bool is_dir;
    uint64_t size;
    int64_t mtime;
    char owner[64];
    uint16_t perm_bits;
    int sharing_level;
} fsp_dir_entry_t;

/** Một mục trong kết quả SEARCH_QUERY (SDD §3.4, tối đa 100 kết quả) */
typedef struct {
    char path[512];
    uint64_t size;
    char owner[64];
} fsp_search_entry_t;

#define FSP_CLIENT_MAX_SHARES 32u

/** Một mục trong danh sách chia sẻ đích danh (PERM_GET) */
typedef struct {
    char username[64];
    uint8_t mask; /* FSP_ACCESS_READ=1 | FSP_ACCESS_WRITE=2 | FSP_ACCESS_SHARE=4 */
} fsp_share_entry_t;

/** Thông tin quyền trả về bởi PERM_GET (khớp SDD §3.4 & UC13) */
typedef struct {
    uint32_t owner_id;
    uint32_t group_id;
    uint16_t perm_bits;
    fsp_sharing_level_t sharing_level;
    bool can_share;
    char owner[64];
    fsp_share_entry_t share_list[FSP_CLIENT_MAX_SHARES];
    size_t share_count;
} fsp_perm_info_t;

/** Một mục trong Manifest của FOLDER_UPLOAD_REQ / FOLDER_DOWNLOAD_REQ */
typedef struct {
    bool is_dir;
    char rel_path[512];
    uint64_t size;
} fsp_manifest_entry_t;

/** Callback tiến độ truyền tải file (chunk 64 KB) */
typedef void (*fsp_progress_cb)(size_t bytes_transferred, size_t total_bytes, void *userdata);

/* ---- 0. Tầng Sans-IO thuần (đóng/mở chunk header & phân tích TSV) -------- */

/** Đóng gói FileChunkHeader (88 byte, big-endian) vào buffer out */
int fsp_chunk_header_pack(const FileChunkHeader *hdr, uint8_t out[FSP_CHUNK_HEADER_SIZE]);

/** Giải mã 88 byte big-endian từ buffer in sang FileChunkHeader host-endian */
int fsp_chunk_header_unpack(const uint8_t in[FSP_CHUNK_HEADER_SIZE], FileChunkHeader *out);

/** Phân tích các dòng TSV của DIR_LIST: name\ttype\tsize\tmtime\towner\tperm\tlevel */
int fsp_client_parse_dir_list_tsv(const char *tsv, fsp_dir_entry_t *out, size_t max_out,
                                  size_t *out_count);

/** Phân tích các dòng TSV của SEARCH_QUERY: path\tsize\towner */
int fsp_client_parse_search_tsv(const char *tsv, fsp_search_entry_t *out, size_t max_out,
                                size_t *out_count);

/** Phân tích các dòng TSV Manifest: d\trel/path hoặc f\trel/path\tsize */
int fsp_client_parse_manifest_tsv(const char *tsv, fsp_manifest_entry_t *out, size_t max_out,
                                  size_t *out_count);

/** Phân tích các dòng TSV của PERM_GET share_list: username\tmask */
int fsp_client_parse_share_list_tsv(const char *tsv, fsp_share_entry_t *out, size_t max_out,
                                    size_t *out_count);

/* ---- 1. Khởi tạo & Kết nối mạng ------------------------------------------ */

/** Khởi tạo cấu trúc client ở trạng thái rỗng */
void fsp_client_init(fsp_client_t *cli);

/**
 * Kết nối tới máy chủ FSP qua TCP socket.
 * @return 0 = thành công, -1 = lỗi kết nối
 */
int fsp_client_connect(fsp_client_t *cli, const char *host, uint16_t port);

/** Ngắt kết nối và đóng socket */
void fsp_client_disconnect(fsp_client_t *cli);

/** Gửi gói PING kiểm tra kết nối, chờ PONG */
int fsp_client_ping(fsp_client_t *cli);

/* ---- 2. Xác thực & Phiên (AUTH) ------------------------------------------ */

/**
 * Đăng nhập tài khoản. Nếu thành công, lưu token vào cli->token.
 * @return 200 = OK, mã lỗi HTTP-style (401, 404,...) hoặc -1 nếu lỗi mạng
 */
int fsp_client_login(fsp_client_t *cli, const char *username, const char *password);

/** Đăng ký tài khoản mới */
int fsp_client_register(fsp_client_t *cli, const char *username, const char *password);

/** Đăng xuất phiên hiện tại */
int fsp_client_logout(fsp_client_t *cli);

/* ---- 3. Quản lý Thư mục & Tệp (FTP-like) ---------------------------------- */

/** Liệt kê thư mục trên server (path == NULL -> thư mục hiện tại) */
int fsp_client_list(fsp_client_t *cli, const char *path, fsp_dir_entry_t *out_entries,
                    size_t max_entries, size_t *out_count);

/** Lấy đường dẫn thư mục làm việc hiện tại trên server */
int fsp_client_pwd(fsp_client_t *cli, char *out_path, size_t out_size);

/** Đổi thư mục làm việc trên server */
int fsp_client_cd(fsp_client_t *cli, const char *path);

/** Tạo thư mục mới trên server */
int fsp_client_mkdir(fsp_client_t *cli, const char *path);

/** Xóa tệp hoặc thư mục trên server */
int fsp_client_delete(fsp_client_t *cli, const char *path);

/** Đổi tên tệp hoặc thư mục trong cùng thư mục cha trên server */
int fsp_client_rename(fsp_client_t *cli, const char *path, const char *new_name);

/** Chế độ xử lý xung đột tên đích khi sao chép / di chuyển */
typedef enum {
    FSP_CONFLICT_FAIL = 0,
    FSP_CONFLICT_OVERWRITE = 1,
    FSP_CONFLICT_RENAME = 2
} fsp_conflict_mode_t;

/** Di chuyển tệp hoặc thư mục sang đường dẫn đích trên server (mặc định fail khi trùng) */
int fsp_client_move(fsp_client_t *cli, const char *src_path, const char *dest_path);

/** Di chuyển có chỉ định chế độ xử lý trùng tên và nhận lại đường dẫn đích thực tế */
int fsp_client_move_ex(fsp_client_t *cli, const char *src_path, const char *dest_path,
                       fsp_conflict_mode_t conflict, char *out_path, size_t out_path_size);

/** Sao chép tệp hoặc thư mục (đệ quy Zero-Leak) sang đường dẫn đích (mặc định fail khi trùng) */
int fsp_client_copy(fsp_client_t *cli, const char *src_path, const char *dest_path,
                    size_t *out_copied, size_t *out_skipped);

/** Sao chép có chỉ định chế độ xử lý trùng tên và nhận lại đường dẫn đích thực tế */
int fsp_client_copy_ex(fsp_client_t *cli, const char *src_path, const char *dest_path,
                       fsp_conflict_mode_t conflict, size_t *out_copied, size_t *out_skipped,
                       char *out_path, size_t out_path_size);

/* ---- 4. Truyền Tệp, Thư mục, Tìm kiếm & Phân Quyền ----------------------- */

/**
 * Tải một tệp từ client lên server (cắt khối cố định 64 KB + CRC32)
 * @return 200/201 = thành công, mã lỗi hoặc -1 nếu lỗi mạng/IO
 */
int fsp_client_upload_file(fsp_client_t *cli, const char *local_path, const char *remote_path,
                           fsp_progress_cb cb, void *userdata);

/**
 * Tải một tệp từ server về máy cục bộ (ghi qua .part, kiểm tra CRC32 từng khối)
 * @return 200 = thành công, mã lỗi hoặc -1 nếu lỗi mạng/IO/CRC32
 */
int fsp_client_download_file(fsp_client_t *cli, const char *remote_path, const char *local_path,
                             fsp_progress_cb cb, void *userdata);

/** Tải thư mục đệ quy lên server (bỏ symlink, dựng Manifest rồi gửi từng file) */
int fsp_client_upload_folder(fsp_client_t *cli, const char *local_dir, const char *remote_dir,
                             fsp_progress_cb cb, void *userdata);

/** Tải thư mục đệ quy từ server về cục bộ (nhận Manifest + số mục bị bỏ qua) */
int fsp_client_download_folder(fsp_client_t *cli, const char *remote_dir, const char *local_dir,
                               fsp_progress_cb cb, void *userdata, size_t *out_skipped);

/** Tìm kiếm tệp theo từ khóa và đuôi mở rộng tùy chọn (ext có thể NULL) */
int fsp_client_search(fsp_client_t *cli, const char *keyword, const char *ext,
                      fsp_search_entry_t *out_entries, size_t max_entries, size_t *out_count);

/** Lấy thông tin quyền hiện tại của tệp/thư mục */
int fsp_client_get_perm(fsp_client_t *cli, const char *path, fsp_perm_info_t *out_info);

/** Đổi quyền chia sẻ (mode bát phân VD "0644", level "PRIVATE"|"SHARED"|"PUBLIC") */
int fsp_client_set_perm(fsp_client_t *cli, const char *path, const char *mode, const char *level,
                        bool recursive);

/** Cấp quyền chia sẻ đích danh cho một user (mask = FSP_ACCESS_READ | WRITE | SHARE) */
int fsp_client_grant_perm(fsp_client_t *cli, const char *path, const char *username, uint8_t mask,
                          bool recursive);

/** Cấp quyền chia sẻ đích danh kèm tùy chọn đổi level nguyên tử (VD level="SHARED", hoặc NULL) */
int fsp_client_grant_perm_with_level(fsp_client_t *cli, const char *path, const char *username,
                                     uint8_t mask, const char *level, bool recursive);

/** Cấp quyền chia sẻ đích danh kèm tùy chọn đổi level và perm_bits (>=0) nguyên tử */
int fsp_client_grant_perm_ex(fsp_client_t *cli, const char *path, const char *username,
                             uint8_t mask, const char *level, int perm_bits, bool recursive);

/** Thu hồi quyền chia sẻ đích danh của một user */
int fsp_client_revoke_perm(fsp_client_t *cli, const char *path, const char *username,
                           bool recursive);

#ifdef __cplusplus
}
#endif

#endif /* FSP_CLIENT_API_H */
