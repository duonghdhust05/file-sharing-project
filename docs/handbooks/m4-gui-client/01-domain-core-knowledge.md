# 🖥️ M4 — DOMAIN CORE KNOWLEDGE: CLIENT SDK, GTK 3 GUI & CLI
## Lộ trình Làm chủ Client SDK, Bất đồng bộ GTK 3, Sans-IO, i18n & Resilience Mode 2 (Low → High)
### Phụ trách: Hà Đức Dương (`20235923`) · Nhánh: `feat/m4-gui-client`

> **Mục tiêu tài liệu:** Trang bị cho thành viên M4 (và cả nhóm) toàn bộ bản chất kỹ thuật phía Client trong C11: từ cách đóng gói giao thức FSP thành SDK dùng chung (`fsp_client_api`), thiết kế hệ thống đa ngôn ngữ sạch 100% (`fsp_i18n`), xây dựng luồng mạng bất đồng bộ chịu lỗi (`client_net` + `g_idle_add()`), tách nghiệp vụ UI theo mẫu **Sans-IO** để chạy sạch ASan/TSan không cần X11, cho tới cách xây dựng CLI 23 lệnh và Desktop GUI GTK 3 hai ngăn lấy cảm hứng từ FileZilla & Google Drive.
>
> **Đọc trước:** [SRS.md](../../pdf-document/SRS.md) (`FR-7`, `§6`, `NFR-D4`, `NFR-F1`–`F4`) và [Onboarding & Setup Guide](../common/onboarding-setup-guide.md).

---

## 1. BỨC TRANH VAI TRÒ CỦA M4 TRONG HỆ THỐNG FSP

**M4 là "bộ mặt trải nghiệm người dùng và cầu nối tích hợp toàn hệ thống"**: vừa biến giao thức nhị phân FSP của M1–M3 thành công cụ thực sự dễ dùng (Desktop GUI GTK 3 + CLI), vừa giữ vai trò **Integration & Verification Lead** kết nối cả 4 phân hệ thành 17/17 CTest xanh.

* **Bản đồ tệp tin thuộc sở hữu của M4 trên `HEAD`:**

| Lớp kiến trúc M4 | Header | Triển khai C11 | Bộ Test Kiểm chứng |
| :--- | :--- | :--- | :--- |
| **Lớp 1: Client SDK & i18n** | [fsp_client_api.h](../../../include/client/fsp_client_api.h), [fsp_i18n.h](../../../include/client/fsp_i18n.h) | [fsp_client_api.c](../../../src/client_api/fsp_client_api.c), [fsp_i18n.c](../../../src/client_api/fsp_i18n.c) | [test_client_api.c](../../../tests/test_client_api.c) |
| **Lớp 2: Luồng mạng & Resilience** | [client_net.h](../../../include/client/client_net.h) | [client_net.c](../../../src/client_net.c) | [test_client_net.c](../../../tests/test_client_net.c) |
| **Lớp 3: Sans-IO UI Logic** | [gui_login_logic.h](../../../include/client/gui_login_logic.h), [gui_main_logic.h](../../../include/client/gui_main_logic.h) | [gui_login_logic.c](../../../src/client_gui/gui_login_logic.c), [gui_main_logic.c](../../../src/client_gui/gui_main_logic.c) | [test_gui_login.c](../../../tests/test_gui_login.c), [test_gui_main.c](../../../tests/test_gui_main.c) |
| **Lớp 4a: CLI Client (X11-free)** | [fsp_cli.h](../../../include/client/fsp_cli.h) | [cli_cmd.c](../../../src/client_cli/cli_cmd.c), [cli_main.c](../../../src/client_cli/cli_main.c) | [test_client_cli.c](../../../tests/test_client_cli.c) |
| **Lớp 4b: Desktop GUI GTK 3** | [gui.h](../../../include/client/gui.h) | [gui_main.c](../../../src/client_gui/gui_main.c), [gui_login.c](../../../src/client_gui/gui_login.c), [gui_dialogs.c](../../../src/client_gui/gui_dialogs.c) | *(Build có điều kiện qua `pkg-config gtk+-3.0`)* |
| **Tích hợp & Probe 6** | — | — | [test_concurrency.c](../../../tests/test_concurrency.c) |

