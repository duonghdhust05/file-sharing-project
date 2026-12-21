# ⚙️ M4 — LOW-LEVEL DESIGN (LLD): CLIENT SDK, GTK 3 GUI & CLI
## Cấu trúc Dữ liệu, Luồng E2E (Happy + Error), Tối ưu C11, SOLID/Patterns/TDD, Kết quả & Lộ trình Tiến hóa
### Phụ trách: Hà Đức Dương (`20235923`) · Nhánh: `feat/m4-gui-client`

> **Mục tiêu tài liệu:** Phân tích mức chi tiết toàn bộ mã nguồn C11 của phân hệ M4 (`fsp_client_api`, `fsp_i18n`, `client_net`, `gui_*_logic`, `gui_*`, `cli_*`): bố cục cấu trúc dữ liệu, quyền sở hữu sự kiện giữa 2 luồng, luồng E2E Happy Path + mọi nhánh Error/Exception/Failover, kỹ thuật tối ưu & đơn giản hóa, Design Patterns/SOLID/TDD, kết quả 64 bài test đã kiểm chứng, giới hạn kỹ thuật và lộ trình phát triển tương lai.
>
> **Đọc trước:** [01-domain-core-knowledge.md](01-domain-core-knowledge.md) · [02-high-level-design.md](02-high-level-design.md).

---

## 1. CẤU TRÚC DỮ LIỆU, QUYỀN SỞ HỮU GIỮA 2 LUỒNG & TRẠNG THÁI

| Cấu trúc | Tệp định nghĩa | Luồng sở hữu / Khóa | Vai trò & Bất biến sống còn (Invariants) |
| :--- | :--- | :--- | :--- |
| **`fsp_client_t`** | [fsp_client_api.h](../../../include/client/fsp_client_api.h) | Chỉ worker thread (GUI) hoặc main thread (CLI) truy cập | Giữ `fd`, `is_connected`, `is_logged_in`, `user_id`, `token[65]`, `current_dir[512]`, `home_dir[512]`, `group_dir[512]`, `last_error[256]`. Đóng kết nối / logout lập tức xóa trạng thái phiên. |
| **`struct client_net`** *(Opaque)* | [client_net.c](../../../src/client_net.c) | Hàng đợi `head/tail`, `stopping`, `resilience`, `endpoints[4]` bảo vệ bởi `mu` + `cv`; `cli` và `saved_user/pass/cwd` **độc quyền worker thread** | Tách rạch ròi dữ liệu chia sẻ và dữ liệu nội bộ worker để giảm khóa tối đa và sạch 100% dưới TSan. `saved_pass[129]` luôn bị xóa bởi `secure_zero()` khi thoát/logout/`401`/cạn retry. |
| **`client_cmd_t`** & **`client_net_event_t`** | [client_net.h](../../../include/client/client_net.h) | Bàn giao quyền sở hữu 1 chiều: UI → `cmd_node_t` (worker `free`); Worker → `client_net_event_t` (UI `client_net_event_free`) | **Zero Shared Mutable State giữa UI và Worker!** Mọi sự kiện truyền bản sao dữ liệu (`dir_entries`, `search_entries`, `perm_info`) kèm `req_id` định danh duy nhất. |
| **`gui_login_state_t`** & **`gui_main_state_t`** | [gui_login_logic.h](../../../include/client/gui_login_logic.h), [gui_main_logic.h](../../../include/client/gui_main_logic.h) | Độc quyền luồng chính GTK | Theo dõi `busy`, `nav_busy`, `op_busy`, `list_req_id`, `cd_req_id`, `op_req_id`, `remote_home`, `remote_group`. Mọi phản hồi mang `req_id` không khớp bị bỏ qua an toàn (`GUI_LOGIN_OUTCOME_IGNORE`). |
| **`gui_transfer_queue_t`** | [gui_main_logic.h](../../../include/client/gui_main_logic.h) | Độc quyền luồng chính GTK (tĩnh `items[64]`) | Lưu tiến trình `%`, `bytes_done/total`, `skipped`, `raw_error`, `status_text` của 64 tác vụ gần nhất; hỗ trợ dịch lại tại chỗ (`gui_transfer_queue_retranslate`) khi đổi EN↔VI. |
| **`fsp_gui_app_t`** | [gui.h](../../../include/client/gui.h) | Luồng GTK; riêng `atomic_bool closing` đọc bởi worker dispatch | `atomic_bool closing` đảm bảo khi người dùng đóng cửa sổ đúng lúc worker bắn sự kiện về, `gui_net_dispatch()` lập tức giải phóng `ev` và không đẩy `g_idle_add()` vào main loop đang tắt (`RT-M4-06`). |

