# CHECKLIST USE CASE CHÍNH THỨC & RÀ SOÁT TIẾN ĐỘ DỰ ÁN
## Dự án: Ứng dụng chia sẻ file Client-Server qua Socket (Topic 6 — Group 7)

* **Nguồn sự thật yêu cầu:** [SRS.md](../pdf-document/SRS.md) v3.1
* **Checklist NFR chính thức (27 NFR):** [NFR-CHECKLIST.md](NFR-CHECKLIST.md)
* **Đặc tả chi tiết từng UC (v1.0):** [uc-details/README.md](README.md)
* **Phân công & WBS:** [WBS.md](../WBS.md) v2.1
* **Ngày rà soát hiện trạng repo:** `2026-12-01` (đối chiếu thực tế mã nguồn trên nhánh `main` `b8e793b` sau khi merge PR #6: tích hợp hoàn chỉnh M3.1–M3.3 với M1/M2/M4, **15/15 CTest PASS** trên GitHub Actions CI qua đủ 4 job `clang-format`, `Release`, `Debug ASan+UBSan` và `TSan`; đã chạy E2E `fsp_client_cli` ↔ `fsp_server` và roundtrip 500 MB giữ RSS cố định `2628 KiB`)

> **Quy ước trạng thái:**
> `[x]` Hoàn thành ở tầng tương ứng · `[~]` Đã có một phần / còn thiếu chi tiết tích hợp · `[ ]` Chưa triển khai

---

## 1. BẢNG CHECKLIST TỔNG HỢP 13 USE CASE CHÍNH THỨC (`UC01`–`UC13`)

| Mã UC | Tên Use Case | R | Ưu tiên | Phụ trách | Đặc tả (`uc-details`) | Server (`src/server`) | Client API (`client_api`) | CLI / GTK GUI (M4) | Test / Probe | Trạng thái UC tổng thể |
|:-:|:---|:-:|:-:|:-:|:---:|:---:|:---:|:---:|:---:|:---|
| **UC01** | [Đăng ký tài khoản](UC01-dang-ky-tai-khoan.md) | R1 | MUST | M2 (+M3) | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(đã tạo thư mục đĩa `/home/<user>` qua `fsp_vfs_prepare_home()`)* |
| **UC02** | [Đăng nhập](UC02-dang-nhap.md) | R1 | MUST | M2 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(trả kèm `"home"`, cập nhật `cwd` phiên & client)* |
| **UC03** | [Đăng xuất](UC03-dang-xuat.md) | R1 | MUST | M2 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(đã hủy token & dọn `.part` khi logout / đứt TCP)* |
| **UC04** | [Liệt kê nội dung thư mục (`ls`)](UC04-liet-ke-thu-muc.md) | R2 | MUST | M3 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(`vfs_resolve`, `DIR_LIST` TSV `username`, ẩn `.part`/symlink)* |
| **UC05** | [Đổi thư mục hiện tại (`cd`, `pwd`)](UC05-doi-thu-muc-hien-tai.md) | R2 | MUST | M3 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(`DIR_PWD`/`DIR_CHANGE` khóa `"path"`, Probe 5)* |
| **UC06** | [Tạo thư mục (`mkdir`)](UC06-tao-thu-muc.md) | R2 | MUST | M3 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(`DIR_MKDIR` trả `201`, quyền `0755` `PRIVATE`)* |
| **UC07** | [Xóa (`rm`) / Đổi tên (`mv`)](UC07-xoa-doi-ten.md) | R2 | SHOULD | M3 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(`FS_DELETE`/`FS_RENAME` kèm rollback nguyên tử)* |
| **UC08** | [Upload một file](UC08-upload-file.md) | R3 | MUST | M3 + M1 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(64 KB, `.part` + `linkat`, Probe 4, 500 MB O(1) RAM)* |
| **UC09** | [Download một file](UC09-download-file.md) | R3 | MUST | M3 + M1 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(64 KB + CRC32, kiểm tra `READ`/phiên từng chunk)* |
| **UC10** | [Upload cả thư mục](UC10-upload-thu-muc.md) | R4 | MUST | M3 | [x] | [ ] | [x] | [x] | [~] | **Chờ Server M3.4** *(đã có Manifest Client API/CLI/`client_net` & GTK M4.5)* |
| **UC11** | [Download cả thư mục](UC11-download-thu-muc.md) | R4 | MUST | M3 | [x] | [ ] | [x] | [x] | [~] | **Chờ Server M3.4** *(đã có Manifest Client API/CLI/`client_net` & GTK M4.5)* |
| **UC12** | [Tìm kiếm file theo tên + tải từ kết quả](UC12-tim-kiem-file.md) | R5 | MUST | M3 + M2 | [x] | [ ] | [x] | [x] | [~] | **Chờ Server M3.5** *(đã có API `search`, CLI `find`, `client_net` & GTK M4.6)* |
| **UC13** | [Xem / đặt quyền và mức chia sẻ](UC13-phan-quyen-chia-se.md) | R6 | MUST | M2 | [x] | [~] *(1)* | [~] *(1)* | [x] | [x] | **Xong GTK M4.6 (`r/w/s`, mức, đệ quy); còn thiếu `share_list` qua JSON** |

### Ghi chú kỹ thuật phát hiện khi rà soát mã nguồn (các điểm mở còn lại)
1. **UC13 (`fsp_auth_handler.c` & `fsp_client_api.c`):** `PERM_GET`/`PERM_SET` đã có đủ `fsp_client_get_perm()`/`fsp_client_set_perm()` và thống nhất key `"perm_bits"`, nhưng cả server lẫn client API chưa truyền/nhận `share_list` (`grant`/`revoke` theo `username`) qua JSON.
2. **M1.5 (`fsp_server.c`):** Cần bổ sung `setsockopt(SO_RCVTIMEO)` (`FSP_SOCKET_TIMEOUT_S = 30`) để tự thu hồi kết nối treo im lặng (`NFR-D3`).
3. **M3.4 & M3.5 (`UC10`–`UC12`):** Chưa triển khai server handler cho `FOLDER_UPLOAD_REQ`, `FOLDER_DOWNLOAD_REQ` và `SEARCH_QUERY` (`fsp_search.c`).
4. **Khởi chạy `fsp_server` ở thư mục trống:** `fsp_vfs_prepare_home()` đã tự tạo `./storage/server_root`, nhưng khi `fsp_server` chạy lần đầu ở thư mục chưa có `./storage`, `fsp_user_register()` gọi trước đó vẫn cần `./storage` đã tồn tại để ghi `storage/users.json.tmp` (nên tạo `./storage` ở `server_main.c`).

> **Các điểm từ đợt rà soát `2026-11-30` đã được xử lý trên `HEAD` (`b8e793b`):** hoàn thành tích hợp M3.1–M3.3 (`UC01`–`UC09`), `fsp_vfs_prepare_home()` tự tạo `./storage/server_root/home/<username>`, `AUTH_LOGIN` trả `"home"`, `vfs_disconnect()` hủy session khi đứt TCP, `DIR_LIST` thống nhất key `"path"` và xuất `username` cho cột `owner`, `fsp_client_api.c` đọc `"home"`/`"path"` và ngắt khi finish lỗi, bổ sung `@covers`, `CHECK_NO_FD_LEAK` và `CHECK_NO_PART_FILES` cho toàn bộ 25 hàm test M3.

---

## 2. CHECKLIST NGHIỆM THU CHI TIẾT TỪNG USE CASE

### Nhóm R1 — Quản lý người dùng (`UC01`–`UC03`)
- **UC01 — Đăng ký tài khoản (`AUTH_REGISTER` — MUST)**
  - [x] Đặc tả chuẩn tại [UC01-dang-ky-tai-khoan.md](UC01-dang-ky-tai-khoan.md)
  - [x] `fsp_user_register`: validate `username` `[A-Za-z0-9_]{3,32}`, `password` 6–128 ký tự, salt 16 byte + SHA-256, user đầu tiên `id = 1` (Admin), trùng tên trả `409`
  - [x] `handle_auth_register`: đăng ký bản ghi quyền `/home/<username>` (`0755`, `PRIVATE`)
  - [x] Tạo thư mục vật lý `./storage/server_root/home/<username>` khi đăng ký (`FR-1.2`, `fsp_vfs_prepare_home`)
  - [x] Client API `fsp_client_register` (`tests/test_client_api.c`)
  - [x] CLI (`register`) & GTK UI màn hình Đăng ký (`gui_login.c` — M4.3, `tests/test_gui_login.c`)
- **UC02 — Đăng nhập (`AUTH_LOGIN` — MUST)**
  - [x] Đặc tả chuẩn tại [UC02-dang-nhap.md](UC02-dang-nhap.md)
  - [x] `fsp_user_verify_login` (constant-time compare, khóa tạm 5 phút sau 5 lần sai — `NFR-E4`)
  - [x] `fsp_session_create` (token ngẫu nhiên, mutex, timeout 30 phút — `NFR-E4`)
  - [x] `handle_auth_login` trả `200 OK` + `token` + `"home"` (sai trả `401`)
  - [x] Client API `fsp_client_login` & Test Probe 2 (`tests/test_auth_permissions.c`, `test_client_api.c`)
  - [x] CLI (`login`) & GTK UI màn hình Đăng nhập (`gui_login.c` — M4.3, `tests/test_gui_login.c`)
- **UC03 — Đăng xuất (`AUTH_LOGOUT` — MUST)**
  - [x] Đặc tả chuẩn tại [UC03-dang-xuat.md](UC03-dang-xuat.md)
  - [x] `fsp_session_destroy` & `handle_auth_logout`
  - [x] Cleanup hook khi ngắt kết nối TCP đột ngột (`vfs_disconnect` hủy token + `on_disconnect` xóa `.part`, `FR-1.5`, `tests/test_vfs_commands.c`)
  - [x] Client API `fsp_client_logout` & Test Probe 2 dùng lại token sau logout → `401`
  - [x] CLI (`logout`) & nút `[Đăng xuất]` trên GTK GUI (`gui_main.c` — M4.3)

### Nhóm R2 — Lệnh quản lý file kiểu FTP (`UC04`–`UC07`)
- **UC04 — Liệt kê thư mục (`DIR_LIST` — MUST)**
  - [x] Đặc tả chuẩn tại [UC04-liet-ke-thu-muc.md](UC04-liet-ke-thu-muc.md)
  - [x] `vfs_resolve` + `DIR_LIST` (chặn sandbox `realpath()` + `O_NOFOLLOW`, ẩn file `.part` & symlink, kiểm tra `READ` qua `fsp_can_access`, trả `username`)
  - [x] Client API `fsp_client_list` + CLI (`ls`) + `client_net` (`CMD_LIST`)
  - [x] Ngăn Remote GTK (`gui_main.c` — M4.4, `FR-7.2`)
- **UC05 — Đổi thư mục hiện tại (`DIR_CHANGE`, `DIR_PWD` — MUST)**
  - [x] Đặc tả chuẩn tại [UC05-doi-thu-muc-hien-tai.md](UC05-doi-thu-muc-hien-tai.md)
  - [x] Client API `fsp_client_pwd` & `fsp_client_cd` + CLI (`cd`, `pwd`) + `client_net` (`CMD_CD`, `CMD_PWD`)
  - [x] Server handler `DIR_CHANGE` & `DIR_PWD` + chặn `cd ../../..` (Probe 5, `tests/test_vfs.c`, `test_vfs_commands.c`)
  - [x] Ô đường dẫn & nút `[↑]` trên GTK GUI (`gui_main.c` — M4.4)
- **UC06 — Tạo thư mục (`DIR_MKDIR` — MUST)**
  - [x] Đặc tả chuẩn tại [UC06-tao-thu-muc.md](UC06-tao-thu-muc.md)
  - [x] Client API `fsp_client_mkdir` + CLI (`mkdir`) + `client_net` (`CMD_MKDIR`)
  - [x] Server handler `DIR_MKDIR` (`WRITE` trên cha, `mkdirat`, `fsp_perm_register` `0755` `PRIVATE`)
  - [x] Nút `[Thư mục mới]` trên GTK GUI (`gui_main.c` — M4.4)
- **UC07 — Xóa / Đổi tên (`FS_DELETE`, `FS_RENAME` — SHOULD)**
  - [x] Đặc tả chuẩn tại [UC07-xoa-doi-ten.md](UC07-xoa-doi-ten.md)
  - [x] Client API `fsp_client_delete` & `fsp_client_rename` + CLI (`rm`, `mv`) + `client_net` (`CMD_DELETE`, `CMD_RENAME`)
  - [x] Server handler `FS_DELETE` (file / thư mục rỗng + `fsp_perm_remove`) & `FS_RENAME` (cùng thư mục + `fsp_perm_rename` rollback nguyên tử)
  - [x] Nút thao tác `[Đổi tên]` / `[Xóa]` trên GTK GUI (`gui_main.c` — M4.4)

### Nhóm R3 — Upload / Download một file (`UC08`–`UC09`)
- **UC08 — Upload một file (`FILE_UPLOAD_REQ`, `FILE_CHUNK`, `FILE_UPLOAD_FINISH` — MUST)**
  - [x] Đặc tả chuẩn tại [UC08-upload-file.md](UC08-upload-file.md)
  - [x] Server `fsp_transfer.c`: kiểm tra `WRITE`, không ghi đè (`409`), file `.part`, buffer 64 KB, kiểm tra CRC32 từng chunk, cleanup xóa `.part` khi lỗi/disconnect/logout, `linkat` + `fsp_perm_register` `0644` `PRIVATE`
  - [x] Client API `fsp_client_upload_file` (64 KB + CRC32 + `tests/test_client_api.c`) + CLI (`put`) + `client_net` (`CMD_UPLOAD`)
  - [x] Test Server Probe 4 (lật 1 bit → phát hiện sai CRC32, xóa `.part`, `CHECK_NO_PART_FILES`) & test file 500 MB (`FSP_M3_Transfer_Large`, RSS `2628 KiB -> 2628 KiB`, `NFR-A1`, `NFR-B1`)
  - [x] Hàng đợi truyền GTK không treo (`GtkCellRendererProgress` — M4.5, `NFR-F1`, `NFR-F4`)
- **UC09 — Download một file (`FILE_DOWNLOAD_REQ`, `FILE_CHUNK` — MUST)**
  - [x] Đặc tả chuẩn tại [UC09-download-file.md](UC09-download-file.md)
  - [x] Server `fsp_transfer.c`: kiểm tra `READ` trên chính file (và kiểm tra lại mỗi chunk), đọc & gửi khối ≤ 64 KB kèm `FileChunkHeader` 88B + CRC32
  - [x] Client API `fsp_client_download_file` (ghi `.part` + CRC32 + xóa `.part` khi sai CRC + `tests/test_client_api.c`) + CLI (`get`) + `client_net` (`CMD_DOWNLOAD`)
  - [x] Hàng đợi truyền GTK không treo (`GtkCellRendererProgress` — M4.5, `NFR-F1`, `NFR-F4`)

### Nhóm R4 — Upload / Download cả thư mục (`UC10`–`UC11`)
- **UC10 — Upload cả thư mục (`FOLDER_UPLOAD_REQ` — MUST)**
  - [x] Đặc tả chuẩn tại [UC10-upload-thu-muc.md](UC10-upload-thu-muc.md)
  - [x] Client API `fsp_client_upload_folder` (dựng manifest `opendir`/`readdir`, bỏ symlink) + CLI (`putdir`) + `client_net` (`CMD_UPLOAD_DIR`)
  - [ ] Server `FOLDER_UPLOAD_REQ`: tạo trước cây thư mục + truyền từng file theo UC08 + tạo bản ghi quyền cho **mọi** file/thư mục con
  - [ ] Test thư mục 3 cấp, 20 file (SRS §9)
- **UC11 — Download cả thư mục (`FOLDER_DOWNLOAD_REQ` — MUST)**
  - [x] Đặc tả chuẩn tại [UC11-download-thu-muc.md](UC11-download-thu-muc.md)
  - [ ] Server dựng manifest lọc theo quyền `READ`, trả kèm danh sách mục bị bỏ qua (`skipped`, `FR-4.3`)
  - [x] Client API `fsp_client_download_folder` (tạo trước cây thư mục + tải từng file + đếm `skipped`) + CLI (`getdir`) + `client_net` (`CMD_DOWNLOAD_DIR`)

### Nhóm R5 — Tìm kiếm (`UC12`)
- **UC12 — Tìm kiếm file theo tên + tải từ kết quả (`SEARCH_QUERY`, include `UC09` — MUST)**
  - [x] Đặc tả chuẩn tại [UC12-tim-kiem-file.md](UC12-tim-kiem-file.md)
  - [ ] Server `fsp_search.c`: tìm chuỗi con không phân biệt hoa thường, lọc đuôi (`SHOULD`), lọc 100% qua `fsp_can_access(..., READ)`, giới hạn ≤ 100 kết quả
  - [x] Client API `fsp_client_search` + CLI (`find`) + `client_net` (`CMD_SEARCH`)
  - [x] Hộp thoại Tìm kiếm GTK có nút Download (`gui_dialogs.c` — M4.6, `FR-7.5`)

### Nhóm R6 — Phân quyền & Chia sẻ (`UC13`)
- **UC13 — Xem / đặt quyền và mức chia sẻ (`PERM_GET`, `PERM_SET` — MUST)**
  - [x] Đặc tả chuẩn tại [UC13-phan-quyen-chia-se.md](UC13-phan-quyen-chia-se.md)
  - [x] `fsp_perm.c`: thuật toán `can_access` bước 0–7, 9-bit `r/w/s`, `PRIVATE`/`SHARED`/`PUBLIC`, `grant`/`revoke`, `recursive`, lưu JSON-lines
  - [x] Test Probe 3 phủ bước 0–7 và `PRIVATE` bit `0666` (`tests/test_auth_permissions.c`)
  - [~] Đồng bộ `PERM_GET`/`PERM_SET` qua mạng: đã thống nhất `"perm_bits"` và có `fsp_client_get_perm()`/`fsp_client_set_perm()` (test loopback `tests/test_client_api.c`, `test_client_net.c`); **còn thiếu** truyền/nhận `share_list` theo `username` qua JSON
  - [x] CLI (`chmod`, `getperm`) + `client_net` (`CMD_PERM_GET`, `CMD_PERM_SET`)
  - [x] Hộp thoại Phân quyền GTK (`gui_dialogs.c` — M4.6, `FR-7.6`: `r/w/s`, mức chia sẻ, đệ quy; `share_list` chờ M2 JSON)

### Nhóm Nền tảng & Tích hợp cuối (`R7` + NFR)
- [x] **M1 Core:** Socket `send_exact`/`recv_exact`, Frame 42B + CRC32, Dispatcher, Server `1 thread/client`, `PING`/`PONG` (`tests/test_packet.c`, `tests/test_network_core.c`)
- [ ] **M1.5:** Thêm socket timeout (`SO_RCVTIMEO`) tự ngắt kết nối im lặng quá ngưỡng (ghi nhận tại [PR1-m1-review.md](../reviews/PR1-m1-review.md))
- [ ] **E2E Demo SRS §3.4 & §9:** Kịch bản An — Bình — Chi chạy trọn vẹn trên GTK 3 & file 500 MB dưới ASan/UBSan *(chờ merge M3; đã xong Probe 6 ≥ 5 client đồng thời tại `tests/test_concurrency.c` — M4.7, 11/11 CTest PASS Release/ASan+UBSan/TSan)*
