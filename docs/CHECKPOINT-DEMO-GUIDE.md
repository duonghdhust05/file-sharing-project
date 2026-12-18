# DEMO & DEFENSE HANDBOOK: LIVE DEMO SCRIPT (13/13 UCs), QA EDGE CASES & SLIDE SPEAKER NOTES

> **Phạm vi đồng bộ:** `develop` (**13/13 UC**, **28/28 NFR**, **17/17 CTest**, [ADR-0001](adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) `NFR-D4` Active-Standby Failover, [ADR-0002](adrs/0002-multi-user-session-cap-and-storage-lock.md) Multi-User Hardening & Split-Brain Lock).  
> **CHIẾN LƯỢC BUỔI DEMO & BẢO VỆ (ĐỌC KỸ TRƯỚC KHI CHẠY):**
> 1. **Trong buổi Demo chính thức (~6 phút):** **CHỈ DEMO LUỒNG HAPPY PATH + FAILOVER CÓ KỊCH BẢN** (An–Bình–Chi theo `SRS §3.4`: đăng ký → tạo/upload cả thư mục → phân quyền `share_list` đệ quy → Bình tìm kiếm & tải về, Chi Zero-Leak → Active-Standby failover → đổi EN/VI → đăng xuất) theo **Phần 2**.
> 2. **Trong lúc tập luyện & Q&A (Defense):** **BẮT BUỘC tự test toàn bộ bảng Exception / Multi-User / Security Edge Cases** ở **Phần 3** để giải thích chính xác từng cơ chế trong code khi giảng viên hỏi vặn.

---

## PHẦN 1 — CHUẨN BỊ NHÁNH GIT & MÔI TRƯỜNG WSL (DÀNH CHO CẢ 4 THÀNH VIÊN)

### 1.1. Lấy đúng nhánh & biên dịch sạch trên Ubuntu / WSL2
Mở **Ubuntu / WSL Terminal**, di chuyển vào thư mục repo và chạy:

```bash
# 1. Cập nhật nhánh develop (đủ 13/13 UC, NFR-D4 heartbeat 10s nên GUI rỗi không bị ngắt 30s)
git fetch origin
git checkout develop && git pull origin develop

# 2. Cài thư viện biên dịch & GTK 3 (chỉ cần chạy 1 lần trên mỗi máy)
sudo apt update
sudo apt install -y build-essential cmake pkg-config libgtk-3-dev

# 3. Kiểm tra hỗ trợ đồ họa trên WSL (WSLg trên Win 11 hoặc X11 trên Win 10)
echo "DISPLAY=$DISPLAY"   # Phải khác rỗng (thường là :0)

# 4. Build Release (gồm fsp_server, fsp_client_gui, fsp_client_cli và 17 CTest)
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

### 1.2. Chuẩn bị dữ liệu mẫu Local & Khởi động hệ thống

**Terminal 1 (WSL) — Tạo dữ liệu mẫu & chạy Server Primary (`:8088`):**
```bash
rm -rf /tmp/fsp_demo_src /tmp/fsp_demo_dl
mkdir -p /tmp/fsp_demo_src/BaoCao/sub /tmp/fsp_demo_dl
printf "Bao cao tong hop nhom 7\n" > /tmp/fsp_demo_src/BaoCao/baocao_v1.pdf
printf "Ghi chu chi tiet\n"        > /tmp/fsp_demo_src/BaoCao/sub/notes.txt
printf "Tai lieu rieng tu\n"       > /tmp/fsp_demo_src/secret.txt
dd if=/dev/urandom of=/tmp/fsp_demo_src/sample_5mb.bin bs=1M count=5 status=none
sha256sum /tmp/fsp_demo_src/sample_5mb.bin

