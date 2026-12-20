# BỘ KHUNG & CHECKLIST YÊU CẦU PHI CHỨC NĂNG (NFR FRAMEWORK & CHECKLIST)
## Dự án: Ứng dụng chia sẻ file Client-Server qua Socket (Topic 6 — Group 7)

> **Trạng thái:** `v1.1 Chính thức (Baseline) — Đã chốt 20 Core (MUST) + 8 Bổ trợ (SHOULD) = 28 NFR`  
> **Cập nhật theo:** [SRS.md](../pdf-document/SRS.md) v3.3 · [SDD.md](../pdf-document/SDD.md) · [UC-CHECKLIST.md](UC-CHECKLIST.md) · [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) · [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md) · [uc-details/](README.md)  
> **Bối cảnh thực tế:** C11 + POSIX Raw TCP Socket + `pthread` + GTK 3 trên Linux/WSL2. M1–M4 triển khai & kiểm chứng bám sát bộ 28 NFR này.

---

## QUY ƯỚC PHÂN LOẠI ĐÃ CHỐT

* `[x]` 🟢 **TIER 1 — Bộ Lõi Bắt Buộc (20 mục — `MUST`):** Đã chốt bắt buộc để đạt yêu cầu đồ án, đo kiểm chứng được trực tiếp qua demo & CTest.
* `[x]` 🟡 **TIER 2 — Bộ Bổ Trợ Hợp Lý (8 mục — `SHOULD`):** Đã chốt đưa vào phạm vi chính thức (bao gồm `NFR-D4` theo ADR-0001).
* `[ ]` 🔴 **TIER 3 — Loại Bỏ / Anti-Illusion (7 mục — `OUT-OF-SCOPE`):** Chủ động loại khỏi đồ án để tránh phình phạm vi và tránh đặt mục tiêu ảo (gồm cả SLA 99.9%/năm & Active-Active Multi-Master ngoài `NFR-D4`).

---

## NHÓM A — TOÀN VẸN DỮ LIỆU & ĐỘ CHÍNH XÁC GIAO THỨC (DATA INTEGRITY)

| Chốt | Mã | Mức | Chỉ tiêu NFR chính thức | Cách đo / Kiểm chứng thực tế | Tích hợp vào UC |
|:---:|:-:|:---:|:---|:---|:---|
| [x] | **NFR-A1** | 🟢 MUST | **Toàn vẹn file truyền tải:** File upload/download (1 KB, 10 MB, 500 MB) khớp 100% từng byte với file gốc. | `sha256sum` hoặc `cmp` giữa file nguồn và file đích. | `UC08`, `UC09`, `UC10`, `UC11` |
| [x] | **NFR-A2** | 🟢 MUST | **Phát hiện hỏng gói từng khối:** Mọi `FILE_CHUNK` (≤ 64 KB) đều gắn và kiểm tra CRC32; sai CRC32 hủy truyền ngay. | Probe 4: lật 1 bit trong payload chunk → phát hiện sai CRC32 và trả lỗi. | `UC08`, `UC09`, `UC10`, `UC11` |
| [x] | **NFR-A3** | 🟢 MUST | **Tính nguyên tử file đích (`.part`):** Chỉ ghi vào `<file>.part`; chỉ `rename()` sang tên thật khi nhận đủ & hợp lệ. | Ngắt kết nối hoặc sai CRC giữa chừng → trên đĩa không còn `.part` hay file lỗi. | `UC08`, `UC09`, `UC10`, `UC11` |
| [x] | **NFR-A4** | 🟢 MUST | **Chính xác ranh giới TCP Frame:** Không mất/trộn byte khi 2 frame dính trong 1 `recv()` hoặc 1 frame tách nhiều mảnh. | Probe 1 (`ctest`: `fsp_test_packet`, `fsp_test_network_core`). | `UC01`–`UC13` |
| [x] | **NFR-A5** | 🟡 SHOULD | **Lưu bền vững nguyên tử CSDL JSON:** `users.json`, `permissions.json` ghi qua file tạm `.tmp` + `rename()`. | Kiểm tra cơ chế ghi nguyên tử trong `fsp_user.c` & `fsp_perm.c` (đã có ở M2). | `UC01`, `UC06`, `UC07`, `UC08`, `UC10`, `UC13` |
| [ ] | **NFR-A6** | 🔴 LOẠI | *(Loại bỏ)* Bắt buộc SHA-256 toàn file và hỗ trợ **Resume** truyền tiếp. | Ngoài phạm vi (`SHA-256` toàn file giữ là `COULD` tùy chọn, `Resume` = `WON'T`). | — |

