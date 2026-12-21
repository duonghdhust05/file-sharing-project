# 🧭 TÀI LIỆU CHUNG #2: HƯỚNG DẪN ĐỌC TÀI LIỆU, BỐI CẢNH THỊ TRƯỜNG, SETUP, CONFIG & SỬ DỤNG SẢN PHẨM
## Dành cho cả 4 thành viên (M1–M4) — Dự án FSP (Topic 6 — Group 7)

> **Vị trí tài liệu:** Tài liệu chung thứ 2 đi cặp trực tiếp với **Tài liệu chung #1 — [SRS.md](../../pdf-document/SRS.md) (v3.4)**.  
> **Mục tiêu:** Đưa một thành viên từ trạng thái "chưa biết gì về repo" đến chỗ hiểu rõ **tại sao bài toán được đặt ra như vậy**, **các sản phẩm thật ngoài thị trường vận hành ra sao**, **Tech Stack của dự án có bản chất gì**, và **tự tay cài đặt, cấu hình, chạy thử, kiểm thử được toàn bộ sản phẩm** trên Linux/WSL2.

---

## MỤC LỤC
1. [Lộ trình đọc hệ thống tài liệu (Documentation Map)](#1-lộ-trình-đọc-hệ-thống-tài-liệu-documentation-map)
2. [Hiểu Bài toán từ Gốc: Yêu cầu, Tác nhân, Use Case & FR/NFR Thiết thực](#2-hiểu-bài-toán-từ-gốc-yêu-cầu-tác-nhân-use-case--frnfr-thiết-thực)
3. [Khảo sát Hệ thống trên Thị trường: Vận hành & Giao diện](#3-khảo-sát-hệ-thống-trên-thị-trường-vận-hành--giao-diện)
4. [Bản chất Tech Stack & Cấu trúc Mã nguồn FSP](#4-bản-chất-tech-stack--cấu-trúc-mã-nguồn-fsp)
5. [Hướng dẫn Setup Môi trường, Build & Chạy Kiểm thử (Linux / WSL2)](#5-hướng-dẫn-setup-môi-trường-build--chạy-kiểm-thử-linux--wsl2)
6. [Sổ tay Cấu hình (Configuration Reference)](#6-sổ-tay-cấu-hình-configuration-reference)
7. [Hướng dẫn Vận hành & Sử dụng Sản phẩm (Server, GTK 3 GUI & CLI)](#7-hướng-dẫn-vận-hành--sử-dụng-sản-phẩm-server-gtk-3-gui--cli)
8. [Xử lý Sự cố thường gặp (Troubleshooting)](#8-xử-lý-sự-cố-thường-gặp-troubleshooting)

---

## 1. LỘ TRÌNH ĐỌC HỆ THỐNG TÀI LIỆU (DOCUMENTATION MAP)

Dự án tuân thủ kỷ luật **Living Docs Governance** ([scripts/check_docs_governance.py](../../../scripts/check_docs_governance.py)): **mỗi sự thật chỉ có đúng 1 tài liệu chủ sở hữu (Canonical Owner)**. Để không bị ngợp, hãy đọc theo đúng 4 chặng sau:

```mermaid
flowchart LR
    S1["Chặng 1: Hiểu 'LÀM GÌ'<br/>SRS.md (v3.4)<br/>+ Tài liệu này"] --> S2["Chặng 2: Hiểu 'LUẬT CHƠI'<br/>AGENTS.md<br/>+ docs/TDD/README.md"]
    S2 --> S3["Chặng 3: Học sâu Domain<br/>docs/handbooks/m1..m4/<br/>01 Core → 02 HLD → 03 LLD"]
    S3 --> S4["Chặng 4: Đối chiếu & Bảo vệ<br/>SDD.md · ADR-0001/0002<br/>UC/NFR-CHECKLIST · DEMO GUIDE"]
```

| Chặng | Tài liệu cần mở | Trả lời câu hỏi gì? | Thời lượng gợi ý |
| :---: | :--- | :--- | :---: |
| **1** | [SRS.md](../../pdf-document/SRS.md) *(Tài liệu chung #1)* | Đề bài yêu cầu gì? Có những tác nhân, Use Case, FR và NFR nào? Phạm vi nào bị loại? | 30–45 phút |
| **1** | **Tài liệu này** *(Tài liệu chung #2)* | Hệ thống thị trường làm thế nào? Tech stack là gì? Build, config và chạy app ra sao? | 30 phút |
| **2** | [AGENTS.md](../../../AGENTS.md) & [docs/TDD/README.md](../../TDD/README.md) | 6 điều Cấm tuyệt đối, 6 Nguyên tắc cứng, 6 Adversarial Probes & chuẩn TDD/CI là gì? | 20 phút |
| **3** | [docs/handbooks/README.md](../README.md) *(3 sổ tay riêng M1–M4)* | Kiến thức nền, HLD (tư duy chọn kiến trúc) và LLD (code thật, tối ưu, giới hạn) của domain mình là gì? | 2–4 giờ |
| **4** | [SDD.md](../../pdf-document/SDD.md), [ADR-0001](../../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md), [ADR-0002](../../adrs/0002-multi-user-session-cap-and-storage-lock.md), [WBS.md](../../WBS.md) | Toàn bộ hợp đồng giữa 4 module, lịch sử quyết định kỹ thuật & checklist tiến độ. | Tra cứu |
| **4** | [UC-CHECKLIST.md](../../uc-details/UC-CHECKLIST.md), [NFR-CHECKLIST.md](../../uc-details/NFR-CHECKLIST.md), [CHECKPOINT-DEMO-GUIDE.md](../../CHECKPOINT-DEMO-GUIDE.md) | 13 đặc tả UC chi tiết, 28 NFR kiểm chứng bằng `@covers`, và kịch bản Demo trực tiếp. | Trước demo |

---

## 2. HIỂU BÀI TOÁN TỪ GỐC: YÊU CẦU, TÁC NHÂN, USE CASE & FR/NFR THIẾT THỰC

### 2.1. Từ đề bài 7 dòng đến một sản phẩm hoàn chỉnh
Đề tài môn Lập trình Mạng (Topic 6) đưa ra 7 nhóm yêu cầu gốc (`R1`–`R7`):
1. **R1 — Quản lý người dùng:** Đăng ký, đăng nhập, quản lý phiên.
2. **R2 — Lệnh quản lý file kiểu FTP:** Duyệt, đổi thư mục, tạo/xóa/đổi tên (mở rộng thêm sao chép/di chuyển).
3. **R3 — Upload/Download file:** Truyền từng tệp tin nguyên vẹn, chịu được file lớn.
4. **R4 — Upload/Download thư mục:** Giữ nguyên cấu trúc cây thư mục nhiều cấp.
5. **R5 — Tìm kiếm file:** Tìm theo tên/đuôi và tải ngay từ kết quả.
6. **R6 — Phân quyền kiểu Linux:** Chủ sở hữu tự quyết định quyền truy cập & mức chia sẻ.
7. **R7 — Giao diện đồ họa (GUI):** Dễ sử dụng, trực quan, không treo khi truyền file.

**Bài học tư duy kỹ thuật đầu tiên:** Nếu chỉ đọc 7 dòng trên rồi lao vào code ngay, 4 thành viên sẽ làm ra 4 mảnh không khớp nhau và sập ngay ở các tình huống thật (dính gói TCP, tràn RAM khi gửi file 500 MB, lộ file bí mật khi tìm kiếm, path traversal `../../etc/passwd`, hay đơ giao diện GTK). Vì vậy, [SRS.md](../../pdf-document/SRS.md) chuẩn hóa bài toán thành:

* **2 Tác nhân nghiệp vụ rõ ràng (không thừa vai trò ảo):**
  * **Khách (`Guest`):** Đã kết nối TCP nhưng chưa đăng nhập — chỉ được gọi `UC01` (Đăng ký) và `UC02` (Đăng nhập).
  * **Người dùng (`User`):** Mọi tài khoản đều bình đẳng (`user_id >= 1`, không có "Super Admin" vượt quyền). Tùy tài nguyên mà User đóng vai **Chủ sở hữu (Owner)** hoặc **Người nhận chia sẻ (Recipient)**. *(Ngoài ra có `fsp_client_cli` là công cụ kiểm thử & demo dự phòng, không phải tác nhân nghiệp vụ.)*
* **13 Use Case (`UC01`–`UC13`):** Chia nhóm theo MoSCoW (`MUST` làm xong 100% trước; `SHOULD` như `UC07` xóa/đổi tên/copy/move làm có kỷ luật; `WON'T` như regex search hay resume thì loại rõ ngay từ đầu).
* **28 Yêu cầu Phi chức năng thiết thực (20 MUST + 8 SHOULD — [NFR-CHECKLIST.md](../../uc-details/NFR-CHECKLIST.md)):**
  * Mọi NFR được chọn đều **đo được và kiểm chứng tự động bằng code thật** (ví dụ: 500 MB truyền bằng đệm 64 KB giữ RSS phẳng; ≥ 5 client đồng thời sạch dưới TSan; ASan+UBSan báo 0 leak/0 UB; Failover Active-Standby đạt `RTO ≤ 5s`, `RPO = 0`).
  * **Nguyên tắc Anti-Illusion (Chống chỉ tiêu ảo):** Chủ động loại bỏ 7 mục vượt phạm vi đồ án 2 tuần (`NFR-A6`, `B4`, `C4`, `E5`, `F5`, `G4`, `H3` — như TLS/AES, Resume, SLA 99.9%/năm, Active-Active Multi-Master, epoll C10K, RAM GUI ≤ 50 MB) và ghi minh bạch tại [SRS §5.3](../../pdf-document/SRS.md#53-giới-hạn-đã-biết--các-mục-chủ-động-loại-bỏ-anti-illusion-scope-boundary).

### 2.2. Sáu Nguyên tắc Bất biến (The 6 Invariants) gắn kết 4 phân hệ

| Mã | Nguyên tắc bất biến | Phân hệ giữ cổng | Hệ quả nếu vi phạm |
| :-: | :--- | :-: | :--- |
| **NT1** | **TCP là dòng byte:** Luôn dùng `send_exact`/`recv_exact` + header cố định 42B có `payload_len` & CRC32 | **M1** | Dính gói, xé gói, giải mã JSON hỏng hoặc cấp phát OOM |
| **NT2** | **Fail-Closed Auth/Authz:** Mọi lệnh (trừ Register/Login) qua `fsp_session_validate` + `ctx->token` (`401`) → `fsp_can_access` 7 bước 0–6 (`403`) | **M2** | Lộ file `PRIVATE`, đánh tráo token giữa socket |
| **NT3** | **Sandbox tuyệt đối:** Đường dẫn ảo `/` ánh xạ `./storage/server_root`, kiểm chứng `realpath()` + `O_NOFOLLOW` + `*at()` | **M3** | Lỗ hổng Path Traversal đọc `/etc/passwd` hoặc thoát qua symlink |
| **NT4** | **Streaming 64 KB + `.part`:** Bộ đệm cố định 64 KB, kiểm CRC32 từng chunk, ghi `.part` rồi commit nguyên tử (`linkat`), lỗi thì xóa `.part` | **M3 (+ M1)** | Tràn RAM với file 500 MB, để lại file rác hỏng trên server |
| **NT5** | **Manifest-First cho thư mục:** Quét đệ quy dựng danh sách (lọc `READ`, bỏ symlink) → dựng khung thư mục → stream từng file | **M3 (+ M4)** | Mất thư mục rỗng, lỗi tạo file khi thư mục cha chưa tồn tại |
| **NT6** | **GUI bất đồng bộ:** Luồng GTK chỉ vẽ UI; mọi I/O socket chạy trên worker `pthread`, trả về UI duy nhất qua `g_idle_add()` | **M4** | Giao diện bị "Not Responding" khi tải file lớn hoặc mạng chậm |

> **Thứ tự khóa Mutex toàn cục (Chống Deadlock — `NFR-C2`):**  
> Khi một thao tác cần nhiều khóa, bắt buộc giữ đúng chiều:  
> **`fsp_vfs_lock` → `g_perm_lock` → `g_user_lock`**  
> *(Các khóa lá `g_session_lock`, `dispatcher g_lock`, `server->lock`, `client_net->mu` không bao giờ lồng ngược lại. Tuyệt đối **không giữ** `fsp_vfs_lock` hay khóa DB trong lúc chờ I/O mạng chặn.)*

---

## 3. KHẢO SÁT HỆ THỐNG TRÊN THỊ TRƯỜNG: VẬN HÀNH & GIAO DIỆN

Trước khi thiết kế FSP, việc hiểu các hệ thống ngoài đời thực giúp ta biết **ta kế thừa tinh hoa nào, bỏ đi điểm yếu nào, và vì sao phải thiết kế khác đi**.

### 3.1. So sánh về Cơ chế Vận hành (Network, Protocol, Auth & Storage)

| Tiêu chí | FTP cổ điển (RFC 959 / FileZilla Server) | SFTP (SSH File Transfer Protocol) | Google Drive / Nextcloud (Web/Cloud) | **FSP (Dự án Nhóm 7)** |
| :--- | :--- | :--- | :--- | :--- |
| **Số kết nối TCP** | **2 kết nối riêng:** Control (`:21`) + Data (mở cổng mới cho từng lần `LIST`/`STOR`/`RETR`) | **1 kết nối TCP** (`:22`), dồn kênh qua gói nhị phân | HTTP/1.1–HTTP/2–HTTP/3 nhiều request/stream trên TLS | **1 kết nối TCP duy nhất (`:8088`)** cho cả lệnh điều khiển & truyền chunk → tránh ác mộng NAT/Firewall của FTP Active/Passive |
| **Đóng gói bản tin (Framing)** | Văn bản ASCII kết thúc bằng `\r\n` (`CWD /home\r\n`) | Gói nhị phân tiền tố độ dài (`length + type + payload`) | HTTP Header + Content-Length / Chunked / Frames | **Frame nhị phân 42 byte** (`0xAA`, `type`, `payload_len` BE, `event[32]`, `CRC32`) + payload JSON phẳng/TSV hoặc `FileChunkHeader` 88B + dữ liệu thô |
| **Toàn vẹn dữ liệu** | Dựa vào TCP checksum 16-bit (yếu) và EOF đóng kênh data | MAC/AEAD mật mã trên từng gói SSH | TLS + checksum phía object storage | **CRC32 IEEE 802.3** ở cả tầng Frame lẫn từng `FILE_CHUNK` 64 KB + ghi tạm `.part` commit `linkat()` |
| **Mô hình Phân quyền** | Admin cấu hình quyền theo thư mục trên server | Theo user/group hệ điều hành Linux (POSIX DAC) | Owner + `Private / Shared (Viewer, Editor) / Public` (ACL theo người) | **Mô hình lai:** Linux DAC 9-bit (`r/w/s`) + Mức chia sẻ kiểu Google Drive (`PRIVATE`/`SHARED`/`PUBLIC`) + `share_list` ACL tối đa 32 người/đường dẫn |
| **Tìm kiếm từ xa** | Client phải gọi `LIST` đệ quy từng thư mục (tốn nhiều RTT mạng) | Client tự duyệt đệ quy | Server tìm qua chỉ mục (index) và lọc quyền | **Server tự duyệt (`SEARCH_QUERY`) trong 1 RTT**, lọc 100% qua `fsp_can_access(READ)` (Zero-Leak, tối đa 100 kết quả) |
| **Khả năng chịu lỗi kết nối** | Đứt kênh Control thường phải tự reconnect | Client tự reconnect thủ công | Stateless HTTP token/cookie tự retry | **Heartbeat `PING`/`PONG` 10s**, Auto-Reconnect Mode 2 (backoff mũ + Re-Auth + phục hồi `cwd`) + Active-Standby `--backup` + khóa split-brain `fcntl(F_SETLK)` |

### 3.2. So sánh về Giao diện Người dùng (UI/UX)

FSP kết hợp chủ đích 2 hình mẫu UX quen thuộc nhất với người dùng thực tế:
1. **Bố cục 2 ngăn từ FileZilla Client:**
   * *Top Bar:* Trạng thái kết nối (`user@host:port | Remote CWD`), cảnh báo reconnect, chuyển ngôn ngữ trực tiếp **English ↔ Tiếng Việt**.
   * *Command Log:* Hiển thị rõ lệnh giao thức (`DIR_LIST`, `UPLOAD`, `PERM_SET`...) và kết quả giống nhật ký FileZilla — cực hữu ích khi học và debug mạng.
   * *Dual Pane (`GtkPaned`):* Trái là **Local** (máy người dùng), Phải là **Remote** (server, hiển thị tên, kích thước, quyền `rws`, mức `PRV/SHR/PUB`).
   * *Transfer Queue:* Bảng hàng đợi phía dưới hiển thị hướng `↑`/`↓`, thanh tiến trình `%` cập nhật theo từng chunk 64 KB, trạng thái `Completed`/`Failed`.
2. **Trải nghiệm Chia sẻ & Tổ chức từ Google Drive / Trình quản lý file hiện đại:**
   * *Hộp thoại Phân quyền (UC13):* 3 mức `Private / Shared / Public` kèm mô tả động, công tắc `Read-only protection` cho chủ sở hữu, danh sách người được chia sẻ với dropdown vai trò `Viewer (Read)` / `Editor (Read & Write)` và checkbox áp dụng đệ quy.
   * *Folder Picker & Conflict Dialog (`FS_COPY`/`FS_MOVE`):* Cây thư mục đích lazy-load tuân thủ quyền `READ`, có nút `+ New Folder` ngay trong cây, và lựa chọn **Keep Both / Overwrite / Cancel** khi trùng tên đích (`409 Conflict`).

---

## 4. BẢN CHẤT TECH STACK & CẤU TRÚC MÃ NGUỒN FSP

### 4.1. Tại sao dùng đúng Tech Stack này?

| Công nghệ | Cấu hình thực tế trong `CMakeLists.txt` | Bản chất cần hiểu để đọc & sửa code |
| :--- | :--- | :--- |
| **C11 nghiêm ngặt** | `CMAKE_C_STANDARD 11`, `CMAKE_C_EXTENSIONS OFF`, `-Wall -Wextra -Wpedantic` | Không dùng phần mở rộng compiler tùy tiện; hỗ trợ sẵn `_Static_assert` và `<stdatomic.h>`. Bật `_POSIX_C_SOURCE=200809L` để lộ các API chuẩn POSIX (`getaddrinfo`, `sigaction`, `nanosleep`, `openat`, `linkat`, `strtok_r`, `CLOCK_MONOTONIC`). |
| **POSIX Raw TCP Sockets** | `<sys/socket.h>`, `<netinet/in.h>`, `<arpa/inet.h>`, `<netdb.h>`, `<poll.h>`, `<sys/uio.h>` | Làm việc trực tiếp với file descriptor (`fd`) của nhân Linux — bắt buộc hiểu vòng đời socket, byte order, short read/write, scatter-gather `sendmsg`, timeout và signal `SIGPIPE`. Cấm tuyệt đối thư viện cấp cao (`NFR-G3`). |
| **POSIX Threads (`pthread`)** | `find_package(Threads REQUIRED)` | Đa luồng chia sẻ chung không gian địa chỉ tiến trình → mọi biến dùng chung phải có `pthread_mutex_t` hoặc `atomic_*`, dùng `pthread_cond_t` để chờ sự kiện không tốn CPU (thay cho busy-wait). |
| **GTK 3 (`gtk+-3.0`)** | Build có điều kiện qua `pkg-config` | Thư viện GUI hướng sự kiện đơn luồng (single-threaded main loop). Mọi cập nhật widget từ luồng mạng phải đi qua `g_idle_add()`. Nghiệp vụ UI tách sang `gui_*_logic.c` (**Sans-IO**) để test không cần X11. |
| **CMake 3.16+ & CTest** | 17 target CTest + 8 thư viện tĩnh + 3 binary | Chia ranh giới phụ thuộc chặt chẽ giữa các tầng (xem biểu đồ bên dưới). |
| **Sanitizers & Format** | `ASan + UBSan`, `TSan`, `clang-format==18.1.3` | Công cụ phát hiện lỗi thời gian chạy: rò rỉ/tràn bộ nhớ (`ASan`), hành vi không xác định (`UBSan`), tranh chấp dữ liệu đa luồng (`TSan`). |

### 4.2. Kiến trúc Đóng gói Thư viện & Binary (`CMakeLists.txt`)

```mermaid
flowchart BT
    COMMON["libfsp_common.a<br/>(M1: socket, packet, crc32, json<br/>M2: sha256)"]
    SRV_CORE["libfsp_server_core.a<br/>(M1: server, dispatcher<br/>M2: user, session, perm, auth<br/>M3: vfs, transfer, search)"]
    SRV_BIN["Binary: fsp_server<br/>(src/server/server_main.c)"]

    CLI_API["libfsp_client_api.a<br/>(M4: SDK 23 ops + fsp_i18n EN/VI)"]
    CLI_NET["libfsp_client_net.a<br/>(M4: worker pthread + Mode 2 Resilience)"]
    CLI_CORE["libfsp_cli_core.a<br/>(M4: cli_cmd.c)"]
    CLI_BIN["Binary: fsp_client_cli<br/>(độc lập X11)"]

    GUI_LOG["libfsp_gui_login_logic.a<br/>libfsp_gui_main_logic.a<br/>(Sans-IO headless testable)"]
    GUI_BIN["Binary: fsp_client_gui<br/>(GTK 3 — build khi có gtk+-3.0)"]

    COMMON --> SRV_CORE --> SRV_BIN
    COMMON --> CLI_API
    CLI_API --> CLI_NET
    CLI_API --> CLI_CORE
    CLI_CORE & CLI_NET --> CLI_BIN
    CLI_NET --> GUI_LOG --> GUI_BIN
```

---

## 5. HƯỚNG DẪN SETUP MÔI TRƯỜNG, BUILD & CHẠY KIỂM THỬ (LINUX / WSL2)

### 5.1. Cài đặt công cụ (chạy 1 lần trên Ubuntu 20.04/22.04/24.04 hoặc WSL2)

```bash
# 1. Công cụ biên dịch C11, CMake, GTK 3 và Python
sudo apt update
sudo apt install -y build-essential cmake pkg-config libgtk-3-dev python3 python3-pip

# 2. Cài đúng phiên bản clang-format theo CI (18.1.3)
python3 -m pip install --user --break-system-packages clang-format==18.1.3

# 3. Kiểm tra môi trường đồ họa nếu dùng WSL2 (WSLg trên Windows 11)
echo "DISPLAY=$DISPLAY"    # Kỳ vọng khác rỗng (ví dụ :0)
clang-format --version     # Kỳ vọng 18.1.3
```

### 5.2. Build & Chạy Kiểm thử (4 chế độ chuẩn CI)

```bash
# Cách nhanh bằng script 1 lệnh (build + CTest + smoke test server/CLI cô lập):
./scripts/build-and-test.sh release     # tùy chọn: release | asan | tsan | all
```

Hoặc chạy thủ công từng cổng kiểm định:

```bash
# Cổng 1: Định dạng C11 & Living Docs Governance
find include src tests -type f \( -name "*.h" -o -name "*.c" \) -exec clang-format --dry-run --Werror {} +
python3 scripts/check_docs_governance.py

# Cổng 2: Build Release (+ fsp_client_gui nếu có GTK 3) & chạy toàn bộ 17/17 CTest
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# Cổng 3: Build ASan + UBSan (NFR-G1 — 0 memory leak, 0 UB)
cmake -B build-asan -S . -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g"
cmake --build build-asan --parallel
ctest --test-dir build-asan --output-on-failure -E FSP_M3_Transfer_Large

# Cổng 4: Build ThreadSanitizer (NFR-C3 — 0 data race; trên WSL2 bọc 'setarch x86_64 -R')
cmake -B build-tsan -S . -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_FLAGS="-fsanitize=thread -fno-omit-frame-pointer -g -O1"
cmake --build build-tsan --parallel
setarch x86_64 -R ctest --test-dir build-tsan --output-on-failure -E FSP_M3_Transfer_Large
```

---

## 6. SỔ TAY CẤU HÌNH (CONFIGURATION REFERENCE)

Khi giảng viên hoặc bài kiểm thử yêu cầu "đổi cổng, đổi timeout, giới hạn số client, hoặc đổi ngôn ngữ/backup server", hãy tra cứu đúng bảng dưới đây — **phân biệt rõ vùng được phép config và vùng bị khóa cứng**.

### 6.1. Tham số dòng lệnh lúc chạy (Runtime CLI Flags — không cần biên dịch lại)

| Chương trình | Cú pháp & Tham số | Mặc định | Ý nghĩa |
| :--- | :--- | :--- | :--- |
| **`fsp_server`** | `./build/fsp_server [port]` | `8088` | Mở cổng lắng nghe TCP (`1..65535`). Tự tạo `./storage/server_root`, giữ khóa `storage/.fsp_server.lock`. Hỗ trợ `-h` / `--help`. |
| **`fsp_client_gui`** | `./build/fsp_client_gui [--lang en\|vi] [--backup host:port ...]` | `--lang en` | Khởi chạy Desktop GUI GTK 3. Có thể truyền nhiều cờ `--backup` (tổng tối đa 4 endpoint gồm primary) cho Active-Standby failover (`NFR-D4`). |
| **`fsp_client_cli`** | `./build/fsp_client_cli [--host H] [--port P] [--backup host:port ...] [--lang en\|vi]` | `127.0.0.1:8088`, `en` | Khởi chạy CLI Client độc lập X11 với 23 lệnh tương tác. |

### 6.2. Tham số Biên dịch (Compile-time Config — cần `cmake --build`)

| Tệp cấu hình | Hằng số | Giá trị hiện tại | Ý nghĩa & Lưu ý khi thay đổi |
| :--- | :--- | :---: | :--- |
| [include/common/Config.h](../../../include/common/Config.h) | `FSP_SERVER_PORT` | `8088u` | Cổng mặc định khi không truyền tham số cho `fsp_server`. |
| `include/common/Config.h` | `FSP_BACKLOG` | `64` | Hàng đợi `listen()` của kernel cho kết nối chờ `accept()`. |
| `include/common/Config.h` | `FSP_MAX_CLIENTS` | `64` | Trần tối đa số kết nối đồng thời (`client_thread`). Đổi được ở runtime trong test qua `fsp_server_set_max_clients()`. |
| `include/common/Config.h` | `FSP_BUFFER_SIZE` | `131072` (128 KB) | Giới hạn payload tối đa của 1 frame. **Phải luôn `>= 88 + 65536` (`FSP_CHUNK_HEADER_SIZE + FSP_DEFAULT_CHUNK_SIZE`)**. |
| `include/common/Config.h` | `FSP_SOCKET_TIMEOUT_S` | `30` (giây) | Ngưỡng `SO_RCVTIMEO` & `SO_SNDTIMEO` trên server. Phải lớn hơn chu kỳ heartbeat client (`10s`). |
| `include/common/Config.h` | `FSP_PATH_MAX` | `512` | Độ dài tối đa đường dẫn ảo (gồm `\0`). |
| `include/common/Config.h` | `FSP_DEFAULT_SERVER_STORAGE` | `"./storage/server_root"` | Thư mục gốc vật lý ánh xạ cho `/` ảo. |
| [include/server/fsp_session.h](../../../include/server/fsp_session.h) | `FSP_SESSION_TIMEOUT_S` / `FSP_MAX_SESSIONS_PER_USER` | `1800` (30p) / `8u` | TTL phiên (đo bằng `CLOCK_MONOTONIC`) và trần phiên đồng thời PA1 mỗi tài khoản (`409`). |
| [include/server/fsp_user.h](../../../include/server/fsp_user.h) | `FSP_LOCKOUT_SECONDS` / `FSP_MAX_LOGIN_FAILS` | `300` (5p) / `5` | Chống brute-force đăng nhập. |
| [include/server/fsp_perm.h](../../../include/server/fsp_perm.h) | `FSP_MAX_ACL_ENTRIES` | `32` | Số user tối đa trong `share_list` mỗi đường dẫn (vượt → `413`). |

> [!CAUTION]
> **VÙNG CẤM TỰ Ý SỬA (`include/common/FSPProtocol.h`):**  
> `FSP_MAGIC_BYTE` (`0xAA`), `FSPHeader` (**đúng 42 byte**), `FileChunkHeader` (**đúng 88 byte**), `FSP_DEFAULT_CHUNK_SIZE` (**64 KB**), các mã `fsp_msg_type_t`, `fsp_status_t`, và tên sự kiện `FSP_EV_*` là **hợp đồng giao thức đóng băng** bảo vệ bởi `_Static_assert`. Không bao giờ tự ý thay đổi nếu chưa có sự đồng thuận của cả 4 thành viên.

### 6.3. Cấu trúc Kho Lưu trữ Runtime (`./storage/`, tự khởi tạo khi chạy)

```text
storage/
├── .fsp_server.lock        # Khóa độc quyền POSIX fcntl(F_SETLK) chống chạy trùng 2 server
├── users.json              # JSON-lines danh sách tài khoản (Salted SHA-256, ghi .tmp + fsync + rename)
├── permissions.json        # JSON-lines metadata phân quyền & ACL (ghi .tmp + fsync + rename)
├── server_root/            # Sandbox gốc "/" của VFS
│   └── home/<username>/    # Thư mục cá nhân tự tạo khi đăng ký (0755, PRIVATE)
└── client_downloads/       # Thư mục tải về mặc định của client
```

---

## 7. HƯỚNG DẪN VẬN HÀNH & SỬ DỤNG SẢN PHẨM (SERVER, GTK 3 GUI & CLI)

### 7.1. Khởi chạy Server (Primary & Cold-Standby)
```bash
# Terminal 1 — Khởi chạy Primary trên cổng 8088 (Ctrl+C để dừng êm - Graceful Shutdown)
./build/fsp_server 8088
```
* **Thử nghiệm Failover Active-Standby (`NFR-D4`):** Khi muốn giả lập sự cố Primary, bấm `Ctrl+C` ở Terminal 1 rồi chạy `./build/fsp_server 8089` (trỏ cùng thư mục `./storage/`). Lưu ý **không bật cùng lúc 2 server trên cùng `./storage/`** vì khóa `storage/.fsp_server.lock` sẽ chủ động từ chối tiến trình thứ hai để chống split-brain ([ADR-0002](../../adrs/0002-multi-user-session-cap-and-storage-lock.md)).

### 7.2. Sử dụng Desktop GUI (`fsp_client_gui`)
```bash
# Terminal 2 — Mở GUI (mặc định tiếng Anh, sẵn sàng failover sang :8089)
./build/fsp_client_gui --backup 127.0.0.1:8089
```
1. **Đăng ký / Đăng nhập:** Nhập `Server` (`127.0.0.1`), `Port` (`8088`), `Username` (3–32 ký tự `[A-Za-z0-9_]`), `Password` (6–128 byte) → bấm **Register** rồi **Sign In**.
2. **Duyệt & Quản lý file:** Ngăn trái là máy Local, ngăn phải là Remote. Dùng nút `[Upload →]`, `[← Download]`, `[New Folder]`, `[Rename]`, `[Copy]`, `[Move]` (mở **Folder Picker** có `+ New Folder`), `[Delete]`.
3. **Phân quyền kiểu Google Drive:** Chọn tệp/thư mục bên Remote → bấm **[Permissions]** → chọn `Private` / `Shared` / `Public`, tùy chọn `Read-only protection`, thêm người dùng với vai trò `Viewer (Read)` / `Editor (Read & Write)` và tick áp dụng đệ quy → **[Save]**.
4. **Tìm kiếm Zero-Leak:** Bấm **[Search]** trên thanh trên cùng → nhập từ khóa & đuôi tệp (vd `.pdf`) → chọn kết quả → **[Download Selected]**.
5. **Đổi ngôn ngữ trực tiếp:** Chọn `English` / `Tiếng Việt` trên dropdown góc trên — toàn bộ nhãn, thông báo lỗi & nhật ký chuyển đổi tức thì.

### 7.3. Sử dụng CLI Client (`fsp_client_cli` — độc lập X11)
```bash
# Terminal 3 — Chạy CLI Client
./build/fsp_client_cli --host 127.0.0.1 --port 8088 --lang en
```
Gõ `help` để xem đủ **23 lệnh**:
* **Phiên:** `register <user> <pass> [full_name]`, `login <user> <pass>`, `logout`, `ping`, `lang <en|vi>`, `quit`
* **Thư mục & File:** `pwd`, `ls [path]`, `cd <path>`, `mkdir <path>`, `rm <path>`, `mv [-f|-r] <src> <dst>`, `cp [-f|-r] <src> <dst>`
* **Truyền tải & Tìm kiếm:** `put <local> [remote]`, `get <remote> [local]`, `putdir <local_dir> [remote_dir]`, `getdir <remote_dir> [local_dir]`, `find <keyword> [ext]`
* **Phân quyền:** `getperm <path>`, `chmod <path> <octal> [private|shared|public] [-R]`, `share <path> <user> <r|rw|rws> [-R]`, `unshare <path> <user> [-R]`

> Xem kịch bản Demo trực tiếp An–Bình–Chi (~6 phút) và danh sách edge-case QA tại [CHECKPOINT-DEMO-GUIDE.md](../../CHECKPOINT-DEMO-GUIDE.md).

---

## 8. XỬ LÝ SỰ CỐ THƯỜNG GẶP (TROUBLESHOOTING)

| Triệu chứng | Nguyên nhân gốc | Cách khắc phục |
| :--- | :--- | :--- |
| `Another fsp_server instance already holds storage/.fsp_server.lock` | Đã có 1 tiến trình `fsp_server` khác đang chạy trên cùng `./storage/` (cơ chế chống split-brain `ADR-0002`). | Dừng tiến trình server đang chạy (`Ctrl+C` hoặc `pkill fsp_server`) rồi chạy lại. |
| `Cannot listen on port 8088: Address already in use` | Cổng `8088` đang bị chương trình khác chiếm. | Đổi cổng (vd `./build/fsp_server 8089`) hoặc kiểm tra bằng `ss -tlnp \| grep 8088`. |
| `fsp_client_gui` không được build trong `build/` | Chưa cài `libgtk-3-dev` hoặc `pkg-config`. | Chạy `sudo apt install -y pkg-config libgtk-3-dev`, xóa cache và `cmake -B build -S .` lại. |
| Mở `fsp_client_gui` báo `cannot open display` trên WSL | Thiếu biến `DISPLAY` hoặc WSL1 chưa có X server. | Dùng WSL2 (Windows 11 WSLg) hoặc kiểm tra `echo $DISPLAY`; dùng `fsp_client_cli` làm dự phòng không cần X11. |
| Chạy `build-tsan` bị treo/crash sớm `FATAL: ThreadSanitizer: unexpected memory mapping` trên WSL2 | ASLR của kernel Linux/WSL2 xung đột dải địa chỉ shadow memory của TSan. | Bọc lệnh chạy bằng `setarch x86_64 -R ctest --test-dir build-tsan --output-on-failure`. |
| CI báo lỗi `clang-format` dù đã format ở máy local | Phiên bản `clang-format` cài qua `apt` khác `18.1.3`. | Cài đúng `clang-format==18.1.3` qua `pip` và chạy lại lệnh format ở §5.2. |