---

## 2. LUỒNG E2E CHI TIẾT: HAPPY PATH + TOÀN BỘ NHÁNH ERROR / EXCEPTION

### 2.1. Luồng E2E Trọng tâm: Người dùng Thao tác Copy/Move với Folder Picker & Xử lý Trùng tên (`409`)

```mermaid
flowchart TD
    G1["1. User chọn mục ở ngăn Remote -> bấm [Copy] hoặc [Move] -> gui_dialog_picker_open()"]
    G1 --> G2["2. Dựng 2 gốc (Home mở sẵn & Server Root '/') -> gửi CMD_LIST lazy-load khi user mở thư mục con"]
    G2 --> G3["3. (Tùy chọn) User bấm [+ New Folder] -> gửi CMD_MKDIR -> tự thêm nút con vào GtkTreeStore"]
    G3 --> G4["4. User bấm [Copy Here] / [Move Here] -> gui_picker_validate_dest() (Sans-IO)"]
    G4 --> G5["5. Hợp lệ -> post CMD_COPY hoặc CMD_MOVE (conflict = FAIL) qua client_net_post()"]
    G5 --> G6["6. Worker chạy fsp_client_copy_ex() / fsp_client_move_ex() -> nhận phản hồi từ Server M3"]
    G6 --> G7{"Kết quả?"}
    G7 -->|"200 / 201 OK"| G8["7a. Đóng Folder Picker, ghi COMMAND LOG, gọi gui_main_request_remote_list()"]
    G7 -->|"409 Conflict"| G9["7b. Bật hộp thoại: Keep Both / Overwrite (ẩn nếu Copy trùng chính nó) / Cancel"]
    G9 -->|"Keep Both"| G10["Gửi lại CMD_COPY/MOVE với FSP_CONFLICT_RENAME -> 200/201 OK"]
    G9 -->|"Overwrite"| G11["Gửi lại CMD_COPY/MOVE với FSP_CONFLICT_OVERWRITE -> 200/201 OK"]
    G7 -->|"401 Unauthorized"| G12["7c. handle_session_expired(): đóng mọi dialog, reset_pending(), quay về Login"]
    G7 -->|"403 / 404 / 413 / Lỗi mạng"| G13["7d. fsp_i18n_format_error() dịch sạch theo EN/VI -> hiện Dialog Lỗi"]
```

### 2.2. Ma trận Toàn bộ Nhánh Lỗi & Ngoại lệ Phía Client (Fail-Closed & UX Resilience)

