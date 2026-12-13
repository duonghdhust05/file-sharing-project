# WORK BREAKDOWN STRUCTURE (WBS) & CHECKLIST DỰ ÁN
## PHÂN CHIA CÔNG VIỆC CHO NHÓM 4 THÀNH VIÊN ĐỘC LẬP (GROUP 7)

* **Dự án:** Client-Server Online File Sharing Application (Topic 6)
* **Phiên bản:** 2.1 (Đồng bộ với [SRS.md](pdf-document/SRS.md) v3.1, [SDD.md](pdf-document/SDD.md) v2.1, [UC-CHECKLIST.md](uc-details/UC-CHECKLIST.md), [NFR-CHECKLIST.md](uc-details/NFR-CHECKLIST.md) và 13 UC v1.0 tại [uc-details/](uc-details/README.md))
* **Ngôn ngữ thống nhất:** **C (Chuẩn C11)** — POSIX Raw TCP Sockets (`<sys/socket.h>`), `pthread`, GTK 3
* **Nguyên tắc làm việc:** Module hóa cao độ (High Cohesion, Loose Coupling) — Làm việc song song dựa trên hợp đồng giao thức (`FSPProtocol.h`) và lộ trình 2 tuần tại [LEARNING-ROADMAP.md](archive/LEARNING-ROADMAP.md).

---

## 1. NGUYÊN TẮC HOẠT ĐỘNG SONG SONG ĐỘC LẬP

1. **Tuân thủ Hợp đồng Giao thức (Contract-First)**:
   * Mọi thành viên sử dụng chung các cấu trúc dữ liệu nhị phân (`FSPHeader` 42 byte, `FileChunkHeader` 88 byte) trong `include/common/FSPProtocol.h`.
   * Giao tiếp điều khiển dùng JSON phẳng, danh sách trả về định dạng dòng kèm tab (`\t`) theo quy ước SDD §3.3.
2. **Thống nhất Ngôn ngữ C (C11) & Sans-IO Seam**:
   * Toàn bộ mã nguồn Server, Shared Core Library (`libfsp_common`), CLI test client và Client GUI sử dụng C11.
   * Tách logic xử lý buffer/trạng thái khỏi `recv`/`send`/`open` để test độc lập ở Tầng 1–2.
3. **Quy trình Kiểm thử & Git Branching (Contract-First Vertical-Slice TDD)**:
   * Mỗi thành viên phát triển trên nhánh riêng (`feat/m1-network-engine`, `feat/m2-auth-permissions`, `feat/m3-filesystem-transfer`, `feat/m4-gui-client`).
   * Với module nghiệp vụ/mạng (M1–M3, tích hợp `fsp_client_api`, `client_net`, Sans-IO `gui_*_logic`), áp dụng chu trình **Contract-First Vertical-Slice TDD**: chốt Contract/Invariants (`plan-drift`) → RED theo từng slice nhỏ kèm AI bổ sung edge case → Minimum GREEN tối giản (`adversarial-tdd`) → **Purposeful REFACTOR** theo Bộ khung tiêu chuẩn cố định A–F (`tdd-refactor`) trên nền [c11_test_template.c](TDD/templates/c11_test_template.c) & [test_util.h](../tests/test_util.h).
   * Mỗi hàm `test_*()` gắn comment `/* @covers: UCxx, FR-x.y, NFR-xx */` và kiểm tra `CHECK_NO_FD_LEAK` / `CHECK_NO_PART_FILES`.
   * Chỉ tạo PR vào nhánh `develop` sau khi chạy sạch `clang-format` (v18.1.3) và toàn bộ test CTest qua được cả `-fsanitize=address,undefined` (`NFR-G1`) lẫn `-fsanitize=thread` (`NFR-C3`).

---

## 2. BẢN PHÂN CÔNG CHI TIẾT THEO THÀNH VIÊN