# Reset storage về trạng thái sạch và chạy Primary Server (chỉ nhận tham số [port])
rm -rf ./storage
./build/fsp_server 8088
```

**Terminal 2, 3, 4 (WSL) — Mở 3 cửa sổ GTK 3 GUI cho `an_user`, `binh`, `chi` (kèm `--backup` sẵn sàng failover):**
```bash
# Mặc định 100% English; hỗ trợ failover tự động sang Standby :8089 khi Primary :8088 dừng
./build/fsp_client_gui --backup 127.0.0.1:8089
# Hoặc mở sẵn Tiếng Việt: ./build/fsp_client_gui --lang vi --backup 127.0.0.1:8089
```

*(Lưu ý về khóa split-brain `storage/.fsp_server.lock`: chỉ bật Standby `./build/fsp_server 8089` **sau khi** dừng Primary `:8088` — nếu cố bật song song cả hai trên cùng `storage/`, Standby sẽ từ chối ngay với cảnh báo chống split-brain theo [ADR-0002](adrs/0002-multi-user-session-cap-and-storage-lock.md).)*

---

## PHẦN 2 — KỊCH BẢN DEMO TRỰC TIẾP: AN – BÌNH – CHI + FAILOVER (13/13 UCs, ~6 PHÚT)

> **Nguyên tắc trên sân khấu:** Không gõ nhầm, mọi file mẫu `/tmp/fsp_demo_src` & `/tmp/fsp_demo_dl` tạo sẵn trước khi trình bày. *(Lưu ý: `username` dài 3–32 ký tự theo `FR-1.1`, nên dùng `an_user`, `binh`, `chi_usr`.)*

| Cảnh | UC được minh họa | Thao tác nhanh trên GUI (`an_user`, `binh`, `chi_usr`) | Điểm cần chỉ rõ cho người xem |
| :--- | :--- | :--- | :--- |
| **Act 1**<br>Onboarding<br>*(45s)* | **UC01** Register<br>**UC02** Sign In | 1. Cửa sổ 1 (`127.0.0.1` / `8088`): Register & Sign In `an_user` / `pass1234` *(Admin `id = 1` nếu đăng ký đầu tiên, hoặc tạo `admin` trước để demo user thường)* → tạo `binh`, `chi_usr`. | • Server tạo `/home/<user>` (`0755`, `PRIVATE`), lưu mật khẩu Salted SHA-256 trong `storage/users.json`.<br>• Top-bar hiện `Connected: an_user@127.0.0.1:8088 \| Remote CWD: /home/an_user`. |
| **Act 2**<br>File & Folder Ops<br>*(90s)* | **UC04** `ls` · **UC05** `cd`/`pwd`<br>**UC06** `mkdir` · **UC07** `mv`<br>**UC08** Upload File<br>**UC10** Upload Folder | 1. Bên `an_user`, đổi `LOCAL:` → `/tmp/fsp_demo_src` + **Enter**.<br>2. Chọn thư mục **`BaoCao/`** → bấm **`Upload →`** (**UC10** — dựng manifest 2 pha + tạo quyền mọi con).<br>3. Chọn **`sample_5mb.bin`** → **`Upload →`** (**UC08**), upload thêm `secret.txt` (giữ `PRIVATE`).<br>4. Tạo thư mục `temp` (**UC06**) rồi đổi tên thành `archive` (**UC07**). | • **TRANSFER QUEUE** cập nhật `%` theo chunk 64 KB → `Completed`; ngăn Local vẫn cuộn/bấm mượt (`NFR-F1`).<br>• **COMMAND LOG** ghi chuẩn lệnh giao thức (`UPLOAD_DIR`, `UPLOAD`, `DIR_MKDIR`, `FS_RENAME`).<br>• Mọi file mới mặc định `PRIVATE` (`0644`). |
| **Act 3**<br>ACL, Search & Zero-Leak<br>*(105s)* | **UC13** Permissions<br>**UC12** Search + Download<br>**UC11** Download Folder<br>**UC09** Download File | 1. Bên `an_user`, chọn `BaoCao` → **Permissions** → chọn **`Shared`**, nhập `binh`, tick **`r`**, bấm **Add**, tick **Apply recursively** → **Save** (**UC13**).<br>2. Chuyển sang **`binh`**: bấm **Search**, gõ `baocao` (đuôi `.pdf`) → thấy `/home/an_user/BaoCao/baocao_v1.pdf` → bấm **Download Selected** (**UC12** + **UC09**). Vào `/home/an_user`, chọn `BaoCao/` → **`← Download`** về `/tmp/fsp_demo_dl` (**UC11**).<br>3. Chuyển sang **`chi_usr`**: bấm **Search**, gõ `baocao` hoặc `secret` → **0 kết quả** (`Zero-Leak`). | • Phân quyền 8 bước `can_access` + `share_list` đệ quy hoạt động thực tế.<br>• `chi_usr` tuyệt đối không thấy tên hay nội dung file `PRIVATE` / `SHARED` không thuộc quyền mình (`NFR-E2`).<br>• `sha256sum` file tải về khớp 100% file gốc (`NFR-A1`). |
| **Act 4**<br>Failover, i18n & Exit<br>*(90s)* | **NFR-D4** Failover<br>**NFR-F2** EN ↔ VI<br>**UC07** Delete<br>**UC03** Sign Out | 1. Ở Terminal 1, nhấn `Ctrl+C` dừng Primary `:8088` và chạy ngay Standby `./build/fsp_server 8089` (trỏ cùng `./storage`).<br>2. Quan sát GUI `binh`: thanh tiêu đề hiện `Reconnecting...` rồi tự nối sang `:8089`, khôi phục CWD & **Refresh** đọc nguyên dữ liệu (`RPO = 0`, `RTO ≤ 5s`).<br>3. Đổi dropdown **Language** `English` ↔ `Tiếng Việt`, xóa thư mục rỗng `archive` (**UC07**), bấm **Sign Out** (**UC03**). | • Chứng minh Heartbeat `10s`, Auto-Reconnect Mode 2 và Active-Standby Failover thật ([ADR-0001](adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md)).<br>• Song ngữ EN/VI đồng bộ 100% qua `fsp_i18n`. |

---

## PHẦN 3 — BỘ TEST EXCEPTION / MULTI-USER / SECURITY EDGE CASES (PHÒNG THỦ Q&A)

> Toàn bộ 4 thành viên **tự thực hành bảng dưới đây** để trả lời chắc chắn khi giảng viên thử các ca lỗi (`400 / 401 / 403 / 404 / 409 / 413`).

### 3.1. Kiểm thử thủ công trên GTK 3 GUI & Terminal

| UC / ADR | Tình huống Edge Case | Cách tái hiện | Kỳ vọng & Cơ chế trong mã nguồn |
| :--- | :--- | :--- | :--- |
| **UC01** | Input sai định dạng phía client | Host rỗng, Port `99999`, Username `ab` hoặc `al!ce`, Password `123` → **Register**. | Chặn tại `gui_login_validate_input_lang()`, báo lỗi rõ ngữ nghĩa, không gửi frame. |
| **UC01** (`ADR-0002`) | Trùng tên khác chữ hoa/thường | Đã có `binh` → đăng ký `Binh` hoặc `BINH`. | Server từ chối **`409 Conflict`** (`ascii_streq_ci()` trong `fsp_user.c`), chặn va chạm `/home/` trên NTFS/WSL2. |
| **UC02** | Sai mật khẩu & Lockout 5 lần | Nhập sai pass của `chi_usr` 5 lần liên tiếp. | Lần 1–4 trả `401`; từ lần 5 tạm khóa 5 phút theo `CLOCK_MONOTONIC` (`401`). |
| **UC02** (`ADR-0002`) | Vượt trần phiên đồng thời PA1 | Mở > 8 cửa sổ/CLI đăng nhập cùng 1 tài khoản (ngưỡng `FSP_MAX_SESSIONS_PER_USER = 8`). | Phiên thứ 9 trả **`409 Conflict`** kèm thông báo EN/VI riêng về giới hạn phiên; đăng xuất 1 cửa sổ thì đăng nhập lại được ngay. |
| **UC04–05** | Path Traversal (**Probe 5**) | Trong `REMOTE:`, nhập `/../../../../etc` hoặc `/home/an_user/../../etc/passwd`. | `vfs_resolve()` + `realpath()` + `O_NOFOLLOW` trả **`403 Forbidden`**, giữ nguyên CWD. |
| **UC07** | Xóa thư mục không rỗng | Chọn `BaoCao/` còn file bên trong → **Delete**. | Server trả **`409 Conflict`** (chỉ xóa tệp hoặc thư mục rỗng). |
| **UC08** | Upload trùng đích / thiếu `WRITE` | Upload lại `sample_5mb.bin` cùng tên, hoặc `binh` (chỉ có `r`) thử upload vào `BaoCao/`. | Trùng đích → **`409 Conflict`** (không ghi đè); thiếu `WRITE` → **`403 Forbidden`**. |
| **UC13** (`ADR-0002`) | Khoảng trắng username / user không tồn tại / vượt 32 ACL | Nhập `" binh "` (có khoảng trắng) → **Add**; nhập `ghost_user` → **Add**; chia sẻ cho user thứ 33. | `" binh "` tự cắt khoảng trắng thành `binh` OK; `ghost_user` → **`404`**; ACL thứ 33 → **`413 Payload Too Large`**. |
| **UC13** (`ADR-0002`) | Đệ quy không leo thang quyền | User A đổi đệ quy `PUBLIC` trên thư mục chứa tệp `PRIVATE` thuộc sở hữu User B. | Tệp của A thành `PUBLIC`, tệp của B **giữ nguyên `PRIVATE`** (kiểm tra `SHARE` từng nút con trong `fsp_perm_update()`). |
| **NFR-D4** (`ADR-0002`) | Chống chạy nhầm 2 server (Split-Brain) | Khi Primary `./build/fsp_server 8088` đang chạy, mở terminal khác chạy `./build/fsp_server 8089` trong cùng thư mục repo. | Tiến trình thứ 2 bị chặn ngay bởi `fcntl(F_SETLK)` trên `storage/.fsp_server.lock` và in cảnh báo split-brain, bảo toàn `users.json` & `permissions.json`. |

### 3.2. Kiểm chứng tự động 17/17 CTest, 6 Probes & Docs Governance (Bắt buộc trước bảo vệ)

```bash
# 1. Định dạng chuẩn (clang-format 18.1.3) & Living Docs Governance
find include src tests -type f \( -name "*.h" -o -name "*.c" \) -exec clang-format --dry-run --Werror {} +
python3 scripts/check_docs_governance.py

