# CHECKLIST USE CASE CHÍNH THỨC & RÀ SOÁT TIẾN ĐỘ DỰ ÁN
## Dự án: Ứng dụng chia sẻ file Client-Server qua Socket (Topic 6 — Group 7)

* **Nguồn sự thật yêu cầu:** [SRS.md](../pdf-document/SRS.md) v3.4
* **Checklist NFR chính thức (28 NFR):** [NFR-CHECKLIST.md](NFR-CHECKLIST.md)
* **Quyết định kiến trúc (ADR):** [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) · [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md)
* **Đặc tả chi tiết từng UC (v1.5–1.6 As-Built):** [uc-details/README.md](README.md)
* **Phân công & WBS:** [WBS.md](../WBS.md) v2.3
* **Ngày rà soát hiện trạng repo:** `2026-12-21` (nhánh `develop` — hoàn tất **13/13 UC** `UC01`–`UC13` gồm `FS_COPY`/`FS_MOVE` + conflict modes + Folder Picker `+ New Folder` + giao diện Phân quyền kiểu Google Drive, **28/28 NFR** gồm **11 mục Wave 2 C11 Hardening**, **ADR-0001 (`NFR-D4` Resilience & Failover)** và **ADR-0002 (Multi-User Hardening & Split-Brain Lock)**; kiểm chứng **17/17 CTest** qua `clang-format` 18.1.3, `Release` + GTK 3, `Debug ASan+UBSan`, `TSan` và `scripts/check_docs_governance.py`)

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
| **UC07** | [Xóa (`rm`), Đổi tên (`mv`), Sao chép (`cp`) & Di chuyển (`mv`)](UC07-xoa-doi-ten.md) | R2 | SHOULD | M3 + M4 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(`FS_DELETE`/`FS_RENAME`/`FS_MOVE`/`FS_COPY` + `conflict` `fail`/`rename`/`overwrite`, rollback nguyên tử, Folder Picker + `+ New Folder`)* |
| **UC08** | [Upload một file](UC08-upload-file.md) | R3 | MUST | M3 + M1 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(64 KB, `.part` + `linkat`, Probe 4, 500 MB O(1) RAM)* |
| **UC09** | [Download một file](UC09-download-file.md) | R3 | MUST | M3 + M1 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(64 KB + CRC32, kiểm tra `READ`/phiên từng chunk)* |
| **UC10** | [Upload cả thư mục](UC10-upload-thu-muc.md) | R4 | MUST | M3 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(Manifest 2 pha + rollback, bỏ symlink, test 3 cấp 20 file + 0-byte + `409`)* |
| **UC11** | [Download cả thư mục](UC11-download-thu-muc.md) | R4 | MUST | M3 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(Manifest lọc `READ`, báo `skipped`, Zero-Leak file `PRIVATE` `0666`)* |
| **UC12** | [Tìm kiếm file theo tên + tải từ kết quả](UC12-tim-kiem-file.md) | R5 | MUST | M3 + M2 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(`fsp_search.c`, lọc `READ` Zero-Leak, `<= 100`, TSV `username`, include `UC09`)* |
| **UC13** | [Xem / đặt quyền và mức chia sẻ](UC13-phan-quyen-chia-se.md) | R6 | MUST | M2 | [x] | [x] | [x] | [x] | [x] | **Hoàn thành** *(`PERM_GET`/`PERM_SET` đủ `perm_bits`, `level`, `recursive`, `share_list` TSV `username\tmask`, CLI `share`/`unshare`, GTK `gui_dialogs.c` kiểu Google Drive + Owner-only bits)* |

### Ghi chú kỹ thuật phát hiện khi rà soát mã nguồn (`Wave 1 + Wave 2 + ADR-0001 + ADR-0002` đã hoàn tất)
1. **Wave 2 — Tier 2 C11 Hardening (11/11 mục `[x]` trong [NFR-CHECKLIST.md](NFR-CHECKLIST.md)):** Đã hoàn tất đầy đủ `NFR-A5b..d`, `NFR-C2b..d`, `NFR-D3b`, `NFR-E3b`, `NFR-E4b`, `NFR-G5`, `NFR-G6`.
2. **ADR-0001 (`NFR-D4`) & ADR-0002 (Multi-User Hardening & Split-Brain Guard):** Đã bổ sung trần phiên đồng thời PA1 (`FSP_MAX_SESSIONS_PER_USER = 8`, `409 Conflict` + i18n EN/VI), siết `ctx->token` binding trên `AUTH_LOGOUT`/`PERM_GET`/`PERM_SET`, chống trùng username khác hoa/thường trên NTFS/WSL2, chuẩn hóa đường dẫn ảo `fsp_vfs_normalize_virtual()`, cập nhật phân quyền nguyên tử `fsp_perm_update()` + chặn leo thang `SHARE` đệ quy + ACL full `413`, fail-closed mode octal client API, sửa lỗi buffer trùng trong `gui_dialog_perm_open()`, và khóa POSIX `fcntl(F_SETLK)` trên `storage/.fsp_server.lock`.