| Tình huống lỗi / Ngoại lệ | Lớp phát hiện | Hành vi thực tế trong mã nguồn M4 | NFR / ADR |
| :--- | :--- | :--- | :---: |
| Bấm đúp liên tiếp nút Sign In / Register / Save / Find | `gui_login_logic` / `gui_main_logic` | `busy == true` khóa nút (`gtk_widget_set_sensitive(FALSE)`) và bỏ qua yêu cầu mới cho đến khi đúng `pending_req_id` trả về. | `NFR-F3` |
| Nhập Host rỗng/có khoảng trắng, Port `0`/`99999`, User `<3` ký tự, Pass `<6` hoặc `>128B` | `gui_login_validate_input_lang()` | Báo lỗi đúng ngôn ngữ EN/VI tại `lbl_login_status`, **không gửi 1 byte nào lên mạng**. | `NFR-F2`, `NFR-E3b` |
| Thư mục Local không có quyền ghi khi Download | `fsp_client_download_file()` | Mở `<local>.part` **trước** khi gửi `FILE_DOWNLOAD_REQ` → lỗi ngay không làm lệch stream TCP. | `NFR-A3`, `NFR-D1` |
| Chunk tải về sai CRC32 hoặc đứt TCP giữa chừng | `fsp_client_download_file()` | Đóng và **`unlink(<local>.part)`**, trả lỗi `< 0`, Hàng đợi chuyển sang trạng thái *Failed*. | **Probe 4**, `NFR-A2/A3` |
| Server giả mạo gửi Manifest chứa `../evil` | `fsp_client_download_folder()` | Từ chối ngay đường dẫn thoát thư mục đích cục bộ. | **Probe 5**, `NFR-E1` |
| Lệnh `CMD_LOGOUT` khi socket đã đứt | `fsp_client_logout()` | Vẫn đóng socket, xóa `token` và đánh dấu `is_logged_in = false` (Fail-Closed). | `UC03`, `NFR-D1` |
| Phản hồi trễ đến sau khi user đã bấm Logout / hết phiên `401` | `gui_main_state_reset_pending()` | Toàn bộ `list_req_id`/`cd_req_id`/`op_req_id` bị xóa về `0` → phản hồi cũ bị bỏ qua êm, không bật popup lỗi đè lên màn hình Login (`RT-M4-07`). | `UC03`, `NFR-F3` |
| Đóng cửa sổ GUI đúng lúc worker đang bắn `CLIENT_EV_PROGRESS` | `fsp_gui_app_t.closing` (`atomic_bool`) | `gui_net_dispatch()` thấy `closing == true` → giải phóng `ev` ngay lập tức, rồi `client_net_stop()` join sạch worker thread (`RT-M4-06`). | `NFR-C3`, `NFR-G1` |
| Đứt kết nối mạng / Primary tắt nóng khi đang rỗi hoặc gọi lệnh đọc | `client_net.c` (`attempt_reconnect_mode2`) | Xoay sang `--backup` (backoff `0.5s→4s` ±15% jitter), tự Re-Auth + phục hồi `cwd` (fallback `home` nếu thư mục bị xóa), retry tối đa 1 lần cho lệnh chỉ đọc. | `NFR-D4` (`ADR-0001`) |
| Đứt mạng giữa lúc đang Upload / Download / Delete / Copy / Move | `client_net.c` (`is_idempotent_readonly_cmd`) | **Cấm retry mù** → trả lỗi `status < 0` cho UI; kết nối sau đó tự hồi phục ở nền cho các thao tác kế tiếp. | `NFR-A3`, `NFR-D4` |
| Re-Auth nhận `401` (đổi mật khẩu/lockout) hoặc cạn 4 vòng retry | `attempt_reconnect_mode2()` | **Dừng ngay lập tức**, gọi `clear_session_creds()` (`secure_zero` mật khẩu), phát `CLIENT_CONN_AUTH_FAILED`/`DISCONNECTED` để UI quay về màn hình Login. | `NFR-E4`, `NFR-D4` |
| Mở tab thứ 9 cho cùng tài khoản (`409`) hoặc ACL thứ 33 (`413`) | `fsp_i18n_format_error()` | Hiển thị thông điệp chuyên biệt bằng EN/VI về giới hạn 8 phiên PA1 (`409`) và giới hạn 32 người chia sẻ (`413`). | `ADR-0002`, `NFR-F2` |

---

## 3. ĐƠN GIẢN HÓA & TỐI ƯU HÓA LOW-LEVEL TRONG C11