### THÀNH VIÊN 1 (M1 - Trần Sỹ Nguyên - 20235985): MẠNG CỐT LÕI & SERVER CORE
> **Trọng tâm:** POSIX Raw TCP Socket, Framing 42-byte (`send_exact`/`recv_exact`), CRC32 IEEE 802.3, JSON phẳng, Server 1 thread / client (`pthread`), Event Dispatcher, Heartbeat `PING`/`PONG` + `SO_RCVTIMEO`.

* **Tập tin chịu trách nhiệm:**
  * Header: `include/common/fsp_socket.h`, `include/common/fsp_packet.h`, `include/common/fsp_crc32.h`, `include/common/fsp_json.h`, `include/server/fsp_dispatcher.h`, `include/server/fsp_server.h`
  * Source: `src/common/fsp_socket.c`, `src/common/fsp_packet.c`, `src/common/fsp_crc32.c`, `src/common/fsp_json.c`, `src/server/server_main.c`, `src/server/fsp_server.c`, `src/server/fsp_dispatcher.c`
  * Test: `tests/test_protocol.c`, `tests/test_packet.c`, `tests/test_json.c`, `tests/test_network_core.c`
* **Checklist Nhiệm vụ Chi tiết:**
  - [x] **M1.1**: Viết bộ bọc Raw TCP Socket C11 (`fsp_listen`, `fsp_connect`, `send_exact`, `recv_exact`, `SO_REUSEADDR`, `SIGPIPE` ignore — `NFR-D2`).
  - [x] **M1.2**: Hiện thực đóng/mở gói Frame 42-byte (`fsp_send_frame`, `fsp_recv_frame`, `fsp_parse_frames`):
    - Đọc đủ 42 bytes Header → kiểm tra Magic byte `0xAA`.
    - Kiểm tra `payload_len <= FSP_BUFFER_SIZE` (128 KB — `NFR-B2`).
    - Đọc đủ `payload_len` bytes qua `recv_exact`.
    - Kiểm tra checksum IEEE 802.3 CRC32 của payload.
  - [x] **M1.3**: Xây dựng kiến trúc `EventDispatcher` bằng C11 (`dispatcher_register`, `dispatcher_register_cleanup`, `dispatcher_register_chunk`, `dispatcher_handle`) và bộ JSON phẳng an toàn (`fsp_json.c`, chặn `\u0000` — `NFR-E4`).
  - [x] **M1.4**: Hiện thực vòng lặp máy chủ (`fsp_server.c` & `server_main.c`):
    - Vòng lặp `accept()` lắng nghe cổng 8088, 1 thread / client (`pthread_create` + `pthread_detach`), Graceful Shutdown.
    - Khởi tạo bảng CRC32 một lần trước khi tạo thread để tránh data race.
    - Dọn dẹp tài nguyên khi client ngắt kết nối qua `dispatcher_run_cleanups()` (`NFR-D1`).
    - *(Thread pool là COULD khi hoàn thành sớm các mục MUST).*
  - [x] **M1.5**: Cơ chế Heartbeat (`PING`/`PONG` đã có trong `fsp_server.c`) và `setsockopt(SO_RCVTIMEO)` mặc định `FSP_SOCKET_TIMEOUT_S = 30s` khi `accept()` (kèm `fsp_server_set_recv_timeout_ms()` cho test `test_idle_recv_timeout` trong `tests/test_network_core.c` — `NFR-D3`).
  - [x] **M1.6**: Viết test CTest Probe 1 (`test_packet.c`, `NFR-A4`): tách đúng 2 frame trong 1 buffer (dính gói) và ghép đúng frame nhận thành nhiều mảnh.
  - [x] **M1.7**: Kiểm thử tải đồng thời ≥ 5 client (`test_network_core.c` test 10 client × 50 req — `NFR-C1`) và sạch dưới TSan (`NFR-C3`).

---