---

## NHÓM B — HIỆU NĂNG & GIỚI HẠN BỘ NHỚ (PERFORMANCE & MEMORY)

| Chốt | Mã | Mức | Chỉ tiêu NFR chính thức | Cách đo / Kiểm chứng thực tế | Tích hợp vào UC |
|:---:|:-:|:---:|:---|:---|:---|
| [x] | **NFR-B1** | 🟢 MUST | **Bộ nhớ O(1) theo kích thước file:** Truyền file 500 MB không làm RSS RAM tăng tuyến tính theo dung lượng file (nhờ bộ đệm cố định 64 KB). | `/usr/bin/time -v` hoặc `top`/`htop` trước, trong, sau truyền file 500 MB. | `UC08`, `UC09`, `UC10`, `UC11` |
| [x] | **NFR-B2** | 🟢 MUST | **Chặn cấp phát gói dị dạng:** Từ chối ngay mọi frame có `payload_len > FSP_BUFFER_SIZE` (128 KB). | Gửi header giả `payload_len` > 128 KB → đóng kết nối ngay, không OOM. | `UC04`, `UC08`, `UC09`, `UC10`, `UC11`, `UC12` |
| [x] | **NFR-B3** | 🟡 SHOULD | **Thời gian phản hồi lệnh điều khiển & tìm kiếm:** `DIR_LIST`, `DIR_CHANGE`, `DIR_MKDIR`, `PERM_*`, `SEARCH_QUERY` (≤ 100 kết quả) phản hồi **≤ 1 giây** trên LAN (kho test < 1.000 file). | Đo thời gian thực thi qua CLI client hoặc log timestamp khi demo. | `UC04`–`UC07`, `UC12`, `UC13` |
| [ ] | **NFR-B4** | 🔴 LOẠI | *(Loại bỏ)* Ngưỡng RAM cứng `≤ 50 MB` cho cả GTK GUI, tốc độ tối thiểu `≥ 100 MB/s`, hay file demo `≥ 2–5 GB`. | Không đặt con số cứng dễ lệch trên WSL2/GTK3. | — |

---

## NHÓM C — ĐỒNG THỜI & KHẢ NĂNG PHỤC VỤ (CONCURRENCY)

| Chốt | Mã | Mức | Chỉ tiêu NFR chính thức | Cách đo / Kiểm chứng thực tế | Tích hợp vào UC |
|:---:|:-:|:---:|:---|:---|:---|
| [x] | **NFR-C1** | 🟢 MUST | **Phục vụ đồng thời tối thiểu 5 client:** Server dùng `1 thread / client` phục vụ ≥ 5 client upload/download cùng lúc không crash, không treo. | Mở ≥ 5 client test chạy đồng thời, tất cả hoàn tất đúng. | `UC02`, `UC08`, `UC09`, `UC10`, `UC11` |
| [x] | **NFR-C2** | 🟢 MUST | **An toàn vùng dữ liệu dùng chung:** Bảng `user`, `session`, `permission` và trạng thái transfer được khóa `pthread_mutex_t` theo thứ tự cố định, không deadlock. | Rà soát thứ tự khóa và chạy unit/integration test đa luồng. | `UC01`–`UC13` |
| [x] | **NFR-C3** | 🟡 SHOULD | **Kiểm thử Race Condition bằng ThreadSanitizer:** Các bộ test đa luồng chạy sạch dưới `-fsanitize=thread`. | Build CMake với `-fsanitize=thread` và chạy `ctest` đạt 0 data race. | `UC01`, `UC02`, `UC08`, `UC09`, `UC13` |
| [ ] | **NFR-C4** | 🔴 LOẠI | *(Loại bỏ)* Phục vụ `≥ 50–1000` kết nối đồng thời, bắt buộc `ThreadPool` + `epoll`. | Giữ kiến trúc `1 thread / client`; `ThreadPool` là `COULD` ngoài bộ cam kết. | — |

---

## NHÓM D — ĐỘ TIN CẬY & CHỊU LỖI (RELIABILITY & RESILIENCE)