* **Các NFR sống còn M4 bảo vệ:** `NFR-D4` (Resilience Mode 2 + Active-Standby Failover, [ADR-0001](../../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md)), `NFR-F1` (GUI không treo khi tải 500 MB), `NFR-F2` (song ngữ EN/VI đồng nhất 100%), `NFR-F3` (chống bấm lặp bằng khóa `req_id`), `NFR-F4` (hàng đợi `%` 64 KB + Command Log), `NFR-H2` (CLI độc lập X11), `NFR-G1`/`C3` (64 test M4 sạch ASan+UBSan & TSan).

---

## 2. LỘ TRÌNH LÀM CHỦ KIẾN THỨC THEO 6 TẦNG (LOW → HIGH)

```mermaid
flowchart BT
    L1["Tầng 1: Client SDK (fsp_client_api) & An toàn Giao thức Phía Client<br/>(23 ops · .part trước REQ · TSV Parsers)"] --> L2["Tầng 2: Bản địa hóa Song ngữ EN/VI & Chuẩn hóa Lỗi (fsp_i18n)<br/>(Không trộn ngôn ngữ · Contextual Errors)"]
    L2 --> L3["Tầng 3: Hàng đợi Producer–Consumer (pthread + cond) & Resilience Mode 2<br/>(client_net.c · Heartbeat · Backoff · secure_zero)"]
    L3 --> L4["Tầng 4: GTK 3 Main Loop, Nguyên tắc Đơn luồng & g_idle_add()<br/>(NT6 · atomic_bool closing · GtkTreeView)"]
    L4 --> L5["Tầng 5: Kiến trúc Sans-IO UI Logic & CLI Độc lập X11<br/>(gui_*_logic.c · cli_cmd.c · Headless ASan/TSan)"]
    L5 --> L6["Tầng 6: Sổ tay Đọc hiểu, Config & Tự kiểm tra Bảo vệ M4<br/>(Cookbook & Defense Q&A)"]
```

---

### TẦNG 1 — CLIENT SDK (`fsp_client_api.c`) & PHÒNG THỦ LỆCH LUỒNG TCP

1. **Đóng gói Giao thức 23 Thao tác:** Thay vì để CLI và GUI tự đóng gói JSON hay tự gọi `fsp_send_frame()`, toàn bộ 23 thao tác mạng (`connect`, `ping`, `register`, `login`, `logout`, `pwd`, `list`, `cd`, `mkdir`, `delete`, `rename`, `copy_ex`, `move_ex`, `upload_file`, `download_file`, `upload_folder`, `download_folder`, `search`, `get_perm`, `set_perm`, `grant_perm_ex`, `revoke_perm`) tập trung vào 1 thư viện `libfsp_client_api.a`.
2. **Chi tiết phòng thủ kinh điển — Mở file `.part` cục bộ TRƯỚC khi gửi `FILE_DOWNLOAD_REQ`:**
   * *Điều gì xảy ra nếu viết ngây thơ:* Client gửi `FILE_DOWNLOAD_REQ` → server trả `200` rồi bắn liên tiếp 100 frame `FILE_CHUNK` xuống ống TCP → lúc này client mới `fopen("/readonly/file.part", "wb")` và nhận lỗi quyền ghi! Nếu client thoát luôn mà không đọc 100 frame đang chờ trong TCP buffer, **toàn bộ kết nối TCP bị lệch khung (desync)** cho mọi lệnh tiếp theo!
   * *Cách M4 chặn đứng:* Mở `<local_path>.part` trước khi gửi `FILE_DOWNLOAD_REQ`; nếu không tạo được tệp cục bộ thì dừng ngay tại máy client mà không chạm 1 byte nào lên mạng (được kiểm chứng ở `test_m4_slice1_download_unwritable_dir_no_desync`).
3. **Phòng thủ Path Traversal ngược từ Server (`Probe 5` phía Client):**
   * Khi gọi `fsp_client_download_folder()`, client không tin mù quáng manifest nhận về từ server: mọi `rel_path` có `..` hoặc bắt đầu bằng `/` bị từ chối ngay (`test_m4_probe5_download_folder_rejects_malicious_manifest`).
4. **Fail-Closed khi truyền `mode` bát phân sai:** `fsp_client_set_perm()` kiểm tra chặt chuỗi octal `"0644"` (từ chối `"0888"`, `"abc"`) và khi bỏ qua `level == NULL` (ví dụ CLI `chmod file 0600`) thì không tự ý ghi đè `sharing_level` hiện tại của tệp.