### THÀNH VIÊN 2 (M2 - Bùi Đức Hiếu - 20235931): XÁC THỰC NGƯỜI DÙNG, PHIÊN & PHÂN QUYỀN
> **Trọng tâm:** Quản lý tài khoản, Salted SHA-256, Session Token, bảng kiểm tra quyền `can_access` (bước 0–7 theo SRS FR-6), `PERM_GET`/`PERM_SET` hỗ trợ đệ quy cho thư mục.

* **Tập tin chịu trách nhiệm:**
  * Header: `include/common/fsp_sha256.h`, `include/server/fsp_user.h`, `include/server/fsp_session.h`, `include/server/fsp_perm.h`, `include/server/fsp_auth_handler.h`
  * Source: `src/common/fsp_sha256.c`, `src/server/fsp_user.c`, `src/server/fsp_session.c`, `src/server/fsp_perm.c`, `src/server/fsp_auth_handler.c`
  * Test: `tests/test_auth_permissions.c`
* **Checklist Nhiệm vụ Chi tiết:**
  - [x] **M2.1**: Lưu trữ đĩa bền vững dạng JSON-lines (`users.json`, `permissions.json`) ghi nguyên tử qua file `.tmp` + `rename()` (`NFR-A5` — `SHOULD` đã chốt). *(Đã thống nhất theo `server_main.c`, SRS §8 và SDD §2.4: `storage/users.json` và `storage/permissions.json`.)*
  - [x] **M2.2**: Băm mật khẩu Salted SHA-256 (FIPS 180-4) bằng C thuần: salt 16 bytes từ `/dev/urandom` (`NFR-E3`), so sánh hash thời gian hằng, khóa tạm 5 phút sau 5 lần sai (`NFR-E4` — `SHOULD` đã chốt).
  - [x] **M2.3**: Quản lý phiên trong RAM (`fsp_session.c`): cấp token 64 hex, mutex (`NFR-C2`), timeout 30 phút (`NFR-E4`), và đã tự hủy token khi ngắt TCP đột ngột qua cleanup hook `vfs_disconnect()` trong `fsp_vfs.c` (`UC03`, `NFR-D1`, kiểm thử ở `FSP_M3_VFS_Commands::test_five_clients`). *(Có thể chuyển hook này sang `fsp_auth_handler.c` nếu tách riêng M2/M3.)*
  - [x] **M2.4**: Xử lý `AUTH_REGISTER`, `AUTH_LOGIN`, `AUTH_LOGOUT` (`fsp_auth_handler.c`): tạo quyền `/home/<username>` (`0755`, `PRIVATE`) kèm thư mục vật lý `./storage/server_root/home/<username>` qua `fsp_vfs_prepare_home()` (`UC01`, `FR-1.2`), thiết lập `cwd` phiên và trả kèm `"home"` khi login (`UC02`, SDD §3.4), đồng thời dọn upload dở nếu có khi login/logout.
  - [x] **M2.5**: Bộ máy phân quyền 9-bit Linux + Mức chia sẻ (`fsp_can_access`): đúng bảng quyết định bước 0–7 (`NFR-E2`).
  - [x] **M2.6**: `PERM_GET` và `PERM_SET` (`fsp_perm.c` hỗ trợ `grant`/`revoke` và `recursive=true` không chạm `/a-b` khi sửa `/a`; `fsp_auth_handler.c` xác thực `token` + quyền `READ`/`SHARE`, trả `"owner"` và TSV `username\tmask`, xử lý `grant_user`+`grant_mask`/`revoke_user` kiểm tra `404` trước khi ghi, đồng bộ với `fsp_client_api`, CLI `share`/`unshare`/`getperm`, `client_net` và GTK `gui_dialogs.c` — `UC13`).
  - [x] **M2.7**: Bộ test CTest Probe 2 & Probe 3 (`tests/test_auth_permissions.c`), kèm test tích hợp qua TCP thật giữa `fsp_auth_handler.c` và `fsp_client_api` / CLI / `client_net` / GUI login (`tests/test_client_api.c`, `test_client_cli.c`, `test_client_net.c`, `test_gui_login.c`).

---