| Chốt | Mã | Mức | Chỉ tiêu NFR chính thức | Cách đo / Kiểm chứng thực tế | Tích hợp vào UC |
|:---:|:-:|:---:|:---|:---|:---|
| [x] | **NFR-D1** | 🟢 MUST | **Cô lập lỗi theo từng client (Fail-Closed):** 1 client ngắt đột ngột hoặc gửi gói rác không làm sập server; cleanup hook hủy phiên và xóa `.part` trong < 1s. | Tắt ngang 1 client đang upload dở trong khi các client khác vẫn chạy. | `UC03`, `UC08`, `UC09`, `UC10`, `UC11` |
| [x] | **NFR-D2** | 🟢 MUST | **Chống chết tiến trình & tái sử dụng cổng nhanh:** Bỏ qua `SIGPIPE` (`SIG_IGN`) và bật `SO_REUSEADDR`. | Khởi động lại server ngay trên cổng `8088` không dính `Address already in use`. | `UC01`–`UC03`, `UC08`, `UC09` |
| [x] | **NFR-D3** | 🟡 SHOULD | **Thu hồi kết nối treo (Timeout & Heartbeat):** Hỗ trợ `PING`/`PONG` và đặt `SO_RCVTIMEO` (`FSP_SOCKET_TIMEOUT_S = 30s`) để giải phóng kết nối chết/im lặng. | Kết nối socket im lặng quá 30s → server đóng kết nối và thu hồi session (M1.5). | `UC03`, `UC08`, `UC09` |
| [x] | **NFR-D4** | 🟡 SHOULD | **Client Resilience & Active-Standby Failover (Mode 2):** Heartbeat `PING`/`PONG` (`10s`), auto-reconnect backoff mũ có chặn trên + jitter (`0.5s→4s`, tối đa 4 vòng), xoay vòng endpoint dự phòng (`--backup`, tối đa 4), tự Re-Auth + phục hồi `cwd` (`secure_zero()` khi thoát/`401`/cạn retry, cấm retry lệnh ghi/truyền file và dừng ngay khi `401`), khóa độc quyền POSIX `fcntl(F_SETLK)` trên `storage/.fsp_server.lock` chống split-brain ([ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md)); đạt **`RTO ≤ 5s`** & **`RPO = 0`** (dữ liệu đã commit). *(Giữ ngoài phạm vi: SLA 99.9%/năm & Active-Active — [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md))* | Fault-injection loopback thật trong `fsp_test_client_net`, `fsp_test_gui_main` & `test_storage_lock_prevents_split_brain` trong `fsp_test_network_core` (Release + ASan+UBSan + TSan). | `UC02`–`UC09`, `UC12`, `UC13` |

---

## NHÓM E — BẢO MẬT & KIỂM SOÁT TRUY CẬP (SECURITY)

| Chốt | Mã | Mức | Chỉ tiêu NFR chính thức | Cách đo / Kiểm chứng thực tế | Tích hợp vào UC |
|:---:|:-:|:---:|:---|:---|:---|
| [x] | **NFR-E1** | 🟢 MUST | **Cô lập Sandbox 100% (Chống Path Traversal):** Mọi đường dẫn chỉ giới hạn trong `./storage/server_root`, chặn `../`, symlink và kiểm tra `realpath()` trả `403`. | Probe 5: gửi `../../../../etc/passwd`, `cd ../../..` → trả `403` / kẹt ở `/`. | `UC04`–`UC13` |
| [x] | **NFR-E2** | 🟢 MUST | **Kiểm soát truy cập Fail-Closed & Zero-Leak:** Thiếu/sai token trả `401`; sai quyền theo 7 bước `can_access` (0–6) trả `403`; Strict Owner Authority; tìm kiếm & tải thư mục không lộ tên/nội dung file `PRIVATE`. | Probe 2 + Probe 3 + test `SEARCH_QUERY` / `FOLDER_DOWNLOAD_REQ`. | `UC02`–`UC13` |
| [x] | **NFR-E3** | 🟢 MUST | **Lưu mật khẩu an toàn:** Không lưu plaintext; dùng SHA-256 + 16 byte salt ngẫu nhiên (`/dev/urandom`), so sánh constant-time. | Kiểm tra `users.json` chỉ lưu `salt_hex` và `password_hash`. | `UC01`, `UC02` |
| [x] | **NFR-E4** | 🟡 SHOULD | **Chống Brute-Force, Hết hạn phiên & Lọc JSON an toàn:** Khóa 5 phút sau 5 lần sai mật khẩu; token TTL 30 phút; từ chối `\u0000`/control char trong JSON. | Chạy `test_auth_permissions` và `test_json`. | `UC01`, `UC02`, `UC12` |
| [ ] | **NFR-E5** | 🔴 LOẠI | *(Loại bỏ)* Mã hóa đường truyền TLS/SSL hoặc mã hóa file AES trên đĩa. | SRS §5 ghi rõ giới hạn không TLS trên LAN. | — |