# 2. Release (+ GTK 3): 16/16 suite nhanh + FSP_M3_Transfer_Large (500 MB) = 17/17 PASS
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release && cmake --build build --parallel
ctest --test-dir build --output-on-failure

# 3. AddressSanitizer + UBSan (NFR-G1: 0 leak, 0 UB)
cmake -B build-asan -S . -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g"
cmake --build build-asan --parallel
ctest --test-dir build-asan --output-on-failure -E FSP_M3_Transfer_Large

# 4. ThreadSanitizer trên WSL2 (NFR-C3: bọc setarch x86_64 -R để tránh lỗi ASLR)
cmake -B build-tsan -S . -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_FLAGS="-fsanitize=thread -fno-omit-frame-pointer -g -O1"
cmake --build build-tsan --parallel
setarch x86_64 -R ctest --test-dir build-tsan --output-on-failure -E FSP_M3_Transfer_Large
```

---

## PHẦN 4 — BỘ SLIDE TIẾNG ANH & SPEAK NOTES (FINAL DEFENSE — 13/13 UCs)

> **Thời lượng khuyến nghị:** ~6–7 phút Slide + ~6 phút Live Demo = **~12–13 phút** tổng cộng.

### Slide 1 — Title Slide
* **Title:** Online File Sharing Application (Client–Server over Raw TCP Sockets)
* **Subtitle:** Final Defense — Topic 6 | Group 7
* **Team:** Trần Sỹ Nguyên (M1) · Bùi Đức Hiếu (M2) · Vũ Nhật Minh Dương (M3) · Hà Đức Dương (M4)
* **Stack:** C11 (`-Wall -Wextra -Wpedantic`) · POSIX TCP Sockets · `pthread` · GTK 3 · CMake / CTest

**Speak Note:**
> "Good morning/afternoon everyone. We are Group 7 presenting Topic 6: an **Online File Sharing Application** built from scratch in strict **C11** over raw **POSIX TCP sockets**, multi-threaded with `pthread`, and paired with a FileZilla-inspired **GTK 3** desktop client and a standalone CLI client."

---

### Slide 2 — Problem Statement & Requirements Summary (SRS v3.3)
* **7 Functional Pillars (13 / 13 Use Cases Complete):**
  * **R1 Auth & Session (`UC01`–`UC03`):** Register, Login, Logout, Salted SHA-256, brute-force lockout, 8-session PA1 cap (`409`).
  * **R2 File Ops (`UC04`–`UC07`):** `ls`, `cd`, `pwd`, `mkdir`, `rm`, `mv` in a strict virtual sandbox.
  * **R3–R4 Transfers (`UC08`–`UC11`):** 64 KB chunked single-file & 2-phase manifest folder upload/download with `CRC32` and `.part` staging.
  * **R5–R6 Search & ACL (`UC12`–`UC13`):** Permission-filtered Zero-Leak search (`≤ 100`) + 9-bit `rws` permissions, `PRIVATE/SHARED/PUBLIC`, `share_list` ACL, recursive updates.
  * **R7 Client UX:** Non-blocking 2-pane GTK 3 GUI + X11-free CLI, 100% EN (default) / VI live switch.
* **28 Formal NFRs (20 MUST + 8 SHOULD):** O(1) streaming RAM (500 MB), fail-closed security, Active-Standby failover (`RTO ≤ 5s`, `RPO = 0`), ASan/UBSan & TSan clean.

**Speak Note:**
> "All 13 Use Cases across the 7 functional pillars and 28 formal non-functional requirements are complete and verified. Every engineering trade-off centers on three guarantees: constant O(1) memory for large files, fail-closed authorization and sandbox isolation, and resilience against network drops."

---

### Slide 3 — System Architecture & Custom FSP Binary Protocol
```mermaid
flowchart LR
    m4["M4: GTK 3 GUI & CLI\nSans-IO Logic · fsp_i18n"]
    sdk["Client SDK & Net\nfsp_client_api · client_net (Mode 2)"]
    tcp(["Raw TCP Sockets\n42B Header · 88B Chunk"])
    m1["M1: Server Core\n1 Thread/Client · Dispatcher"]
    m2["M2: Auth & ACL\nSessions · can_access()"]
    m3["M3: VFS, Transfer & Search\nSandbox · 64 KB CRC32"]
    state[("Shared State & Storage\npthread_mutex_t order\nusers.json · permissions.json · .lock")]

    m4 <-->|"g_idle_add()"| sdk
    sdk <==>|"FSP Protocol"| tcp
    tcp <==>|"POSIX Socket"| m1
    m1 --> m2
    m1 --> m3
    m2 <--> state
    m3 -.->|"can_access()"| state