### THÀNH VIÊN 3 (M3 - Vũ Nhật Minh Dương - 20235925): HỆ THỐNG FILE ẢO, TRUYỀN DỮ LIỆU & TÌM KIẾM
> **Trọng tâm:** VFS Sandbox (`realpath`), lệnh duyệt file FTP (`ls`, `cd`, `pwd`, `mkdir`, `rm`, `mv`), truyền file 64 KB (`.part` + CRC32), truyền thư mục đệ quy qua Manifest, tìm kiếm lọc theo quyền. Áp dụng **Contract-First Vertical-Slice TDD (RED → Min GREEN → REFACTOR)** + `@covers` + `CHECK_NO_FD_LEAK` / `CHECK_NO_PART_FILES`.

* **Tập tin chịu trách nhiệm:**
  * Header: `include/server/fsp_vfs.h`, `include/server/fsp_transfer.h`, `include/server/fsp_search.h`
  * Source: `src/server/fsp_vfs.c`, `src/server/fsp_transfer.c`, `src/server/fsp_search.c`
  * Test: `tests/test_vfs.c`, `tests/test_vfs_commands.c`, `tests/test_transfer.c`, `tests/test_search.c` (dựa trên [c11_test_template.c](TDD/templates/c11_test_template.c))
* **Checklist Nhiệm vụ Chi tiết:**
  - [x] **M3.1**: Xây dựng VFS Sandbox & `vfs_resolve` (`UC04`–`UC07`, `NFR-E1`):
    - Ánh xạ `/` → `./storage/server_root`, chuẩn hóa `.` và `..`, chặn vượt gốc ảo → `403`.
    - Kiểm tra `realpath()` + `openat(..., O_NOFOLLOW | O_CLOEXEC)` chống thoát sandbox/TOCTOU qua symlink (Probe 5, `tests/test_vfs.c`).
    - Tự tạo thư mục cha `./storage/server_root/home/<username>` qua `fsp_vfs_prepare_home()` (`UC01`) và thống nhất key JSON `DIR_PWD` (`"path"`) với M4.
  - [x] **M3.2**: Hiện thực lệnh duyệt file kiểu FTP (`UC04`–`UC07`, `tests/test_vfs_commands.c`):
    - `DIR_PWD`, `DIR_CHANGE` (kiểm tra `READ`), `DIR_LIST` (trả metadata kèm `username` & quyền từ M2, ẩn `*.part` và symlink), `DIR_MKDIR` (`0755`, `PRIVATE`), `FS_DELETE` (file / thư mục rỗng + `fsp_perm_remove`), `FS_RENAME` (cùng thư mục + `fsp_perm_rename` rollback nguyên tử).
  - [x] **M3.3**: Hiện thực truyền file phân khối 64 KB (`fsp_transfer.c`, `UC08`–`UC09`, `tests/test_transfer.c`):
    - Upload: `FILE_UPLOAD_REQ` (`WRITE`, `409` nếu trùng) → `<file>.part` (`NFR-A3`) → từng `FILE_CHUNK` kiểm tra CRC32 (`NFR-A2`) → `FILE_UPLOAD_FINISH` commit no-clobber bằng `linkat` + `unlinkat` + `fsp_perm_register(0644, PRIVATE)`.
    - Sai CRC32 hoặc ngắt kết nối (`on_disconnect` / logout / re-login) → hủy phiên, xóa sạch `.part` (`NFR-D1`).
    - Download: `FILE_DOWNLOAD_REQ` (`READ` trên chính file) → đọc từng khối ≤ 64 KB bằng bộ đệm cố định (`NFR-B1`, đã đo roundtrip 500 MB giữ RSS cố định `2628 KiB`), gửi `FILE_CHUNK` kèm CRC32, kiểm tra lại quyền/phiên mỗi chunk.
  - [x] **M3.4**: Hiện thực truyền thư mục đệ quy (`FOLDER_UPLOAD_REQ` / `FOLDER_DOWNLOAD_REQ`, `UC10`–`UC11`, tích hợp hoàn tất ở Wave 1):
    - Duyệt đệ quy `opendir`/`readdir`, bỏ symlink (`lstat`/`AT_SYMLINK_NOFOLLOW`), dựng Manifest.
    - Upload: tạo trước toàn bộ thư mục con + rollback pha 1 + đăng ký quyền → nhận từng file qua `M3.3`.
    - Download: chỉ đưa vào manifest mục có quyền `READ` (`NFR-E2`), báo lại `skipped` (`FR-4.3`).
  - [x] **M3.5**: Hiện thực tìm kiếm lọc theo quyền (`fsp_search.c`, `UC12`, tích hợp hoàn tất ở Wave 1):
    - Tìm chuỗi con không phân biệt hoa thường + lọc đuôi file (`FR-5.2` SHOULD), trả cột `owner` dạng `username`, tối đa 100 kết quả, phản hồi ≤ 1s trên LAN (`NFR-B3`).
    - Lọc 100% qua `fsp_can_access(user, vpath, READ)`: Zero-Leak file `PRIVATE` (`NFR-E2`).
  - [x] **M3.6**: Viết bộ test 4 tầng (gắn `@covers` v3.1, FD/`.part` hygiene) phủ Probe 4, Probe 5, Folder Transfer, Search và E2E An–Bình–Chi 3 cấp 20 file (`tests/test_vfs.c`, `test_vfs_commands.c`, `test_transfer.c`, `test_folder_transfer.c`, `test_search.c`, `test_client_api.c`), đạt **17/17 CTest PASS** qua `clang-format` 18.1.3, `Release`, `ASan+UBSan` (`NFR-G1`) & `TSan` (`NFR-C3`).