---

## NHÓM F — TRẢI NGHIỆM NGƯỜI DÙNG & ĐỘ MƯỢT UI (USABILITY & GTK UI)

| Chốt | Mã | Mức | Chỉ tiêu NFR chính thức | Cách đo / Kiểm chứng thực tế | Tích hợp vào UC |
|:---:|:-:|:---:|:---|:---|:---|
| [x] | **NFR-F1** | 🟢 MUST | **Giao diện GTK 3 không treo (Non-Blocking):** Mọi I/O mạng chạy trên `pthread` riêng và cập nhật UI duy nhất qua `g_idle_add()`; ngăn Local vẫn cuộn/bấm được khi truyền 500 MB. | Thao tác trên ngăn Local khi đang upload/download file 500 MB trên GTK 3. | `UC04`–`UC13` |
| [x] | **NFR-F2** | 🟢 MUST | **Thông báo lỗi rõ ngữ nghĩa (EN mặc định / VI tùy chọn):** Mọi lỗi (`400`, `401`, `403`, `404`, `409`) hiển thị thông điệp đồng nhất 100% tiếng Anh (mặc định khi demo) hoặc 100% tiếng Việt (khi chuyển ngôn ngữ trên GUI/CLI) qua `fsp_i18n`, không trộn lẫn Anh-Việt và không chỉ hiện mã số. | Kiểm tra luồng lỗi EN/VI trên `test_gui_login`, `test_gui_main`, `test_client_cli` và GUI Login/Main/Quyền/Tìm kiếm. | `UC01`–`UC13` |
| [x] | **NFR-F3** | 🟢 MUST | **Chống thao tác lặp trên UI:** Nút bấm gọi mạng (`Sign In` / `Đăng nhập`, `Register` / `Đăng ký`, `Save` / `Lưu`, `Find` / `Tìm`) bị vô hiệu hóa khi đang chờ phản hồi. | Bấm liên tiếp nút gửi khi server phản hồi chậm → chỉ phát 1 yêu cầu. | `UC01`, `UC02`, `UC06`, `UC12`, `UC13` |
| [x] | **NFR-F4** | 🟡 SHOULD | **Phản hồi tiến trình & nhật ký trực quan:** Hàng đợi truyền cập nhật `%` theo chunk 64 KB; vùng nhật ký hiển thị tên lệnh giao thức (`DIR_LIST`, `UPLOAD`, `DOWNLOAD`, `PERM_SET`...) kèm tóm tắt đúng ngôn ngữ đang chọn kiểu FileZilla. | Quan sát thanh tiến trình `0% → 100%` và vùng `COMMAND LOG` trên Màn hình chính. | `UC04`–`UC13` |
| [ ] | **NFR-F5** | 🔴 LOẠI | *(Loại bỏ)* Kéo-thả file (Drag & Drop), biểu đồ băng thông real-time, Dark Mode. *(Ghi chú cập nhật Demo: Đã bổ sung đa ngôn ngữ EN/VI 100% ở phía Client GUI/CLI qua `fsp_i18n`, giữ `en` mặc định.)* | Ngoài phạm vi bắt buộc ban đầu để bảo đảm tiến độ M4 (trừ i18n EN/VI bổ sung phục vụ Demo). | — |

---

## NHÓM G — CHẤT LƯỢNG MÃ, BẢO TRÌ & KIỂM THỬ (MAINTAINABILITY)