---

### TẦNG 2 — HỆ THỐNG ĐA NGÔN NGỮ SẠCH 100% (`fsp_i18n.c` — `NFR-F2`)

* **Vấn đề thực tế:** Server gửi thông điệp lỗi trong trường `"error"` bằng 1 ngôn ngữ cố định, còn người dùng GUI/CLI có thể chọn **English (mặc định)** hoặc **Tiếng Việt** và chuyển đổi trực tiếp giữa chừng! Nếu ghép thẳng `raw_detail` từ server lên giao diện sẽ sinh ra lỗi "nửa Anh nửa Việt".
* **Cách `fsp_i18n` giải quyết triệt để:**
  * Toàn bộ hơn 160 chuỗi UI và CLI được lập chỉ mục bằng `enum fsp_msg_id_t` trong [fsp_i18n.h](../../../include/client/fsp_i18n.h) — 1 nguồn sự thật duy nhất cho cả GUI lẫn CLI.
  * Hàm **`fsp_i18n_format_error(lang, op_ctx, status, raw_detail, out, out_size)`** phân loại theo **ngữ cảnh thao tác (`FSP_ERR_CTX_LOGIN`, `REGISTER`, `PERM`, `TRANSFER`, `CONNECT`, `GENERAL`) + mã trạng thái (`400/401/403/404/409/413/500`)** và phát hiện ngữ nghĩa đặc biệt (lockout 5 phút, trần 8 phiên PA1 `409`, giới hạn 32 ACL `413`) để sinh câu thông báo **sạch 100% theo `lang` đang chọn** mà không nối chuỗi thô từ server!

---

### TẦNG 3 — LUỒNG MẠNG BẤT ĐỒNG BỘ & ĐỘNG CƠ RESILIENCE MODE 2 (`client_net.c`)

1. **Hàng đợi Lệnh FIFO Producer–Consumer:**
   * Luồng UI (Producer) gọi `client_net_post()` khóa `net->mu`, cấp `req_id` tăng dần (`1, 2, 3...`), nối `cmd_node_t` vào đuôi danh sách `head/tail`, gọi `pthread_cond_signal(&net->cv)` rồi trả về **ngay lập tức (< 1 micro-giây)**.
   * Luồng Worker (Consumer) chờ trên `pthread_cond_timedwait(&net->cv, &net->mu, &deadline)` dùng **`CLOCK_MONOTONIC`** (để không bị ảnh hưởng khi chỉnh giờ hệ thống).
2. **4 Trụ cột Resilience Mode 2 ([ADR-0001](../../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) — `NFR-D4`):**
   * **Heartbeat `PING`/`PONG` 10 giây:** Khi hàng đợi rỗi đủ `heartbeat_ms = 10000 ms`, worker tự gửi `PING` giữ phiên sống dưới ngưỡng `SO_RCVTIMEO = 30s` của server!
   * **Bounded Exponential Backoff + Jitter ±15%:** Khi kết nối đứt, worker thử lại tối đa `max_retries = 4` vòng với độ trễ `0.5s → 1s → 2s → 4s` cộng nhiễu ngẫu nhiên ±15% (tránh hiện tượng *Thundering Herd* — hàng chục client cùng đập lại server đúng cùng 1 mili-giây). Độ trễ dùng `wait_backoff_wakeable()` nên nếu user bấm *Cancel/Logout/Đóng cửa sổ* thì thoát ngay lập tức không phải chờ ngủ hết 4 giây!
   * **Active-Standby Endpoint Failover (`FSP_MAX_ENDPOINTS = 4`):** Xoay vòng qua danh sách `[primary, backup1, backup2, backup3]` cấu hình từ `--backup host:port`.
   * **Seamless Re-Auth + CWD Restore + `secure_zero()`:** Giữ thông tin đăng nhập tạm chỉ trong RAM riêng của worker để tự `AUTH_LOGIN` + `DIR_CHANGE(saved_cwd)` (nếu thư mục cũ đã bị xóa trả `404`/`403` thì lùi an toàn về `home`). Mật khẩu tạm bị **xóa trắng bắt buộc qua `volatile unsigned char *` (`secure_zero`)** trên mọi nhánh thoát (`LOGOUT`, `DISCONNECT`, `401`, cạn retry, `client_net_stop`) — dùng `volatile` để trình biên dịch ở `-O2` không tối ưu hóa xóa mất lệnh xóa mật khẩu (*Dead Store Elimination*)!