```
* **42-Byte `FSPHeader` (`#pragma pack(1)`):** `magic (0xAA, 1B)` · `type (1B)` · `payload_len (4B, BE)` · `event[32]` · `checksum (CRC32, 4B, BE)`. *(Session token travels in the flat JSON payload, never modifying the fixed 42B header.)*
* **88-Byte `FileChunkHeader`:** `transfer_id[64]` · `chunk_index (8B)` · `total_chunks (8B)` · `chunk_size (4B, ≤ 64 KB)` · `chunk_crc (4B)`.
* **Strict Global Lock Order:** `fsp_vfs_lock → g_perm_lock → g_user_lock` (never held across blocking socket I/O).

**Speak Note:**
> "Our custom FSP wire protocol locks a 42-byte control header starting with magic byte `0xAA` and an 88-byte binary chunk header for 64 KB streaming, solving TCP sticky packets and fragmentation via `send_exact` and `recv_exact`. On the server, every shared table is protected by `pthread_mutex_t` under one fixed lock hierarchy—`fsp_vfs_lock`, then `g_perm_lock`, then `g_user_lock`—so deadlocks cannot occur."

---

### Slide 4 — Security, Multi-User Hardening & Resilience Highlights
* **8-Step `can_access()` (SRS FR-6):** `0: missing → 1: Admin (id=1) → 2: Owner → 3: PRIVATE DENY (ignores 0666) → 4: Group bits → 5: PUBLIC READ → 6: SHARED share_list → 7: DENY (403)`.
* **Sandbox & TOCTOU Defense:** `realpath()` + `O_NOFOLLOW` + `*at()` syscalls; `fsp_vfs_normalize_virtual()` shared across VFS and `PERM_*`; recursive `PERM_SET` checks `SHARE` on every descendant (zero privilege escalation).
* **Multi-User & Session Hardening (`ADR-0002`):** Salted SHA-256 + constant-time compare, 5-attempt monotonic lockout, PA1 cap of **8 sessions/user (`409`)**, strict per-socket `ctx->token` binding, case-insensitive username uniqueness, atomic `fsp_perm_update()` + `fsync`, and 32-entry ACL cap (`413`).
* **Resilience & Split-Brain Guard (`ADR-0001` & `ADR-0002`):** 10s `PING/PONG` heartbeat, Mode 2 auto-reconnect + `--backup` Active-Standby failover (`RTO ≤ 5s`, `RPO = 0`, `secure_zero()`), and POSIX `fcntl(F_SETLK)` on `storage/.fsp_server.lock`.