| Chốt | Mã | Mức | Chỉ tiêu NFR chính thức | Cách đo / Kiểm chứng thực tế | Tích hợp vào UC |
|:---:|:-:|:---:|:---|:---|:---|
| [x] | **NFR-G1** | 🟢 MUST | **An toàn bộ nhớ C11 (Zero Leak / Zero UB):** Toàn bộ test headless CTest chạy sạch dưới `-fsanitize=address,undefined` (không áp ASan lên tiến trình GTK3 GUI do singleton của `libgtk`). | `cmake -B build-asan ... && ctest --output-on-failure` (0 leak, 0 UB). | `UC01`–`UC13` |
| [x] | **NFR-G2** | 🟢 MUST | **Chuẩn biên dịch & định dạng nghiêm ngặt:** Biên dịch sạch không cảnh báo với `-std=c11 -Wall -Wextra -Wpedantic` và đạt chuẩn `clang-format`. | GitHub Actions CI (`code-formatting` & `build-and-test`) màu xanh. | `UC01`–`UC13` |
| [x] | **NFR-G3** | 🟢 MUST | **Không phụ thuộc thư viện mạng cấp cao:** 100% tầng mạng chỉ dùng POSIX `<sys/socket.h>`, `<netinet/in.h>`, `<arpa/inet.h>`, `<pthread.h>`. | Kiểm tra `CMakeLists.txt` và `#include` trong `include/` & `src/`. | `UC01`–`UC13` |
| [ ] | **NFR-G4** | 🔴 LOẠI | *(Loại bỏ)* Code Coverage `≥ 90%`, Fuzzing tự động, hoặc ép 0 leak từ thư viện GTK3 nội bộ. | Không phù hợp phạm vi đồ án 2 tuần. | — |

---

## NHÓM H — TRIỂN KHAI & TƯƠNG THÍCH MÔI TRƯỜNG (PORTABILITY & OPERABILITY)

| Chốt | Mã | Mức | Chỉ tiêu NFR chính thức | Cách đo / Kiểm chứng thực tế | Tích hợp vào UC |
|:---:|:-:|:---:|:---|:---|:---|
| [x] | **NFR-H1** | 🟢 MUST | **Build chuẩn hóa trên Linux / WSL2:** Biên dịch và chạy test tái lập được qua CMake ≥ 3.16 trên Ubuntu 20.04/22.04/24.04 (hoặc WSL2). | `cmake -B build -S . && cmake --build build && ctest`. | `UC01`–`UC13` |
| [x] | **NFR-H2** | 🟡 SHOULD | **CLI test client độc lập X11:** Hỗ trợ chạy toàn bộ kịch bản kiểm thử và demo dự phòng qua terminal bằng `fsp_client_cli` (không phụ thuộc GTK/X11). | Chạy script kiểm thử E2E qua `fsp_client_cli`. | `UC01`–`UC13` |
| [ ] | **NFR-H3** | 🔴 LOẠI | *(Loại bỏ)* Cross-platform Native Windows (WinSock2) hoặc Docker Swarm / Kubernetes. | `CMakeLists.txt` chỉ hỗ trợ UNIX/POSIX C11. | — |

---

## MA TRẬN PHÂN BỔ 28 NFR CHÍNH THỨC VÀO 13 USE CASE