3. **Ranh giới An toàn Chống Gây Hại (Safety Guards):**
   * **Chỉ lệnh chỉ đọc thuần (`is_idempotent_readonly_cmd`):** `PING`, `PWD`, `LIST`, `CD`, `SEARCH`, `PERM_GET` mới được tự thử lại 1 lần sau khi nối lại.
   * **Cấm tuyệt đối auto-retry lệnh ghi/truyền file** (`UPLOAD`, `DOWNLOAD`, `DELETE`, `MKDIR`, `RENAME`, `COPY`, `MOVE`, `PERM_SET`) → Fail-Closed ngay để không bao giờ ghi trùng hay hỏng file (`NFR-A3`).
   * **Dừng ngay lập tức khi nhận `401`/`403`/`400`** lúc Re-Auth (không lặp retry làm tự kích hoạt khóa tài khoản 5 lần `NFR-E4`) và xóa sạch mật khẩu ngay!

---

### TẦNG 4 — GTK 3 MAIN LOOP, NGUYÊN TẮC ĐƠN LUỒNG & `g_idle_add()` (NT6 — `NFR-F1`)

* **Tại sao GTK 3 (và hầu hết thư viện GUI như Qt, Win32, Android UI) là Đơn luồng?**
  * Mọi widget (`GtkTreeView`, `GtkListStore`, `GtkLabel`, `GtkProgressBar`) không có khóa mutex nội bộ. Nếu luồng mạng `pthread` gọi trực tiếp `gtk_label_set_text()`, chương trình sẽ hỏng bộ nhớ GTK và `SIGSEGV` ngẫu nhiên!
  * Ngược lại, nếu gọi `recv()` trên luồng GTK Main Loop, vòng lặp vẽ lại màn hình bị đứng hình → cửa sổ bị hệ điều hành gắn nhãn **"Not Responding"**.
* **Cầu nối chuẩn xác `g_idle_add()` (`gui_main.c`):**
  1. Worker `client_net` cấp phát `client_net_event_t *ev` trên heap và gọi `dispatch_fn(ev, app)`.
  2. Hàm `gui_net_dispatch()` kiểm tra `atomic_load(&app->closing)` (nếu app đang đóng thì `client_net_event_free(ev)` ngay, không nhồi thêm callback!) rồi bọc vào `gui_idle_payload_t` và gọi **`g_idle_add(on_idle_net_event, payload)`**.
  3. Chính **luồng chính GTK** tự lấy `payload` ra ở vòng lặp kế tiếp, cập nhật widget an toàn, gọi `client_net_event_free(ev)`, `free(payload)` và trả về **`G_SOURCE_REMOVE` (`FALSE`)** để callback chỉ chạy đúng 1 lần!
* **Giảm tải UI bằng Progress Throttling (`on_net_progress` trong `client_net.c`):**
  * Tải tệp 500 MB có ~8.000 chunk 64 KB. Nếu mỗi chunk đều gọi `g_idle_add()`, hàng đợi sự kiện GTK sẽ ngập 8.000 sự kiện!
  * `client_net.c` giữ `pctx->last_pct` và **chỉ phát `CLIENT_EV_PROGRESS` khi phần trăm nguyên `0..100` thực sự thay đổi** → cả tệp 500 MB chỉ phát tối đa **101 sự kiện UI**!

---

### TẦNG 5 — KIẾN TRÚC SANS-IO UI LOGIC & CLI ĐỘC LẬP X11

* **Tại sao tách `gui_login_logic.c` và `gui_main_logic.c` khỏi `gui_login.c` / `gui_main.c`?**
  * Thứ nhất, `libgtk-3` và X11/Wayland chứa hàng trăm biến singleton không giải phóng khi thoát → không thể chạy `-fsanitize=address` (ASan) sạch lên binary GTK (`NFR-G1`, `NFR-G4`) và không chạy được trên máy chủ CI headless không màn hình!
  * Thứ hai, bằng cách tách toàn bộ kiểm tra form, máy trạng thái khóa `busy` theo `req_id`, hàng đợi `gui_transfer_queue_t`, bộ chuẩn hóa tìm kiếm/phân quyền/Folder Picker sang 2 thư viện tĩnh **không `#include <gtk/gtk.h>`**, M4 kiểm thử được **100% logic UI dưới Release, ASan+UBSan và TSan** (`FSP_M4_GUI_Login` + `FSP_M4_GUI_Main`)!