---

### THÀNH VIÊN 4 (M4 - Hà Đức Dương - 20235923): CLIENT SDK, GUI (GTK 3), CLI & TÍCH HỢP
> **Trọng tâm:** Tầng `fsp_client_api`, CLI client (`NFR-H2`), Desktop GUI GTK 3 (2 ngăn kiểu FileZilla, `pthread` + `g_idle_add()` không treo — `NFR-F1`), hộp thoại Quyền & Tìm kiếm, tích hợp & kiểm thử E2E.

* **Tập tin chịu trách nhiệm:**
  * Header: `include/client/fsp_client_api.h`, `include/client/fsp_cli.h`, `include/client/client_net.h`, `include/client/gui_login_logic.h`, `include/client/gui_main_logic.h`, `include/client/gui.h`
  * Source: `src/client_api/fsp_client_api.c`, `src/client_cli/cli_cmd.c`, `src/client_cli/cli_main.c`, `src/client_net.c`, `src/client_gui/gui_login_logic.c`, `src/client_gui/gui_login.c`, `src/client_gui/gui_main_logic.c`, `src/client_gui/gui_main.c`, `src/client_gui/gui_dialogs.c`
  * Test: `tests/test_client_api.c`, `tests/test_client_cli.c`, `tests/test_client_net.c`, `tests/test_gui_login.c`, `tests/test_gui_main.c`, `tests/test_concurrency.c`, kịch bản E2E qua CLI