| Mã UC | Core NFR áp dụng trực tiếp (🟢 MUST) | Stretch NFR áp dụng (🟡 SHOULD) | Trọng tâm kiểm chứng NFR tại UC |
|:-:|:---|:---|:---|
| **UC01** | `A4, C2, D2, E3, F2, F3, G1–G3, H1` | `A5, C3, E4, H2` | Salt 16B + SHA-256, khóa mutex chống đăng ký trùng, ghi atomic `users.json` + `permissions.json` |
| **UC02** | `A4, C1, C2, D2, E2, E3, F2, F3, G1–G3, H1` | `C3, D4, E4, H2` | Constant-time hash, cấp token 64 hex, lockout 5 lần sai + TTL 30p, đồng thời ≥ 5 client, Mode 2 Re-Auth dừng ngay khi `401` |
| **UC03** | `A4, C2, D1, D2, E2, G1–G3, H1` | `D3, D4, H2` | Hủy token tức thì khi logout hoặc đứt TCP (`cleanup hook`), `SO_RCVTIMEO = 30s`, `secure_zero()` khi thoát/đăng xuất |
| **UC04** | `A4, B2, C2, E1, E2, F1, F2, G1–G3, H1` | `B3, D4, F4, H2` | `realpath()` sandbox, `can_access(READ)`, ẩn `.part`, phản hồi ≤ 1s, tự failover read-only `DIR_LIST` |
| **UC05** | `A4, C2, E1, E2, F1, F2, G1–G3, H1` | `B3, D4, F4, H2` | Chặn `cd ../../..` thoát `/`, giữ `cwd` khi `403`/`404`, khôi phục `saved_cwd` (fallback `home`) sau reconnect |
| **UC06** | `A4, C2, E1, E2, F1, F2, F3, G1–G3, H1` | `A5, B3, D4, F4, H2` | `realpath()` thư mục cha, `can_access(WRITE)`, ghi atomic `permissions.json`, không retry mù khi đứt TCP |
| **UC07** | `A4, C2, E1, E2, F1, F2, G1–G3, H1` | `A5, B3, D4, F4, H2` | Chỉ xóa thư mục rỗng, đồng bộ đổi tên cây con trong `permissions.json` dưới mutex, fail-closed khi đứt TCP |
| **UC08** | `A1–A4, B1, B2, C1, C2, D1, D2, E1, E2, F1, F2, G1–G3, H1` | `A5, C3, D3, D4, F4, H2` | Khớp 500 MB, CRC32 chunk 64 KB, `.part` + xóa khi lỗi/đứt mạng, RAM O(1), UI không treo, `RPO = 0` & không tự upload lại mù |
| **UC09** | `A1–A4, B1, B2, C1, C2, D1, D2, E1, E2, F1, F2, G1–G3, H1` | `C3, D3, D4, F4, H2` | Khớp 500 MB, RAM O(1), Local pane vẫn cuộn/bấm mượt, `READ` trên chính file, failover Standby đọc nguyên dữ liệu đã commit |
| **UC10** | `A1–A4, B1, B2, C1, C2, D1, E1, E2, F1, F2, G1–G3, H1` | `A5, F4, H2` | Manifest 2 pha, bỏ symlink, chặn `..` trong `rel_path`, đủ perm cho mọi mục con |
| **UC11** | `A1–A4, B1, B2, C1, C2, D1, E1, E2, F1, F2, G1–G3, H1` | `F4, H2` | Lọc từng mục con theo `can_access(READ)`, Zero-Leak file `PRIVATE`, báo `skipped` |
| **UC12** | `A4, B2, C2, E1, E2, F1, F2, F3, G1–G3, H1` *(+ kế thừa UC09)* | `B3, D4, E4, F4, H2` | Zero-Leak tìm kiếm, giới hạn 100 kết quả, phản hồi ≤ 1s LAN, chạy nền không treo UI, read-only retry sau reconnect |
| **UC13** | `A4, C2, E1, E2, F1, F2, F3, G1–G3, H1` | `A5, B3, C3, D4, F4, H2` | Đủ 7 bước `0–6`, `PRIVATE`+`0666` vẫn `403`, Strict Owner Authority, đệ quy an toàn, lưu bền vững `.tmp` (`RPO = 0` sau failover) |

---

## BẢN ĐỒ GIẢI MÃ KHÁI NIỆM KỸ THUẬT → FR & NFR TRONG DỰ ÁN FSP (C11)

Bảng dưới đây ánh xạ các khái niệm kỹ thuật hệ thống phổ biến về đúng phạm vi kiến trúc C11/POSIX của dự án để phục vụ rà soát (`tdd-refactor`) và nâng cấp tuần tự mà không gây phình phạm vi:

| Trụ cột khái niệm | Diễn giải cốt lõi | Hiện thực thực tế trong FSP C11 | Mã FR / NFR & Tiêu chuẩn (`A–F`) |
| :--- | :--- | :--- | :--- |
| **Authentication & Session** | Xác thực danh tính & vòng đời phiên | `AUTH_REGISTER`/`LOGIN`/`LOGOUT`, Salted SHA-256, token UUID v4 trong RAM (`fsp_user.c`, `fsp_session.c`) | `FR-1` · `NFR-E2/E3/E4` · `[A3, E2, E3]` |
| **Authorization (RBAC vs DAC vs ACL)** | Ai được làm gì trên tài nguyên nào | **Mô hình Lai (Hybrid):** 2 tác nhân (`Guest`/`User`) + Linux DAC 9-bit (`r/w/s`, Strict Owner Authority) + Sharing Level (`PRIVATE`/`SHARED`/`PUBLIC`) + Per-User ACL (`share_list`) qua 7 bước `fsp_can_access` (0–6) | `FR-6` · `NFR-E2` · `[A3, E2]` |
| **Concurrency** | Tránh data race, deadlock, non-reentrant, treo UI | `1 thread/client`, khóa `pthread_mutex_t` theo thứ tự cứng **`fsp_vfs_lock -> g_perm_lock -> g_user_lock`** (cấm giữ khóa khi chờ socket I/O), cấm hàm non-reentrant (`strtok`), GTK đẩy qua `g_idle_add()` | `NFR-C1..C3`, `NFR-F1` · `[C3]` |
| **Database / Persistence Reliability & Perf** | Atomicity, Durability (`fsync`), Consistency/Rollback, tránh cắt cụt & ghi thừa | 3 tầng lưu trữ: `storage/users.json` & `storage/permissions.json` (JSON-lines `.tmp + rename`), RAM session table, POSIX VFS `./storage/server_root` (`.part + linkat`, rollback Disk ↔ Metadata) | `FR-6.5` · `NFR-A3/A5`, `NFR-B3` · `[B1–B4]` |
| **Security (Defense in Depth)** | Sandbox, TOCTOU, bounds, timing, brute-force | `realpath()` + `O_NOFOLLOW` + `*at()`, chặn `payload_len > 128 KB`, constant-time compare, lockout 5 lần/5 phút, Zero-Leak `DIR_LIST`/`SEARCH_QUERY`/`FOLDER_DOWNLOAD_REQ` *(không TLS trên LAN — SRS §5.3)* | `NFR-E1..E4`, `NFR-B2` · `[E1–E4]` |
| **Network Protocol & Resilience** | Framing dòng byte TCP, chống sập & treo kết nối | `FSPHeader` 42B + `FileChunkHeader` 88B, `send_exact`/`recv_exact` + CRC32 64 KB, `SIGPIPE` ignore, `SO_REUSEADDR`, `SO_RCVTIMEO` & `SO_SNDTIMEO`, `PING`/`PONG`, Fail-Closed cleanup hook | `FR-3` · `NFR-A1..A4`, `NFR-D1..D3` · `[A1, C4, D2]` |
| **Memory, Resource & UX Safety** | O(1) RAM streaming, 0 leak/UB, UI phản hồi mượt | Bộ đệm cố định 64 KB (500 MB phẳng RSS), `goto cleanup`, `CHECK_NO_FD_LEAK`, khóa `busy` theo `req_id`, i18n EN/VI (`fsp_i18n`) | `NFR-B1`, `NFR-F1..F4`, `NFR-G1..G3` · `[C1, D1, D4, D5]` |
| **Verification (Stress & Boundary/Fuzz)** | Chủ động kiểm thử đối kháng, tranh chấp & đầu vào biên | 4 tầng test CTest, 6 Probe, stress đa luồng `≥ 5` client (`pthread_barrier_t`), deterministic malformed-input/boundary fuzzing dưới `ASan+UBSan` & `TSan` | `NFR-G1/G2`, `NFR-C3` · `[F1–F5]` |

---

## CHECKLIST NÂNG CẤP TIER 2 — C11 HARDENING (RÀ SOÁT `develop` @ `fbe3ceb`)

> Các mục dưới đây là **nâng cấp độ bền & bảo mật trong cùng kiến trúc C11/POSIX** (không đổi `FSPProtocol.h`, không thêm thư viện ngoài), đối chiếu trực tiếp với [fsp-standards-framework.md](../../.agents/skills/tdd-refactor/references/fsp-standards-framework.md) để xử lý ở **Wave 2** (`tdd-refactor` Repo Audit) và **Wave 3** (Verification).