### 3.1. Bảy Kỹ thuật Tối ưu & Phòng thủ Low-Level Đang Chạy trong Mã nguồn M4

1. **Progress Event Throttling (`on_net_progress` trong `client_net.c`):**
   * Giữ `last_pct` nguyên (`0..100`) để một phiên tải 500 MB (~8.000 chunk) chỉ cấp phát và đẩy tối đa **101** `client_net_event_t` qua `g_idle_add()`, giảm ~98.7% áp lực cấp phát heap & vẽ lại `GtkTreeView` trên luồng GTK!
2. **Kiểm tra Nhanh Socket Sống Không Chặn (`socket_is_alive` trong `client_net.c`):**
   * Dùng `recv(fd, &probe, 1, MSG_PEEK | MSG_DONTWAIT)` để tái sử dụng kết nối TCP chưa đăng nhập khi user bấm `Register` nhiều lần liên tiếp mà không phải bắt tay TCP lại từ đầu (`test_connect_reuses_live_unauth_socket_on_repeated_register`).
3. **Ngủ Backoff Có thể Đánh thức Tức thì (`wait_backoff_wakeable` với `CLOCK_MONOTONIC`):**
   * Thay vì gọi `sleep(4)` làm `client_net_stop()` bị treo 4 giây khi người dùng đóng app, worker chờ trên `pthread_cond_timedwait(&net->cv, &net->mu, &deadline)` và thoát ngay trong `< 1 ms` nếu có lệnh `CMD_DISCONNECT`/`CMD_LOGOUT`/`stopping`!
4. **Xóa Mật khẩu Chống Tối ưu hóa Compiler (`secure_zero` dùng `volatile`):**
   * Cả `client_net.c` và `gui_login_logic.c` đều xóa sạch buffer mật khẩu bằng vòng lặp qua con trỏ `volatile unsigned char *` để compiler `-O2`/`-O3` không được phép loại bỏ lệnh ghi 0 cuối đời biến (`test_m4_slice3_password_buffer_fully_zeroed`).
5. **Cập nhật Hàng đợi Tại chỗ Theo `req_id` (`update_queue_row` trong `gui_main.c`):**
   * Khi nhận `CLIENT_EV_PROGRESS`, GTK chỉ tìm đúng dòng có `QUEUE_COL_REQ_ID == req_id` để cập nhật 2 cột `%` và `status` thay vì xóa sạch và dựng lại toàn bộ bảng `GtkListStore` (giữ vị trí cuộn và chọn dòng mượt mà).
6. **Phân tích TSV Chống Tràn Cột Không Cấp phát Heap (`fsp_client_parse_*_tsv`):**
   * Các hàm tách dòng TSV kiểm tra chặt độ dài từng cột trước khi sao chép vào struct cố định; cột quá cỡ bị từ chối Fail-Closed (`test_tier1_tsv_parser_rejects_oversized_columns`).
7. **Sắp xếp Ngăn Local Thân thiện Người dùng (`gui_local_list_dir`):**
   * Liệt kê bằng `opendir`/`readdir`/`stat` bỏ `.`/`..`, dùng `qsort()` sắp xếp **thư mục lên trước tệp**, bên trong cùng loại xếp theo bảng chữ cái không phân biệt hoa/thường (`test_local_list_dir_sorting_and_fd_hygiene`).

### 3.2. Design Patterns & SOLID Hiện thực trong M4

* **Design Patterns:**
  * *Producer–Consumer Active Object (`client_net.c`):* Đóng gói 1 luồng worker riêng + hàng đợi FIFO + `client_cmd_t` (Command) + `client_net_event_t` (Async Result).
  * *Passive View / Sans-IO MVVM (`gui_*_logic.c` vs `gui_*.c`):* Toàn bộ logic kiểm tra, chuyển trạng thái và định dạng nằm trong tầng logic thuần C11; tầng GTK chỉ binding widget ↔ struct.
  * *Dependency Injection / Callback Seam (`client_net_dispatch_fn`, `fsp_progress_cb`):* Cho phép `client_net` chạy trên GTK (`g_idle_add`) lẫn chạy trên CTest headless không cần 1 dòng `#ifdef`.
  * *Singleton Dictionary (`fsp_i18n.c`):* 1 bảng chuỗi tĩnh bất biến cho cả GUI lẫn CLI.
