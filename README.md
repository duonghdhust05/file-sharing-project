# FSP: Client-Server Online File Sharing Application

> **Đồ án môn học: Lập trình Mạng (Networking Program) — Đề tài 6 (Topic 6) — Nhóm 7**  
> **Ngôn ngữ:** C (chuẩn **C11** — POSIX Raw TCP Sockets `<sys/socket.h>`, `pthread`)  
> **Giao diện:** Desktop GUI (**GTK 3**) & CLI Client độc lập X11 (**Song ngữ EN / VI**)

[![CI Pipeline](https://github.com/duonghdhust05/file-sharing-project/actions/workflows/ci.yml/badge.svg)](https://github.com/duonghdhust05/file-sharing-project/actions/workflows/ci.yml)
[![C11](https://img.shields.io/badge/Language-C11-blue.svg)](https://en.wikipedia.org/wiki/C11_(C_standard_revision))
[![CMake](https://img.shields.io/badge/CMake-3.16%2B-brightgreen.svg)](https://cmake.org/)
[![GTK3](https://img.shields.io/badge/GUI-GTK%203-orange.svg)](https://www.gtk.org/)

---

## 1. TỔNG QUAN & TÍNH NĂNG CỐT LÕI (AS-BUILT v1.0)

**FSP (File Sharing Protocol)** là hệ thống chia sẻ tệp tin trực tuyến mô hình Client-Server viết hoàn toàn bằng **C11 + POSIX Raw TCP Sockets** (không dùng thư viện mạng cấp cao), lấy cảm hứng bố cục 2 ngăn từ **FileZilla Client** kết hợp trải nghiệm phân quyền & quản lý thư mục trực quan kiểu **Google Drive / WinRAR**.

Hệ thống đã hoàn thiện **13/13 Use Case (`UC01`–`UC13`)** và **28/28 NFR chính thức (`20 MUST + 8 SHOULD`)**:

* **Giao thức nhị phân FSP tự thiết kế ([FSPProtocol.h](include/common/FSPProtocol.h)):**
  * Header cố định **42 byte** (`FSPHeader`, Magic `0xAA`, độ dài payload big-endian, tên sự kiện 32B, CRC32 IEEE 802.3) cùng vòng lặp `send_exact`/`recv_exact` giải quyết triệt để **dính gói (sticky packets)** và **phân mảnh TCP**.
  * Header chunk cố định **88 byte** (`FileChunkHeader`) cho truyền dữ liệu theo khối cố định **64 KB**.
* **Xác thực, Phiên & Chống Split-Brain (M2 + ADR-0002):**
  * Đăng ký / đăng nhập với **Salted SHA-256** (16 byte salt từ `/dev/urandom`, so khớp constant-time), chống brute-force (khóa 5 phút sau 5 lần sai), chống trùng username hoa/thường trên NTFS/WSL2.
  * Phiên token 64-hex (TTL 30 phút dùng `CLOCK_MONOTONIC`), ràng buộc chặt theo socket (`ctx->token`), trần **8 phiên đồng thời/user** (`409 Conflict`), và khóa độc quyền `storage/.fsp_server.lock` (`fcntl F_SETLK`) chống chạy trùng 2 server.
* **Hệ thống Tệp Ảo (VFS Sandbox) & Quản lý File/Thư mục (M3):**
  * Cô lập 100% trong `./storage/server_root` qua `realpath()` + `openat(..., O_NOFOLLOW | O_CLOEXEC)` chống **Path Traversal** và symlink escape (`403`).
  * Đầy đủ lệnh kiểu FTP (`ls`, `cd`, `pwd`, `mkdir`, `rm`, `mv`) và **Sao chép (`FS_COPY`) / Di chuyển (`FS_MOVE`) phía server** hỗ trợ 3 chế độ xử lý trùng tên (`fail` / `rename` tự thêm hậu tố ` (1)` giữ đuôi file / `overwrite` kiểm quyền toàn cây đích kèm rollback nguyên tử).
* **Truyền Tệp 64 KB O(1) RAM, Truyền Thư mục & Tìm kiếm Zero-Leak (M3):**
  * Upload/Download bằng bộ đệm cố định **64 KB** (đã kiểm chứng truyền file **500 MB** giữ nguyên RSS RAM `O(1)`), kiểm tra **CRC32 từng chunk**, ghi file tạm `.part` rồi commit nguyên tử bằng `linkat()` (tự dọn `.part` khi lỗi hoặc đứt TCP).
  * Truyền cả cây thư mục đệ quy qua **Manifest 2 pha** (bỏ symlink, lọc theo quyền `READ`, báo số mục `skipped`) và tìm kiếm theo tên/đuôi file **Zero-Leak** (không lộ tệp `PRIVATE`, tối đa 100 kết quả).
* **Phân quyền Linux 9-bit + Mức chia sẻ kiểu Google Drive (M2 + M4):**
  * Mô hình 2 tác nhân (`Guest` / `User`), thuật toán **`fsp_can_access` 7 bước (`0–6`)** với **Strict Owner Authority**, 3 mức `PRIVATE` / `SHARED` / `PUBLIC`, danh sách ACL tối đa 32 người/đường dẫn, áp dụng đệ quy an toàn và thừa hưởng quyền thư mục cha (`FR-6.7`).
  * Hộp thoại Phân quyền kiểu **Google Drive** trên GTK 3: mô tả động theo mức chia sẻ, `Read-only protection` (Owner-only bits xóa sạch `0077`), dropdown vai trò `Viewer (Read)` / `Editor (Read & Write)`, nút `Add` cập nhật nguyên tử.
* **Desktop GUI GTK 3 Không Treo, Folder Picker & Resilience Mode 2 (M4 + ADR-0001):**
  * Tách biệt luồng GTK UI và luồng mạng `pthread` (`g_idle_add()`), hàng đợi truyền tải `%` theo chunk 64 KB, nhật ký lệnh kiểu FileZilla, chuyển đổi trực tiếp **Tiếng Anh (mặc định) ↔ Tiếng Việt**.
  * **Folder Picker Dialog** cho Copy/Move với cây thư mục lazy-load tuân thủ phân quyền, nút **`+ New Folder`** tạo thư mục ngay trong cây, và hộp thoại xác nhận trùng tên (**Keep Both / Overwrite / Cancel**).
  * **Client Resilience (`NFR-D4`):** Heartbeat `PING`/`PONG` 10s, tự động kết nối lại Mode 2 (backoff mũ + re-auth + khôi phục `cwd`) và failover máy chủ dự phòng qua `--backup host:port` (`RTO ≤ 5s`, `RPO = 0`).

---

## 2. CẤU TRÚC THƯ MỤC DỰ ÁN

```text
file-sharing-project/
├── .github/workflows/            # CI/CD GitHub Actions (ci.yml, release.yml)
├── .clang-format                 # Chuẩn format C11 (clang-format 18.1.3)
├── CMakeLists.txt                # Cấu hình build CMake 3.16+ & 17 suite CTest
├── AGENTS.md                     # Hiến pháp kỹ thuật & quy trình TDD/Audit
├── README.md                     # Tài liệu giới thiệu & hướng dẫn chạy nhanh (tệp này)
├── scripts/
│   ├── build-and-test.sh         # Script 1 lệnh build + CTest + smoke test E2E
│   └── check_docs_governance.py  # Cổng kiểm tra tính nhất quán tài liệu & @covers
├── docs/                         # BỘ TÀI LIỆU CHUẨN HÓA (AS-BUILT)
│   ├── README.md                 # Bản đồ tài liệu & phân công bàn giao 4 thành viên
│   ├── WBS.md                    # Phân rã công việc & lộ trình Wave 1–3 (v2.3)
│   ├── CHECKPOINT-DEMO-GUIDE.md  # Sổ tay chạy Demo trực tiếp 13/13 UC & Failover
│   ├── pdf-document/
│   │   ├── SRS.md                # Đặc tả Yêu cầu Phần mềm (v3.4 — Nguồn sự thật duy nhất)
│   │   └── SDD.md                # Thiết kế Phần mềm HLD + LLD As-Built (v2.3)
│   ├── uc-details/               # Đặc tả 13 UC + UC-CHECKLIST.md + NFR-CHECKLIST.md (28 NFR)
│   ├── adrs/                     # Quyết định kiến trúc (ADR-0001 Resilience, ADR-0002 Multi-User)
│   ├── TDD/                      # Chuẩn kiểm thử 4 tầng & 6 Adversarial Probes
│   └── archive/                  # LEARNING-ROADMAP.md, CICD.md, PRESENTATION-SLIDES.md
├── include/
│   ├── common/                   # FSPProtocol.h (42B/88B), Config.h, socket, packet, crc32, json, sha256
│   ├── server/                   # server, dispatcher, auth_handler, user, session, perm, vfs, transfer, search
│   └── client/                   # fsp_client_api, fsp_i18n, client_net, fsp_cli, gui, gui_*_logic
├── src/
│   ├── common/                   # libfsp_common.a (dùng chung Server & Client)
│   ├── server/                   # fsp_server (1 thread/client, tối đa FSP_MAX_CLIENTS = 64)
│   ├── client_api/               # libfsp_client_api.a (SDK 23 thao tác + từ điển EN/VI)
│   ├── client_net.c              # libfsp_client_net.a (worker pthread + Mode 2 Resilience)
│   ├── client_cli/               # fsp_client_cli (23 lệnh, chạy độc lập không cần X11)
│   └── client_gui/               # fsp_client_gui (GTK 3 + Sans-IO logic tách rời để test)
├── tests/                        # 16 file test C11 + test_util.h (17 target CTest)
└── storage/                      # Kho lưu trữ runtime (được .gitignore, tự khởi tạo khi chạy)
```

---

## 3. HƯỚNG DẪN CÀI ĐẶT, BUILD & CHẠY ỨNG DỤNG (LINUX / WSL2)

### 3.1 Yêu cầu môi trường
* **Hệ điều hành:** Linux (Ubuntu 20.04 / 22.04 / 24.04) hoặc **WSL2** trên Windows (WSLg hỗ trợ sẵn GTK 3 GUI).
* **Trình biên dịch & công cụ:** GCC 9+ / Clang 10+ (`-std=c11`), CMake ≥ 3.16, `pkg-config`, `libgtk-3-dev`, `python3`, `clang-format==18.1.3`.

```bash
# Cài đặt gói phụ thuộc trên Ubuntu / WSL2
sudo apt update && sudo apt install -y build-essential cmake pkg-config libgtk-3-dev python3-pip
python3 -m pip install --user --break-system-packages clang-format==18.1.3
```

### 3.2 Build & Chạy Kiểm thử Tự động
```bash
# Cách 1: Build chuẩn & chạy toàn bộ 17 suite CTest
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# Cách 2: Dùng script tổng hợp (build + CTest + smoke test server/CLI cô lập)
./scripts/build-and-test.sh release     # tùy chọn: release | asan | tsan | all
```

### 3.3 Khởi chạy Server, Desktop GUI & CLI Client

```bash
# 1. Khởi chạy Server (mặc định lắng nghe cổng 8088, tự tạo storage/server_root)
./build/fsp_server 8088

# 2. Mở giao diện Desktop GTK 3 (mặc định tiếng Anh; đổi ngôn ngữ trực tiếp trên UI)
./build/fsp_client_gui
# Hoặc chỉ định ngôn ngữ & server dự phòng (Active-Standby failover NFR-D4):
./build/fsp_client_gui --lang vi --backup 127.0.0.1:8089

# 3. Hoặc dùng CLI Client trên terminal (độc lập X11, gõ 'help' để xem 23 lệnh)
./build/fsp_client_cli --host 127.0.0.1 --port 8088 --lang en
```

---

## 4. KIỂM THỬ & CỔNG CHẤT LƯỢNG CI/CD

Mọi thay đổi trước khi merge đều phải vượt qua đầy đủ các cổng kiểm chứng tự động (xem [.github/workflows/ci.yml](.github/workflows/ci.yml) và [docs/TDD/README.md](docs/TDD/README.md)):

```bash
# 1. Kiểm tra format C11 & Living Docs Governance
find include src tests -type f \( -name "*.h" -o -name "*.c" \) -exec clang-format --dry-run --Werror {} +
python3 scripts/check_docs_governance.py

# 2. Kiểm tra rò rỉ bộ nhớ & Undefined Behavior (ASan + UBSan — NFR-G1)
cmake -B build-asan -S . -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all -g"
cmake --build build-asan --parallel
ctest --test-dir build-asan --output-on-failure

# 3. Kiểm tra Data Race đa luồng (TSan — NFR-C3; thêm 'setarch x86_64 -R' trên WSL2)
cmake -B build-tsan -S . -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=thread -g -O1"
cmake --build build-tsan --parallel
setarch x86_64 -R ctest --test-dir build-tsan --output-on-failure
```

---

## 5. PHÂN CÔNG NHÓM 4 THÀNH VIÊN (GROUP 7)

| Thành viên | MSSV | Phân hệ | Phạm vi cốt lõi (C11) | Tài liệu chi tiết |
| :--- | :---: | :--- | :--- | :--- |
| **Trần Sỹ Nguyên** | `20235985` | **M1 — Network Engine** | Raw POSIX TCP Socket, Frame 42B (`send_exact`/`recv_exact`), CRC32, JSON phẳng, Event Dispatcher, Server 1 thread/client (`SO_RCVTIMEO`/`SO_SNDTIMEO`, `FSP_MAX_CLIENTS = 64`), `PING`/`PONG` | [WBS.md](docs/WBS.md) · [SDD.md §4](docs/pdf-document/SDD.md) |
| **Bùi Đức Hiếu** | `20235931` | **M2 — Auth & Permissions** | Quản lý User (Salted SHA-256, lockout 5 phút), Session Token (PA1 8 phiên, `ctx->token`), `fsp_can_access` **7 bước 0–6** (Strict Owner Authority), `PERM_GET`/`PERM_SET` nguyên tử & đệ quy | [WBS.md](docs/WBS.md) · [SDD.md §5](docs/pdf-document/SDD.md) |
| **Vũ Nhật Minh Dương** | `20235925` | **M3 — VFS, Transfer & Search** | VFS Sandbox (`realpath` + `O_NOFOLLOW`), lệnh FTP + `FS_COPY`/`FS_MOVE` (`conflict` modes), truyền file 64 KB (`.part` + CRC32, O(1) RAM 500 MB), truyền thư mục Manifest & tìm kiếm Zero-Leak | [WBS.md](docs/WBS.md) · [SDD.md §6](docs/pdf-document/SDD.md) |
| **Hà Đức Dương** | `20235923` | **M4 — Client SDK, GUI & CLI** | `libfsp_client_api`, `fsp_i18n` (EN/VI), `client_net` (Mode 2 Auto-Reconnect & Failover), CLI 23 lệnh, GTK 3 GUI 2 ngăn, Folder Picker (`+ New Folder`), Google Drive Permissions UI, tích hợp & CI/Docs Lead | [WBS.md](docs/WBS.md) · [SDD.md §7](docs/pdf-document/SDD.md) |

---

## 6. QUY TRÌNH GIT & CONVENTIONAL COMMITS

* `main`: Nhánh chốt chính thức (nhận merge từ `develop` sau khi toàn bộ CI Gate xanh).
* `develop`: Nhánh tích hợp chung của nhóm 4 thành viên.
* Nhánh phát triển cá nhân: `feat/m1-network-engine`, `feat/m2-auth-permissions`, `feat/m3-filesystem-transfer`, `feat/m4-gui-client`.
* Quy ước commit: `feat(...)`, `fix(...)`, `docs(...)`, `test(...)`, `refactor(...)`, `chore(...)`.

---

## 7. BẢN ĐỒ TÀI LIỆU CHÍNH THỨC

1. 🧭 **Bản đồ & Hướng dẫn bàn giao:** [docs/README.md](docs/README.md)
2. 📄 **Đặc tả Yêu cầu Phần mềm (SSOT):** [docs/pdf-document/SRS.md](docs/pdf-document/SRS.md) *(v3.4 — 13 UC, 28 NFR)*
3. 📘 **Thiết kế Phần mềm (HLD + LLD):** [docs/pdf-document/SDD.md](docs/pdf-document/SDD.md) *(v2.3 As-Built)*
4. ⚙️ **Hợp đồng Giao thức FSP:** [include/common/FSPProtocol.h](include/common/FSPProtocol.h)
5. ✅ **Checklist Tiến độ & Kiểm chứng:** [UC-CHECKLIST.md](docs/uc-details/UC-CHECKLIST.md) · [NFR-CHECKLIST.md](docs/uc-details/NFR-CHECKLIST.md) · [WBS.md](docs/WBS.md) *(v2.3)*
6. 🏗️ **Quyết định Kiến trúc (ADRs):** [ADR-0001 (Resilience & Failover)](docs/adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) · [ADR-0002 (Multi-User & Split-Brain Lock)](docs/adrs/0002-multi-user-session-cap-and-storage-lock.md)
7. 🎬 **Sổ tay Demo & Bảo vệ:** [docs/CHECKPOINT-DEMO-GUIDE.md](docs/CHECKPOINT-DEMO-GUIDE.md) · [docs/archive/LEARNING-ROADMAP.md](docs/archive/LEARNING-ROADMAP.md)
8. 🛡️ **Quy chuẩn Kiểm thử & Hiến pháp Kỹ thuật:** [docs/TDD/README.md](docs/TDD/README.md) · [AGENTS.md](AGENTS.md)