* **Checklist Nhiệm vụ Chi tiết:**
  - [x] **M4.0**: Quản trị tài liệu dự án (`SRS.md` v3.1, `SDD.md` v2.1, `WBS.md` v2.1, `UC-CHECKLIST.md`, `NFR-CHECKLIST.md`, 13 đặc tả `uc-details/` v1.0, `LEARNING-ROADMAP.md`, `AGENTS.md`), cấu hình CI/CD (`ci.yml` có `ASan+UBSan` & `TSan`).
  - [x] **M4.0b**: Hoàn thiện Client SDK (`src/client_api/fsp_client_api.c`, đã scaffold ở `df70bf5`):
    - Đã có: `connect/disconnect/ping`, `login/register/logout`, `pwd/cd/mkdir/delete`, `set_perm` (`perm_bits`), streaming 64 KB `upload/download` (CRC32 + `.part`), `list`, `rename`, `get_perm`, `upload_folder/download_folder`, `search`, và bộ test 4 tầng `tests/test_client_api.c` sạch Release/ASan+UBSan/TSan.
  - [x] **M4.1**: Xây dựng CLI Client (`src/client_cli/cli_main.c`, `NFR-H2` — `SHOULD` đã chốt):
    - Đã hoàn thành `fsp_cli.h`, `cli_cmd.c`, `cli_main.c` hỗ trợ đủ 18 lệnh (`register`, `login`, `logout`, `ping`, `ls`, `cd`, `pwd`, `mkdir`, `rm`, `mv`, `put`, `get`, `putdir`, `getdir`, `find`, `chmod`, `getperm`, `help`, `quit`), bộ test 3 tầng `tests/test_client_cli.c` sạch Release/ASan+UBSan/TSan và smoke test E2E qua pipe với `fsp_server`.
  - [x] **M4.2**: Xây dựng kiến trúc Client đa luồng an toàn (`client_net.c`):
    - Đã hoàn thành `include/client/client_net.h` & `src/client_net.c` (hàng đợi FIFO + worker `pthread` + progress throttling `%` + callback seam cho GTK `g_idle_add()`), kèm bộ test 3 tầng `tests/test_client_net.c` sạch Release/ASan+UBSan/TSan.
  - [x] **M4.3**: Màn hình Đăng nhập & Đăng ký GTK (`gui_login.c`): khóa nút khi chờ phản hồi (`NFR-F3`), thông báo lỗi tiếng Việt rõ nghĩa (`NFR-F2`):
    - Đã hoàn thành `include/client/gui.h`, `include/client/gui_login_logic.h`, `src/client_gui/gui_login_logic.c`, `src/client_gui/gui_login.c`, `src/client_gui/gui_main.c` (`g_idle_add()` + khung phiên tối thiểu cho M4.4), build có điều kiện `fsp_client_gui` (GTK 3) trong `CMakeLists.txt` và bộ test headless `tests/test_gui_login.c` (`FSP_M4_GUI_Login`) sạch Release/ASan+UBSan/TSan.
  - [x] **M4.4**: Màn hình chính 2 ngăn (`gui_main.c`): Local (`opendir`/`readdir`), Remote (tên, kích thước, quyền, mức), thanh địa chỉ, `[↑]`, Upload/Download, vùng nhật ký (`NFR-F4`):
    - Đã hoàn thành `include/client/gui_main_logic.h`, `src/client_gui/gui_main_logic.c`, cập nhật `include/client/gui.h` & `src/client_gui/gui_main.c` (`GtkPaned` 2 ngăn Local/Remote, vùng `NHẬT KÝ LỆNH`, nút `[Làm mới]`/`[Upload →]`/`[← Download]`/`[Thư mục mới]`/`[Đổi tên]`/`[Xóa]`, khóa chống bấm lặp `NFR-F3`, thông báo lỗi tiếng Việt `NFR-F2`, tự đăng xuất khi `401`), biên dịch sạch `fsp_client_gui` (GTK 3) và bộ test headless `tests/test_gui_main.c` (`FSP_M4_GUI_Main`) đạt 10/10 CTest PASS trên Release/ASan+UBSan/TSan.
  - [x] **M4.5**: Bảng Hàng đợi truyền tải (`GtkCellRendererProgress` cập nhật `%` theo chunk 64 KB — `NFR-F4`):
    - Đã hoàn thành `gui_transfer_queue_init/add/on_progress/on_result` trong `gui_main_logic.{h,c}`, bảng `HÀNG ĐỢI TRUYỀN TẢI` (`GtkCellRendererProgress`) trong `gui_main.c` cập nhật `%` tại chỗ theo `CLIENT_EV_PROGRESS` qua `g_idle_add()`, và test `FSP_M4_GUI_Main` sạch Release/ASan+UBSan/TSan.
  - [x] **M4.6**: Hộp thoại Phân quyền (`r/w/s`, mức chia sẻ, `share_list` theo `username` + checkbox đệ quy) & Hộp thoại Tìm kiếm (từ khóa, đuôi file, nút Download trực tiếp — `UC12`):
    - Đã hoàn thành `src/client_gui/gui_dialogs.c`, `gui_perm_*` & `gui_search_normalize_input()` trong `gui_main_logic.{h,c}`, kích hoạt nút `[Quyền]` & `[Tìm kiếm]` trong `gui_main.c`, đồng bộ `CMD_PERM_GRANT`/`CMD_PERM_REVOKE` với M2 Server/Client API, biên dịch sạch `fsp_client_gui` và đạt 15/15 CTest PASS Release/ASan+UBSan/TSan.
  - [x] **M4.7**: Viết test đa luồng Probe 6 (`tests/test_concurrency.c`: ≥ 5 client đồng thời — `NFR-C1`) sạch dưới `ASan+UBSan` (headless, không ép ASan lên `libgtk3` — `NFR-G1`) & `TSan` (`NFR-C3`), gắn `@covers`:
    - Đã hoàn thành `tests/test_concurrency.c` (`FSP_M4_Concurrency_Probe6`: 6 `fsp_client_t` đồng thời + kiểm tra chéo `403`/`401`, 5 `client_net_t` worker đồng thời, và cô lập lỗi header dị dạng `NFR-D1` dưới tải), đạt 11/11 CTest PASS trên Release/ASan+UBSan/TSan *(kịch bản demo E2E đầy đủ SRS §3.4 có truyền file 500 MB sẽ chạy sau khi merge M3 Server)*.