* **CLI Client (`fsp_client_cli` — `NFR-H2`):** Tách `cli_cmd.c` (tokenizer hỗ trợ dấu ngoặc kép `"my file.txt"` & escape `\"`, cùng 23 lệnh) khỏi `cli_main.c` (vòng lặp REPL đọc `stdin` + parse `--host/--port/--backup/--lang`) nên cũng test được 100% headless bằng `FILE *out / FILE *err` (`fmemopen` / `tmpfile`)!

---

### TẦNG 6 — SỔ TAY ĐỌC HIỂU, CONFIG CODE M4 & CÂU HỎI TỰ KIỂM TRA

| Yêu cầu cấu hình / Chỉnh sửa | Tệp đích | Hằng số / Tham số | Lưu ý |
| :--- | :--- | :--- | :--- |
| **Đổi ngôn ngữ mặc định hoặc lúc chạy** | CLI flags · [fsp_i18n.h](../../../include/client/fsp_i18n.h) | `--lang en\|vi` (mặc định `FSP_LANG_EN`) | Trên GUI đổi trực tiếp bằng dropdown Language |
| **Thêm máy chủ dự phòng (Failover)** | CLI flags · [client_net.h](../../../include/client/client_net.h) | `--backup host:port` (`FSP_MAX_ENDPOINTS = 4`) | `client_net_parse_endpoint()` kiểm tra port `1..65535` |
| **Chỉnh chu kỳ Heartbeat / Backoff / Timeout client** | [client_net.h](../../../include/client/client_net.h) · [client_net.c](../../../src/client_net.c) | `client_net_default_resilience()` (`10s`, `0.5s..4s`, `4` vòng, `30s` I/O) · `client_net_set_resilience()` | `heartbeat_ms` phải nhỏ hơn `FSP_SOCKET_TIMEOUT_S * 1000` (30s) của server |
| **Chỉnh giới hạn hàng đợi truyền tải GUI** | [gui_main_logic.h](../../../include/client/gui_main_logic.h) | `GUI_QUEUE_MAX` (`64`) | Tự đẩy dòng hoàn tất cũ nhất khi đầy |
| **Chỉnh giới hạn duyệt Local pane** | [gui_main.c](../../../src/client_gui/gui_main.c) | `LOCAL_MAX_ENTRIES` (`1024`) | Tương thích kho test `< 1.000` tệp |

**6 Câu hỏi tự kiểm tra (Defense Self-Check):**
1. Tại sao luồng mạng `pthread` không được gọi trực tiếp `gtk_list_store_set()`, mà bắt buộc phải đi qua `g_idle_add()`?
2. Khi tải một tệp 500 MB (~8.000 chunk), M4 làm thế nào để thanh tiến trình mượt mà không làm ngập hàng đợi sự kiện của GTK?
3. Tại sao `fsp_client_download_file()` phải mở tệp `.part` cục bộ **trước** khi gửi `FILE_DOWNLOAD_REQ` lên server?
4. Trong `client_net.c`, tại sao chỉ lệnh chỉ đọc mới được tự retry sau reconnect, còn lệnh `UPLOAD`/`DELETE` bị cấm retry? Và tại sao Re-Auth gặp `401` phải dừng ngay lập tức?
5. Tại sao cần dùng `volatile unsigned char *` trong `secure_zero()` thay vì gọi `memset(saved_pass, 0, sizeof(saved_pass))`?
6. M4 làm thế nào để chạy ASan+UBSan và TSan kiểm chứng logic giao diện mà không vướng lỗi leak của `libgtk3`?

> **Bước tiếp theo:** Mở [02-high-level-design.md](02-high-level-design.md) để xem kiến trúc 4 lớp, máy trạng thái Resilience Mode 2 & UI Login/Main, sơ đồ tuần tự `g_idle_add` & Failover và các quyết định kiến trúc cốt lõi của M4.