**Speak Note:**
> "Beyond core features, we hardened the system against real multi-user failure modes: strict 8-step `can_access` enforcement, `O_NOFOLLOW` sandbox protection, atomic permission updates with per-descendant `SHARE` guards, per-socket token binding, a cap of 8 concurrent sessions per user, Active-Standby failover with `secure_zero` credential cleanup, and a POSIX `fcntl` lockfile that prevents accidental split-brain server launches."

---

### Slide 5 — Verification & Engineering Discipline (17 / 17 CTest + CI Gates)
* **Automated CI Gates (`.github/workflows/ci.yml`):**
  * **Format & Docs Gate:** `clang-format 18.1.3 --dry-run --Werror` + `scripts/check_docs_governance.py` (`@covers`, zero dead links, `NFR-G3` check).
  * **Release (`-std=c11 -Wall -Wextra -Wpedantic`):** **17 / 17 CTest PASS** *(incl. 500 MB O(1) RSS test & GTK 3 GUI)*.
  * **AddressSanitizer + UBSan (`NFR-G1`):** **16 / 16 fast CTest PASS** *(0 leaks, 0 UB, `CHECK_NO_FD_LEAK`, `CHECK_NO_PART_FILES`)*.
  * **ThreadSanitizer (`NFR-C3`):** **16 / 16 fast CTest PASS** *(0 data races under ≥ 5 concurrent clients)*.
* **6 Adversarial Probes Covered:** Sticky/split TCP · Token binding `401` · 8-step `can_access` + `PRIVATE 0666` · 1-bit CRC32 flip + `.part` delete · Traversal/symlink `403` · Multi-client concurrency & 500 MB O(1) RSS.

**Speak Note:**
> "Every change is gated by strict compiler warnings, pinned `clang-format`, automated documentation traceability checks, AddressSanitizer, UndefinedBehaviorSanitizer, and ThreadSanitizer. Next, we will run our live multi-user An–Bình–Chi demo including Active-Standby failover on the GTK 3 client."