| Trạng thái | Mã Hardening | Chuẩn | Hạng mục & vị trí thực tế phát hiện trên `develop` (`fbe3ceb`) | Module |
| :---: | :--- | :-: | :--- | :---: |
| [x] | **NFR-A5b** | `[B1]` | Kiểm tra lỗi `fprintf()`/`ferror()` và gọi `fsync(fileno(f))` (retry `EINTR`) + `fclose() == 0` trước `rename()` trong `save_db_locked()` (`src/server/fsp_user.c`, `src/server/fsp_perm.c`) | M2 |
| [x] | **NFR-A5c** | `[B1, B4]` | Sửa nguy cơ cắt cụt buffer tuần tự hóa trong `src/server/fsp_perm.c` (`p_esc[3072]`, `acl_str[512]`, `line[4096]`, thay `strcat()` bằng `snprintf` kiểm tra biên) và `fn_esc[768]` trong `src/server/fsp_user.c` | M2 |
| [x] | **NFR-A5d** | `[B3]` | Bổ sung rollback `fsp_user_remove()` khi `fsp_vfs_prepare_home()` thất bại sau `fsp_user_register()` (`src/server/fsp_auth_handler.c`) và kiểm tra `jf.overflow` trước khi đổi trạng thái `ctx` | M2 |
| [x] | **NFR-C2b** | `[C3]` | Thay hàm không an toàn đa luồng `strtok()` bằng `strtok_r()` trong `decode_acl()` (`src/server/fsp_perm.c`) | M2 |
| [x] | **NFR-C2c** | `[C3]` | Bảo vệ mutex an toàn cho `fsp_user_db_destroy()`, `fsp_perm_db_destroy()`, `fsp_session_destroy_all()` qua `*_destroy_locked()`; truyền lỗi & rollback RAM trong `fsp_perm_grant()`/`revoke()`/`set_recursive()` | M2 |
| [x] | **NFR-C2d** | `[C3]` | Giới hạn số client đồng thời tối đa (`FSP_MAX_CLIENTS = 64`, `fsp_server_set_max_clients()`) trong `src/server/fsp_server.c`, và chủ động thu hồi (reap) session quá TTL trong `src/server/fsp_session.c` (`fsp_session_reap_expired()`) | M1 / M2 |
| [x] | **NFR-D3b** | `[C4]` | Đặt thêm `SO_SNDTIMEO` (`fsp_server_set_send_timeout_ms()`) bên cạnh `SO_RCVTIMEO` trong `src/server/fsp_server.c`; chuyển bộ đếm TTL/lockout sang `CLOCK_MONOTONIC` (`fsp_session.c`, `fsp_user.c`) | M1 / M2 |
| [x] | **NFR-E3b** | `[E3, E4]` | Đồng bộ mật khẩu 6–128 ký tự đúng `FR-1.1` (`password[129]`, `GUI_PASS_MAX=129`, `gui_login.c` max 128, `fsp_i18n.c` `"6-128"`, `fsp_client_api.c` `build_auth_payload()`); so khớp token constant-time `fsp_constant_time_memcmp()` trong `fsp_session.c` | M2 / M4 |
| [x] | **NFR-E4b** | `[E3]` | Xả các entry hết hạn khóa/quá hạn thử sai (và entry chưa khóa cũ nhất khi đầy) trong `g_failures[MAX_FAILURES]` (`src/server/fsp_user.c`) | M2 |
| [x] | **NFR-G5** | `[F3]` | Mở rộng Stress & Concurrency Race Tests trong `tests/test_concurrency.c` (6 thread tranh chấp đăng ký trùng, upload file & thư mục trùng đích `409`, `rename`/`delete` đụng upload đang chạy `409` busy, bão ngắt kết nối giữa chunk, lockout + `PERM_*` storm) sạch dưới TSan | All |
| [x] | **NFR-G6** | `[F4]` | Mở rộng Deterministic Boundary & Malformed-Input Fuzz Tests (`test_packet.c`, `test_json.c`, `test_vfs.c`, `test_transfer.c`, `test_client_api.c`, `test_auth_permissions.c`: password 5/6/128/129B, path 511/512/1024B, 32 ACL đầy trả `413`, `payload_len = 0xFFFFFFFF`/`128KB+1`, `\t`/`\n`/`\u0000`, TSV quá cỡ, chunk sai thứ tự/trùng/lệch độ dài, trailing `/` & 100 search gần 500B) sạch dưới ASan+UBSan | All |

> **Gia cố Multi-User & Split-Brain ([ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md)):** Đã bổ sung PA1 `FSP_MAX_SESSIONS_PER_USER = 8` (`409 Conflict`), siết `ctx->token` binding (Probe 2), chống trùng username khác hoa/thường trên NTFS/WSL2, `fsp_vfs_normalize_virtual()` cho `PERM_*`, `fsp_perm_update()` nguyên tử + chặn leo thang `SHARE` đệ quy + ACL `413`, fail-closed octal mode phía client và khóa `storage/.fsp_server.lock` bằng POSIX `fcntl(F_SETLK)`.

> **Ghi chú Tier 3 (Nâng cấp Kiến trúc mở rộng — KHÔNG tự kích hoạt):** Full Multi-Role RBAC + Audit Log, SQLite/Hash Index + WAL, TLS 1.3 (OpenSSL), ThreadPool/`epoll`, File Resume + SHA-256 toàn file. Chỉ mở khi hoàn tất 100% Tier 1 + Tier 2, có ADR trong `docs/adrs/` và được cả nhóm/Lead duyệt cập nhật SRS.