* **SOLID trong C11:**
  * **S (SRP):** Tách rõ 4 lớp (`fsp_client_api` = wire SDK · `fsp_i18n` = ngôn ngữ · `client_net` = threading & resilience · `gui_*_logic` = state machine UI · `gui_*.c` = GTK widgets · `cli_*.c` = REPL).
  * **O (OCP):** Thêm lệnh mới (`CMD_COPY`, `CMD_MOVE`, `CMD_PERM_GRANT`) chỉ cần thêm nhánh trong `client_cmd_type_t` mà không đổi cơ chế hàng đợi/resilience hay `g_idle_add()`.
  * **I (ISP):** `fsp_client_cli` chỉ link `fsp_cli_core` + `fsp_client_api` + `fsp_client_net`, **không bao giờ kéo phụ thuộc `gtk+-3.0` hay X11** (`NFR-H2`).
  * **D (DIP):** `client_net` phụ thuộc vào trừu tượng callback `client_net_dispatch_fn` chứ không phụ thuộc vào `gui.h` hay GLib!

---

## 4. KẾT QUẢ ĐÃ KIỂM CHỨNG THỰC TẾ (6 SUITE CTEST CỦA M4 — 64 HÀM TEST)

Toàn bộ **6 suite CTest** của M4 (tổng cộng **64 hàm test**) chạy **100% PASS** trên `Release`, `ASan+UBSan` (`NFR-G1`) và `TSan` (`NFR-C3`):

| CTest Target | Tệp test | Số hàm test | Nội dung kiểm chứng thực tế trên `HEAD` |
| :--- | :--- | :---: | :--- |
| **`FSP_M4_Client_API`** | [test_client_api.c](../../../tests/test_client_api.c) | **17** | Sans-IO chunk pack/unpack & 4 parser TSV (chặn cột quá cỡ); wire test `list/rename/search`, multi-chunk upload/download + **Probe 4**; folder upload/download (kèm trailing `/`, chặn manifest traversal **Probe 5**, chặn rel_path quá cỡ); loopback thật với server M1+M2+M3: auth, **Probe 3** share_list, kịch bản **E2E An–Bình–Chi**, mật khẩu 128B có escape, tìm 100 kết quả đường dẫn dài, mở `.part` lỗi không desync TCP, logout trên socket đứt, Group Workspace. |
| **`FSP_M4_Client_CLI`** | [test_client_cli.c](../../../tests/test_client_cli.c) | **5** | Tokenizer ngoặc kép/escape, 23 lệnh tích hợp wire & loopback auth/perm thật, đổi ngôn ngữ `lang en`/`vi`, `chmod` giữ nguyên `sharing_level` và `cd` in đường dẫn chuẩn hóa. |
| **`FSP_M4_Client_Net`** | [test_client_net.c](../../../tests/test_client_net.c) | **11** | Lifecycle & safe stop, async progress throttling, loopback M1+M2; toàn bộ **`NFR-D4`**: config & `--backup` parsing, heartbeat 10s giữ phiên sống qua timeout server, primary restart → Mode 2 Re-Auth + CWD restore, **Active-Standby failover đạt `RPO = 0` & `RTO ≤ 5s`**, half-open blackhole timeout + failover, chặn retry lệnh upload, `401` tường minh xóa sạch credentials & không silent re-auth, tái sử dụng socket sống khi register lặp. |
| **`FSP_M4_GUI_Login`** | [test_gui_login.c](../../../tests/test_gui_login.c) | **7** | Validate form, định dạng lỗi EN/VI, máy trạng thái khóa double-submit (`NFR-F3`), tích hợp login server thật, kiểm tra từ điển `fsp_i18n`, mật khẩu biên 128B, chứng minh buffer password bị xóa trắng 100% (`secure_zero`). |
| **`FSP_M4_GUI_Main`** | [test_gui_main.c](../../../tests/test_gui_main.c) | **15** | Duyệt & sắp xếp Local pane (0 FD leak), tiện ích path, format size/perm/level, lỗi EN/VI + Command Log, máy trạng thái `nav_busy`/`op_busy`, vòng đời Transfer Queue + eviction 64 dòng + dịch lại EN/VI, mapping bit hộp thoại Quyền, chuẩn hóa Tìm kiếm, `CLIENT_EV_CONN_STATE` i18n, `reset_pending` chặn phản hồi trễ, phím tắt Home/Group Workspace, Copy/Move & Folder Picker validation + conflict i18n. |
| **`FSP_M4_Concurrency_Probe6`** | [test_concurrency.c](../../../tests/test_concurrency.c) | **9** | **Probe 6:** 6 `fsp_client_t` đồng thời + kiểm tra chéo `401`/`403`; 5 `client_net_t` worker đồng thời; cô lập lỗi frame rác dưới tải; **6 kịch bản Stress Race (`NFR-G5`):** đăng ký trùng, upload file/thư mục trùng đích (`409`), `rename`/`delete` đụng upload đang chạy (`409` busy), bão ngắt kết nối giữa chunk (0 `.part` sót), và lockout + `PERM_*` storm sạch dưới TSan! |