---

## 3. LỘ TRÌNH THỰC HIỆN 2 TUẦN & 3 MỐC DEMO (2-WEEK SPRINT PLAN)

> Chi tiết mục tiêu từng ngày và nội dung tự kiểm tra kiến thức: xem [docs/archive/LEARNING-ROADMAP.md](archive/LEARNING-ROADMAP.md).

```
[Ngày 1-2] Chốt giao thức & JSON ──────► Nền tảng chung vững chắc
    │
[Ngày 3-5] Socket + Auth + VFS cơ bản ──► 🎯 MỐC 1 (Ngày 5): CLI Đăng nhập + Duyệt thư mục thật qua mạng
    │
[Ngày 6-10] Chunk 64KB + Quyền + GTK ──► 🎯 MỐC 2 (Ngày 10): Đủ 7 tính năng qua GUI GTK
    │
[Ngày 11-14] Sửa lỗi + ASan/TSan + Demo ► 🎯 MỐC 3 (Ngày 14): Sẵn sàng Báo cáo & Demo trước Giảng viên
```

| Cột mốc (Milestone) | Thời điểm | Tiêu chí nghiệm thu (Acceptance Criteria) |
| :--- | :---: | :--- |
| **Mốc 1: Thông luồng Mạng & CLI** | Cuối Ngày 5 | Server chạy `1 thread/client`. Dùng CLI client đăng ký, đăng nhập và gọi thành công `ls`, `cd`, `mkdir`, `pwd` qua kết nối TCP thật. |
| **Mốc 2: Tính năng Hoàn chỉnh trên GUI** | Cuối Ngày 10 | Toàn bộ 7 yêu cầu cốt lõi (`UC01`–`UC13`) hoạt động thông suốt qua giao diện GTK 2 ngăn. |
| **Mốc 3: Tổng duyệt Demo & Báo cáo** | Cuối Ngày 14 | Đạt 100% các mục trên [UC-CHECKLIST.md](uc-details/UC-CHECKLIST.md) và 27 mục trên [NFR-CHECKLIST.md](uc-details/NFR-CHECKLIST.md); chạy sạch `ASan+UBSan` (`NFR-G1`) & `TSan` (`NFR-C3`), hoàn thành demo An — Bình — Chi (SRS §3.4). |

---