> **Cổng kiểm chứng tự động:** `clang-format 18.1.3 --dry-run --Werror`, `python3 scripts/check_docs_governance.py`, `Release` (+ GTK 3), `Debug ASan+UBSan` và `TSan` (`setarch x86_64 -R`).

---

## 2. CHECKLIST NGHIỆM THU CHI TIẾT TỪNG USE CASE

### Nhóm R1 — Quản lý người dùng (`UC01`–`UC03`)
- **UC01 — Đăng ký tài khoản (`AUTH_REGISTER` — MUST)**
  - [x] Đặc tả chuẩn tại [UC01-dang-ky-tai-khoan.md](UC01-dang-ky-tai-khoan.md)
  - [x] `fsp_user_register`: validate `username` `[A-Za-z0-9_]{3,32}`, `password` 6–128 ký tự, salt 16 byte + SHA-256, mọi tài khoản bình đẳng (`id >= 1`, không có vai trò Admin), trùng tên không phân biệt hoa/thường trả `409` ([ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md))
  - [x] `handle_auth_register`: đăng ký bản ghi quyền `/home/<username>` (`0755`, `PRIVATE`)
  - [x] Tạo thư mục vật lý `./storage/server_root/home/<username>` khi đăng ký (`FR-1.2`, `fsp_vfs_prepare_home`)
  - [x] Client API `fsp_client_register` (`tests/test_client_api.c`)
  - [x] CLI (`register`) & GTK UI màn hình Đăng ký (`gui_login.c` — M4.3, `tests/test_gui_login.c`)
- **UC02 — Đăng nhập (`AUTH_LOGIN` — MUST)**
  - [x] Đặc tả chuẩn tại [UC02-dang-nhap.md](UC02-dang-nhap.md)
  - [x] `fsp_user_verify_login` (constant-time compare, khóa tạm 5 phút sau 5 lần sai — `NFR-E4`)
  - [x] `fsp_session_create` (token ngẫu nhiên, mutex, timeout 30 phút — `NFR-E4`, trần PA1 `FSP_MAX_SESSIONS_PER_USER = 8` trả `409 Conflict` + self-slot replace — [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md))
  - [x] `handle_auth_login` trả `200 OK` + `token` + `"home"` (sai trả `401`)
  - [x] Client API `fsp_client_login` & Test Probe 2 (`tests/test_auth_permissions.c`, `test_client_api.c`)
  - [x] CLI (`login`) & GTK UI màn hình Đăng nhập (`gui_login.c` — M4.3, `tests/test_gui_login.c`)
- **UC03 — Đăng xuất (`AUTH_LOGOUT` — MUST)**
  - [x] Đặc tả chuẩn tại [UC03-dang-xuat.md](UC03-dang-xuat.md)
  - [x] `fsp_session_destroy` & `handle_auth_logout` (ràng buộc chặt `ctx->token`, chặn cross-socket logout `401` — [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md))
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
- **UC07 — Xóa / Đổi tên / Sao chép / Di chuyển (`FS_DELETE`, `FS_RENAME`, `FS_COPY`, `FS_MOVE` — SHOULD)**
  - [x] Đặc tả chuẩn tại [UC07-xoa-doi-ten.md](UC07-xoa-doi-ten.md)
  - [x] Client API `fsp_client_delete`, `fsp_client_rename`, `fsp_client_copy_ex`, `fsp_client_move_ex` + CLI (`rm`, `mv [-f|-r]`, `cp [-f|-r]`) + `client_net` (`CMD_DELETE`, `CMD_RENAME`, `CMD_COPY`, `CMD_MOVE`)
  - [x] Server handler `FS_DELETE`, `FS_RENAME`, `FS_COPY` (streaming 64 KB + Zero-Leak), `FS_MOVE` (xuyên thư mục) + chế độ trùng tên `fail`/`rename`/`overwrite` kèm rollback nguyên tử
  - [x] Nút thao tác `[Đổi tên]` / `[Sao chép]` / `[Di chuyển]` / `[Xóa]`, hộp thoại **Folder Picker** (`+ New Folder`) và hộp thoại **Duplicate Name** trên GTK GUI (`gui_main.c`, `gui_dialogs.c`)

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
  - [x] Server `FOLDER_UPLOAD_REQ`: tạo trước cây thư mục + rollback pha 1 + truyền từng file theo UC08 + tạo bản ghi quyền cho **mọi** file/thư mục con (`src/server/fsp_transfer.c`)
  - [x] Test thư mục 3 cấp, 20 file (SRS §9 — `tests/test_folder_transfer.c` & E2E `tests/test_client_api.c`)