---

## 5. GIỚI HẠN KỸ THUẬT HIỆN TẠI PHÍA CLIENT (KNOWN LIMITS — [SDD §7.4](../../pdf-document/SDD.md#74-giới-hạn-đã-biết-phía-client-rà-soát-đợt-2-m4))

1. **Một hàng đợi tuần tự trên 1 kết nối TCP (`client_net`):** Khi đang upload/download file 500 MB, mọi lệnh Remote mới (`DIR_LIST`, `SEARCH_QUERY`) xếp sau trong FIFO queue đến khi truyền xong (ngăn Local vẫn mượt 100%, GUI không treo).
2. **Failover giữa phiên (Mode 2) áp dụng cho `fsp_client_gui`, chưa cho `fsp_client_cli` (`RT-M4-11`):** CLI dùng `--backup` để xoay vòng chọn server lúc kết nối ban đầu, chưa tự Re-Auth giữa phiên trong vòng REPL đồng bộ.
3. **Ngưỡng tĩnh phía Client (`RT-M4-12`):** `CMD_LIST` / CLI `ls` tối đa `256` mục; `gui_local_list_dir` và manifest tải thư mục tối đa `1024` mục; bảng `TRANSFER QUEUE` tối đa `64` dòng.
4. **Phạm vi ngăn Local (`RT-M4-13`):** Ngăn Local phục vụ duyệt thư mục và chọn mục Upload (`UC08`, `UC10`), chưa hỗ trợ sửa/xóa file trên máy cục bộ hay kéo-thả Drag & Drop (`FR-7.8` = `COULD`, `NFR-F5` = loại).
5. **Tranh chấp PA1 khi Primary đứt half-open (`RT-M4-14`):** Nếu tài khoản đã dùng đúng 8/8 phiên và 1 kết nối cũ rơi vào half-open trên Primary, worker Mode 2 sẽ backoff cho tới khi Primary thu hồi slot sau 30s `SO_RCVTIMEO` (hoặc cạn 4 vòng retry thì báo mất kết nối).

---

## 6. LỘ TRÌNH TỐI ƯU & TIẾN HÓA TƯƠNG LAI (LLD → HLD → PRODUCTION)