## 4. QUY TẮC CẮT GIẢM NẾU CHẬM TIẾN ĐỘ

Nếu tiến độ gặp khó khăn, nhóm tuân thủ nghiêm ngặt thứ tự cắt giảm sau (**giữ nguyên 100% 20 NFR lõi & các mục MUST**):
1. **Cắt giảm cấp 1 (Mục `COULD`):** Bỏ thread pool (giữ `1 thread/client`); bỏ `chown` và đổi nhóm user (`FR-6.6`); bỏ kiểm tra SHA-256 toàn file (`FR-3.6`, giữ CRC32 từng chunk); bỏ kế thừa quyền thư mục cha (`FR-6.7`); bỏ kéo-thả GTK (`FR-7.8`).
2. **Cắt giảm cấp 2 (Mục `SHOULD` chưa cài đặt):** Bỏ lệnh `rm`/`mv` (`UC07`, `FR-2.5/2.6`); bỏ lọc tìm kiếm theo đuôi file (`FR-5.2`). *(Lưu ý: `NFR-A5` atomic JSON và `NFR-E4` lockout/TTL đã có sẵn ở M1/M2 nên không cắt; `NFR-H2` CLI và `NFR-F4` thanh `%` nên giữ để phục vụ demo.)*
3. **RANH GIỚI BẤT BIẾN:** Tuyệt đối không cắt bỏ bất kỳ mục nào trong 7 yêu cầu gốc (Đăng ký/đăng nhập, Lệnh FTP cơ bản, Upload/download file, Upload/download thư mục, Tìm kiếm có tải, Phân quyền Linux + mức chia sẻ, GUI 2 ngăn).

---

## 5. LỘ TRÌNH NÂNG CẤP TUẦN TỰ THEO WAVE (TRÊN `develop`)

Áp dụng quy trình **Contract-First Vertical-Slice TDD** (`plan-drift` → `adversarial-tdd` → `tdd-refactor` → `preflight-audit`) và bộ tiêu chuẩn cố định **A–F** tại [fsp-standards-framework.md](../.agents/skills/tdd-refactor/references/fsp-standards-framework.md):

- [x] **Wave 1 — Hoàn tất 100% Tier 1 MUST (`UC10`–`UC12`):** Tích hợp & rà soát `origin/feat/m3-filesystem-transfer` (`7805380`, `3d77bc5`), đổi `fsp_server_manifest_entry_t`, đồng bộ `SEARCH_QUERY` trả `username`, kiểm chứng E2E An–Bình–Chi 3 cấp 20 file, hoàn tất `tdd-refactor` + `preflight-audit` (**17/17 CTest PASS** `Release`/`ASan+UBSan`/`TSan` + `clang-format` 18.1.3).
- [ ] **Wave 2 — Tier 2 C11 Hardening (`tdd-refactor` Repo Audit M1 → M2 → M3 → M4):** Hoàn tất 9 mục hardening mã nguồn trong [NFR-CHECKLIST.md](uc-details/NFR-CHECKLIST.md) (`NFR-A5b/c/d`, `NFR-C2b/c/d`, `NFR-D3b`, `NFR-E3b`, `NFR-E4b`), xuất Báo cáo Refactor cho từng module và giữ 100% `ctest` xanh trên `Release`/`ASan+UBSan`/`TSan`.
- [ ] **Wave 3 — Tier 2 Verification (Stress & Boundary/Fuzz):** Đưa toàn bộ mục *Đề xuất test bổ sung* từ Wave 1–2 vào vòng RED mới (`NFR-G5`, `NFR-G6`: stress đa luồng `≥ 5` client tranh chấp & bộ ca biên/dị dạng cố định trong CTest).
- [ ] **Wave 4 *(Tùy chọn — Tier 3)*:** Chỉ kích hoạt sau khi xong Wave 1–3 và có ADR + xác nhận cập nhật SRS (SQLite/Hash Index, Full Multi-Role RBAC + Audit Log, TLS 1.3, ThreadPool/`epoll`).