- **UC11 — Download cả thư mục (`FOLDER_DOWNLOAD_REQ` — MUST)**
  - [x] Đặc tả chuẩn tại [UC11-download-thu-muc.md](UC11-download-thu-muc.md)
  - [x] Server dựng manifest lọc theo quyền `READ`, trả kèm số mục bị bỏ qua (`skipped`, `FR-4.3` — `src/server/fsp_transfer.c`)
  - [x] Client API `fsp_client_download_folder` (tạo trước cây thư mục + tải từng file + đếm `skipped`) + CLI (`getdir`) + `client_net` (`CMD_DOWNLOAD_DIR`)

### Nhóm R5 — Tìm kiếm (`UC12`)
- **UC12 — Tìm kiếm file theo tên + tải từ kết quả (`SEARCH_QUERY`, include `UC09` — MUST)**
  - [x] Đặc tả chuẩn tại [UC12-tim-kiem-file.md](UC12-tim-kiem-file.md)
  - [x] Server `fsp_search.c`: tìm chuỗi con không phân biệt hoa thường, lọc đuôi (`SHOULD`), lọc 100% qua `fsp_can_access(..., READ)`, trả `username`, giới hạn ≤ 100 kết quả (`tests/test_search.c` & E2E `tests/test_client_api.c`)
  - [x] Client API `fsp_client_search` + CLI (`find`) + `client_net` (`CMD_SEARCH`)
  - [x] Hộp thoại Tìm kiếm GTK có nút Download (`gui_dialogs.c` — M4.6, `FR-7.5`)

### Nhóm R6 — Phân quyền & Chia sẻ (`UC13`)
- **UC13 — Xem / đặt quyền và mức chia sẻ (`PERM_GET`, `PERM_SET` — MUST)**
  - [x] Đặc tả chuẩn tại [UC13-phan-quyen-chia-se.md](UC13-phan-quyen-chia-se.md)
  - [x] `fsp_perm.c`: thuật toán `can_access` 7 bước 0–6 (không có vai trò Admin), 9-bit `r/w/s`, Strict Owner Authority, `PRIVATE`/`SHARED`/`PUBLIC`, `fsp_perm_update()` nguyên tử (1 khóa + 1 lần ghi đĩa + rollback), đệ quy kiểm tra quyền từng nút con + bảo toàn ACL con, trần 32 ACL trả `413` ([ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md))
  - [x] Test Probe 3 phủ bước 0–6 và `PRIVATE` bit `0666` (`tests/test_auth_permissions.c`)
  - [x] Đồng bộ `PERM_GET`/`PERM_SET` qua mạng: ràng buộc `ctx->token`, chuẩn hóa path ảo `fsp_vfs_normalize_virtual()`, thống nhất `"perm_bits"`, `"owner"`, `share_list` TSV (`username\tmask`), `grant_user`+`grant_mask` / `revoke_user` (`404` khi user không tồn tại, `413` khi đầy 32 ACL, `recursive=true` qua `fsp_client_grant_perm()`/`fsp_client_revoke_perm()`; test loopback `tests/test_client_api.c`, `test_client_net.c`)
  - [x] CLI (`chmod`, `share`, `unshare`, `getperm`) + `client_net` (`CMD_PERM_GET`, `CMD_PERM_SET`, `CMD_PERM_GRANT`, `CMD_PERM_REVOKE`)
  - [x] Hộp thoại Phân quyền GTK kiểu Google Drive (`gui_dialogs.c` — M4.6, `FR-7.6`: `Private`/`Shared`/`Public` kèm mô tả động, `Read-only protection` sinh Owner-only bits, dropdown vai trò `Viewer`/`Editor`, nút `Add` nguyên tử qua `fsp_client_grant_perm_ex`, đệ quy mặc định bật cho thư mục)

### Nhóm Nền tảng & Tích hợp cuối (`R7` + NFR)
- [x] **M1 Core:** Socket `send_exact`/`recv_exact`, Frame 42B + CRC32, Dispatcher, Server `1 thread/client`, `PING`/`PONG` (`tests/test_packet.c`, `tests/test_network_core.c`)
- [x] **M1.5:** Đã đặt socket timeout `SO_RCVTIMEO` (`FSP_SOCKET_TIMEOUT_S = 30s`, kèm `fsp_server_set_recv_timeout_ms()` và test `test_idle_recv_timeout` trong `tests/test_network_core.c` — `NFR-D3`)
- [x] **E2E Demo SRS §3.4 & §9:** Kịch bản An — Bình — Chi (3 cấp 20 file, chia sẻ đệ quy, tìm kiếm + tải, Zero-Leak `PRIVATE` `0666`, `skipped`) & file 500 MB đã vượt qua tự động trên **17/17 CTest** (`Release`, `Debug ASan+UBSan`, `TSan`, biên dịch sạch `fsp_client_gui` GTK 3) — sẵn sàng chạy demo tương tác trên GTK 3.