```mermaid
flowchart LR
    NOW["Hiện tại (As-Built v1.0)<br/>4-Layer Client · Single Worker FIFO<br/>GTK 3 + X11-Free CLI · Mode 2 Resilience"]
    P1["Pha 1: Tối ưu LLD<br/>• Nút Cancel truyền file đang chạy (cancel flag)<br/>• Tăng/động hóa cap DIR_LIST (>256 mục)<br/>• Tính tốc độ truyền (MB/s) & ETA trong Queue<br/>• Đưa Mode 2 Reconnect dùng chung cho CLI"]
    P2["Pha 2: Tiến hóa HLD<br/>• Tách 2 kênh: Control Worker + Transfer Worker Pool<br/>  (Duyệt Remote mượt trong lúc tải nhiều file song song!)<br/>• Drag & Drop giữa 2 ngăn + Pause/Resume transfer<br/>• Tích hợp TLS Client + xác thực chứng chỉ server"]
    P3["Pha 3: Tầng Ứng dụng & Đa nền tảng<br/>• Nâng cấp GTK 4 / Cross-Platform (macOS/Windows native)<br/>• Local Sync Daemon (kiểu Dropbox/OneDrive)<br/>• Lưu cấu hình Profile kết nối & Keyring OS"]

    NOW -->|"Trigger: Nhu cầu hủy transfer lớn<br/>hoặc thư mục > 256 mục"| P1
    P1 -->|"Trigger: Cần truyền nhiều file song song<br/>& duyệt Remote không chờ"| P2
    P2 -->|"Trigger: Phát hành sản phẩm đa nền tảng<br/>& đồng bộ tự động nền"| P3
```

| Pha | Điều kiện kích hoạt (Trigger) | Giải pháp nâng cấp cụ thể | Lợi ích kỹ thuật |
| :---: | :--- | :--- | :--- |
| **1 (LLD)** | Người dùng tải nhầm file 500 MB muốn bấm hủy ngay giữa chừng | Thêm cờ `atomic_bool cancel_transfer` cho `req_id` đang chạy để `fsp_progress_cb` trả mã hủy → đóng/xóa `.part` và cắt phiên truyền trong `< 100 ms`; bổ sung đo tốc độ `MB/s` & `ETA` bằng `CLOCK_MONOTONIC` trong `gui_transfer_item_t`. | Trải nghiệm giống FileZilla thực thụ mà không cần đổi giao thức server. |
| **1 (LLD)** | Thư mục Remote có `> 256` mục | Cấp phát động mảng `dir_entries` theo `"count"` trả về từ dòng 1 JSON của `DIR_LIST` thay vì mảng cố định `256`. | Hiển thị đầy đủ mọi mục server trả về trong khung 128 KB. |
| **2 (HLD)** | Người dùng muốn duyệt thư mục Remote hoặc chạy `Search` **trong khi** đang tải tệp 500 MB (giống FileZilla) | **Tách Dual-Worker Pool trong `client_net`:** 1 `control_worker` chuyên `LIST/CD/PERM/SEARCH` và 1–2 `transfer_worker` mở kết nối TCP riêng (dùng 1 trong 8 slot PA1 có sẵn!) chuyên `UPLOAD/DOWNLOAD`. | Xóa sổ hoàn toàn Head-of-Line Blocking trên giao diện mà **server M1–M3 đã hỗ trợ sẵn nhờ PA1 8 phiên/user**! |
| **3 (System)** | Mở rộng ra người dùng Windows/macOS và bảo mật lưu trữ mật khẩu | Dùng OS Secret Service (`libsecret` / Keychain) thay vì giữ mật khẩu trong RAM, nâng cấp lên GTK 4 hoặc Web/Desktop đa nền tảng, và thêm chế độ đồng bộ thư mục tự động (`inotify` + manifest diff). | Tiến hóa từ công cụ FTP-like sang giải pháp đồng bộ đám mây hoàn chỉnh. |
