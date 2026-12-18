# CHECKPOINT HANDBOOK: LIVE DEMO SCRIPT (10/13 UCs), QA EDGE CASES & SLIDE SPEAKER NOTES

> [!IMPORTANT]
> **CHIẾN LƯỢC BUỔI DEMO & BẢO VỆ (ĐỌC KỸ TRƯỚC KHI CHẠY):**
> 1. **Trong buổi Demo chính thức:** Do giới hạn thời gian thuyết trình, **CHỈ DEMO LUỒNG HAPPY PATH** (chạy mượt từ đăng ký → thao tác thư mục → upload → phân quyền `share_list` → download → đổi ngôn ngữ EN/VI → đăng xuất) theo kịch bản ở **Phần 2**.
> 2. **Trong lúc cả nhóm tập luyện & chuẩn bị Q&A (Defense):** **BẮT BUỘC tự test và nắm chắc toàn bộ các trường hợp Exception / Error / Edge Cases** ở **Phần 3** để khi giảng viên hỏi vặn hoặc yêu cầu thử nhập sai / chặn quyền / path traversal / mất kết nối, cả 4 thành viên đều phản ứng chính xác và giải thích đúng cơ chế trong code.

---

## PHẦN 1 — CHUẨN BỊ NHÁNH GIT & MÔI TRƯỜNG WSL (DÀNH CHO CẢ 4 THÀNH VIÊN)

### 1.1. Lưu ý chọn đúng nhánh Git
* **`main` / `develop` (`fbe3ceb` — đã có trên `origin`):** Bản chuẩn đầy đủ 10/13 UC + song ngữ EN/VI (`EN` mặc định), giữ ngưỡng server `FSP_SOCKET_TIMEOUT_S = 30s`. Nếu test trên `main`, không để GUI đứng yên quá 30 giây giữa các thao tác (hoặc bấm **Refresh** trước khi thao tác tiếp).
* **`demo/checkpoint-1` (`e6aedb1` — nhánh thuyết trình):** Giống hệt `main`, chỉ tăng `fsp_server_set_recv_timeout_ms(g_server, 600000)` (10 phút) trong `src/server/server_main.c` để thoải mái trình bày slide mà không bị ngắt socket do idle 30s.
  * *(Lưu ý: `demo/checkpoint-1` hiện đang ở local; chạy `git push -u origin demo/checkpoint-1` trước nếu muốn các thành viên khác pull trực tiếp nhánh này.)*

### 1.2. Cài đặt phụ thuộc & Build trên Terminal WSL
Mở **Ubuntu / WSL Terminal**, di chuyển vào thư mục repo và chạy:

```bash
# 1. Lấy code đúng nhánh
git fetch origin
git checkout main && git pull origin main
# Hoặc nếu demo/checkpoint-1 đã push lên origin:
# git checkout demo/checkpoint-1 && git pull origin demo/checkpoint-1

# 2. Cài thư viện biên dịch & GTK 3 (chỉ cần chạy 1 lần trên mỗi máy)
sudo apt update
sudo apt install -y build-essential cmake pkg-config libgtk-3-dev

# 3. Kiểm tra hỗ trợ giao diện đồ họa trên WSL (WSLg trên Win 11 hoặc X11 trên Win 10)
echo "DISPLAY=$DISPLAY"   # Phải khác rỗng (thường là :0)

# 4. Build Release (gồm fsp_server, fsp_client_gui, fsp_client_cli và 15 CTest)
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

### 1.3. Chuẩn bị dữ liệu mẫu Local & Khởi động hệ thống

**Terminal 1 (WSL) — Tạo dữ liệu test Local & chạy Server sạch:**
```bash
mkdir -p /tmp/fsp_test_src /tmp/fsp_test_dl
printf "FSP checkpoint test file\n" > /tmp/fsp_test_src/hello.txt
printf "Secret draft\n" > /tmp/fsp_test_src/secret.txt
dd if=/dev/urandom of=/tmp/fsp_test_src/sample_5mb.bin bs=1M count=5 status=none
sha256sum /tmp/fsp_test_src/sample_5mb.bin

# Reset storage về trạng thái sạch và chạy Server
rm -rf ./storage
./build/fsp_server 8088 ./storage/server_root
```

**Terminal 2 & Terminal 3 (WSL) — Mở 2 cửa sổ GTK 3 GUI (`alice` và `bob`):**
```bash
./build/fsp_client_gui
# Mặc định 100% English. Muốn mở trực tiếp bằng tiếng Việt: ./build/fsp_client_gui --lang vi
```

---

## PHẦN 2 — KỊCH BẢN DEMO TRỰC TIẾP: HAPPY PATH ONLY (10 / 13 UCs, ~5 PHÚT)

> **Nguyên tắc trên sân khấu:** Không gõ nhầm, không thử nghiệm bừa khi đang bấm giờ. Mọi file mẫu và thư mục `/tmp/fsp_test_src`, `/tmp/fsp_test_dl` phải tạo sẵn từ **trước khi lên trình bày**.

| Cảnh | UC được minh họa | Thao tác nhanh trên GUI (Cửa sổ 1: `alice`, Cửa sổ 2: `bob`) | Điểm cần chỉ rõ cho người xem |
| :--- | :--- | :--- | :--- |
| **Act 1**<br>Onboarding<br>*(45s)* | **UC01** Register<br>**UC02** Sign In | 1. Cửa sổ 1 (`127.0.0.1` / `8088`): nhập `alice` / `alice123` → **Register** → **Sign In**.<br>2. Cửa sổ 2: nhập `bob` / `bob123` → **Register** → **Sign In**. | • Server tự tạo `/home/alice` & `/home/bob`.<br>• Top-bar hiện `Connected: alice@127.0.0.1:8088 \| Remote CWD: /home/alice`. |
| **Act 2**<br>File Ops & Upload<br>*(90s)* | **UC04** List (`ls`)<br>**UC05** `cd`/`pwd`<br>**UC06** `mkdir`<br>**UC07** Rename<br>**UC08** Upload | 1. Bên `alice`, ô **`LOCAL:`** nhập `/tmp/fsp_test_src` + **Enter**.<br>2. Bên **REMOTE**, bấm **New Folder** → tạo `docs` (**UC06**) → đúp chuột mở `/home/alice/docs` (**UC05**, **UC04**).<br>3. Chọn `sample_5mb.bin` bên Local → bấm **`Upload →`** (**UC08**).<br>4. Upload thêm `hello.txt` → chọn `hello.txt` bên Remote → bấm **Rename** đổi thành `readme.txt` (**UC07**). | • **TRANSFER QUEUE** chạy `%` theo từng chunk 64 KB → `Completed` mà ngăn Local vẫn mượt (`NFR-F1`).<br>• **COMMAND LOG** ghi chuẩn tên giao thức (`DIR_MKDIR ... 201`, `UPLOAD ... 200`, `FS_RENAME ... 200`).<br>• Quyền mặc định file mới là `rw-------`, mức `PRV`. |
| **Act 3**<br>ACL Sharing & Download<br>*(90s)* | **UC13** Permissions & `share_list`<br>**UC09** Download | 1. *(Cho thấy cách ly mặc định hoặc chia sẻ luôn)*: Bên `alice`, chọn thư mục `docs` → bấm **Permissions**.<br>2. Chọn **`Shared`**, nhập `bob`, tick **`r`**, bấm **Add**, tick **`Apply recursively to all contents inside folder`** → bấm **Save** (**UC13**).<br>3. Chuyển sang cửa sổ **`bob`**: gõ `/home/alice/docs` vào ô **`REMOTE:`** + **Enter** → thấy `sample_5mb.bin`.<br>4. Đổi ô **`LOCAL:`** của `bob` sang `/tmp/fsp_test_dl` + **Enter** → chọn `sample_5mb.bin` → bấm **`← Download`** (**UC09**). | • Chứng minh phân quyền `share_list` theo user (`bob: r--`) và đệ quy thư mục hoạt động thật.<br>• File `sample_5mb.bin` tải về máy `bob` nguyên vẹn qua CRC32 64 KB.<br>• *(Có thể mở terminal chạy nhanh `sha256sum /tmp/fsp_test_dl/sample_5mb.bin` để đối chiếu khớp 100% hash gốc).* |
| **Act 4**<br>i18n, Cleanup & Logout<br>*(45s)* | **UC07** Delete<br>**UC03** Sign Out<br>*(`NFR-F2` EN/VI)* | 1. Trên top-bar đổi dropdown **Language** `English` → `Tiếng Việt` rồi đổi lại `English`.<br>2. Bên `alice`, chọn `readme.txt` → bấm **Delete** → **Yes** (**UC07**).<br>3. Bấm **Sign Out** ở cả 2 cửa sổ (**UC03**). | • Toàn bộ UI, bảng, hàng đợi, tiêu đề chuyển đổi 100% EN ↔ VI đồng bộ.<br>• Đăng xuất thu hồi session token sạch sẽ, quay về màn hình **Sign In**. |

---

## PHẦN 3 — BỘ TEST EXCEPTION / ERROR / EDGE CASES (LUYỆN TẬP & PHÒNG THỦ Q&A)

> Các thành viên **bắt buộc tự chạy qua toàn bộ bảng dưới đây khi ôn tập** để hiểu rõ từng mã lỗi `400 / 401 / 403 / 404 / 409` và các ràng buộc bảo mật.

### 3.1. Test bằng tay trên GTK 3 GUI

| UC | Tình huống Exception / Edge Case | Thao tác tái hiện trên GUI | Kỳ vọng & Cơ chế bảo vệ |
| :--- | :--- | :--- | :--- |
| **UC01** | Input không hợp lệ phía client | Để trống Host; nhập Port `99999`; nhập Username `ab` hoặc `al!ce`; nhập Password `123` → bấm **Register**. | Chặn ngay tại `gui_login_validate_input_lang()`, hiện thông báo lỗi màu đỏ, không gửi request lên server. |
| **UC01** | Đăng ký trùng username | Nhập lại `alice` / `alice123` → bấm **Register**. | Server trả **`409 Conflict`**. |
| **UC02** | Sai mật khẩu & Khóa tài khoản (Lockout) | 1. Nhập sai pass của `bob` 1–4 lần → **Sign In**.<br>2. Nhập sai đến lần thứ **5**. *(Nếu bị khóa, dùng `charlie` cho các bước sau hoặc đợi hết khóa / reset `./storage`.)* | • Lần 1–4: **`401 Unauthorized`** (*Incorrect username or password.*).<br>• Quá 5 lần: tạm khóa tài khoản chống brute-force (`401`). |
| **UC02** | Mất kết nối / Sai Port | Nhập Port `8099` (hoặc tắt `fsp_server`) → bấm **Sign In**. | `client_net` báo không kết nối được server; không treo UI. |
| **UC04–05** | Path Traversal (**Probe 5**) | Trong ô **`REMOTE:`**, gõ `/../../../../etc` hoặc `/home/alice/../../etc/passwd` + **Enter**. | Server chuẩn hóa đường dẫn qua `realpath()` & kẹp trong `./storage/server_root`, trả **`403`** hoặc giữ ở `/`. |
| **UC05** | Chuyển tới thư mục không tồn tại | Trong ô **`REMOTE:`**, gõ `/home/alice/not_exist_99` + **Enter**. | Server trả **`404 Not Found`**, giữ nguyên `entry_remote_path` hiện tại. |
| **UC06** | Tạo thư mục trùng / sai tên | 1. Bấm **New Folder** nhập `docs` (đã tồn tại).<br>2. Nhập `../bad` hoặc tên có `/`. | • Trùng tên: **`409 Conflict`**.<br>• Tên chứa ký tự/đường dẫn xấu: **`400` / `403`**. |
| **UC07** | Xóa thư mục không rỗng / Chưa chọn mục | 1. Không chọn gì → bấm **Rename** / **Delete**.<br>2. Chọn `docs/` khi bên trong vẫn còn `sample_5mb.bin` → bấm **Delete** → **Yes**. | • Chưa chọn: popup nhắc chọn mục ở ngăn Remote.<br>• Thư mục không rỗng: server từ chối (`409` / `400`), bắt buộc xóa file con trước (chờ M3.4 cho xóa đệ quy nếu cần). |
| **UC08** | Upload trùng file & Không đủ quyền | 1. Upload lại `sample_5mb.bin` vào nơi đã có.<br>2. Để `bob` truy cập thư mục `PRIVATE` của `alice` hoặc thư mục chỉ có quyền `r--` rồi bấm **`Upload →`**. | • Trùng tên: **`409 Conflict`**.<br>• Không có quyền `WRITE`: **`403 Forbidden`**. |
| **UC09** | Sai đường dẫn Local / Tải thư mục khi chưa mở M3.4 | 1. Gõ `/tmp/khong_ton_tai` vào **`LOCAL:`** + **Enter**.<br>2. Chọn thư mục `docs/` bên Remote bấm **`← Download`**. | • Đường dẫn Local sai: báo `Local Path Error`.<br>• Tải cả thư mục (`UC11`) chưa bật server handler ở checkpoint → trả lỗi rõ ràng, không crash. |
| **UC13** | Truy cập `PRIVATE` (`403` — **Probe 3**) | Trước khi share (hoặc sau khi **Remove** `bob`), dùng `bob` vào `/home/alice/docs` hoặc tải `/home/alice/secret.txt`. | Server chặn tại `can_access()`, trả **`403 Forbidden`**. |
| **UC13** | Thiếu quyền `w` khi đọc được | Khi `bob` chỉ có quyền `r--` trên `/home/alice/docs`, thử bấm **New Folder** / **Delete** bên trong. | Đọc (`ls`, `Download`) OK (`200`), mọi thao tác ghi trả **`403 Forbidden`**. |
| **UC13** | Cấp quyền cho user không tồn tại / Thiếu `s` | 1. `alice` nhập `ghost_user` trong dialog Permissions → bấm **Add**.<br>2. `bob` (không có bit `s`) chọn `secret.txt` (`Public` `r--`) → bấm **Permissions**. | • User không tồn tại: **`404 Not Found`**.<br>• Không có bit `s` (`SHARE`): **`403 Forbidden`**. |

### 3.2. Kiểm chứng tự động 6 Probes & Memory Safety (Bắt buộc chạy trước khi bảo vệ)

Các lỗi tầng nhị phân/mạng (lật bit CRC32, rách frame TCP, token giả sau logout, rò rỉ bộ nhớ, race condition 5+ client) được kiểm chứng trực tiếp bằng 15 bài test thật trong `tests/`:

```bash
# 1. Release (15/15 PASS)
ctest --test-dir build --output-on-failure -V

# 2. AddressSanitizer + UBSan (0 memory leaks, 0 UB)
cmake -B build-asan -S . -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all -g"
cmake --build build-asan --parallel
ctest --test-dir build-asan --output-on-failure

# 3. ThreadSanitizer trên WSL2 (luôn bọc setarch x86_64 -R để tránh lỗi ASLR)
cmake -B build-tsan -S . -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=thread -g -O1"
cmake --build build-tsan --parallel
setarch x86_64 -R ctest --test-dir build-tsan --output-on-failure
```

* **Probe 1 (`FSP_Probe1_Packet`):** Tách 2 frame dính chung buffer và ghép 1 frame bị chia nhỏ thành nhiều mảnh.
* **Probe 2 (`FSP_M2_Auth_Permissions`):** Không token, token giả, token đã logout → `401`.
* **Probe 3 (`FSP_M2_Auth_Permissions`):** Toàn bộ 8 bước `can_access()`, bao gồm file quyền OS `0666` nhưng metadata `PRIVATE` vẫn trả `403`.
* **Probe 4 (`FSP_Probe4_Transfer`):** Lật 1 bit trong chunk 64 KB → bắt sai CRC32, hủy phiên và xóa sạch file tạm `.part`.
* **Probe 5 (`FSP_Probe5_VFS`):** Chặn traversal `../../../../etc/passwd`, `cd ../../..`.
* **Probe 6 (`FSP_M4_Concurrency_Probe6`, `FSP_M3_Transfer_Large`):** ≥ 5 client đồng thời & truyền file lớn bộ nhớ $O(1)$.

---

## PHẦN 4 — BỘ SLIDE TIẾNG ANH & SPEAK NOTES CHI TIẾT

> **Thời lượng khuyến nghị:** ~6–8 phút phần Slide + ~5 phút Live Demo Happy Path = **~12–13 phút** tổng cộng.

### Slide 1 — Title Slide
**Slide Content:**
* **Title:** Online File Sharing Application (Client–Server over TCP Sockets)
* **Subtitle:** Checkpoint Presentation — Topic 6 | Group 7
* **Team:** Trần Sỹ Nguyên (M1) · Bùi Đức Hiếu (M2) · Vũ Nhật Minh Dương (M3) · Hà Đức Dương (M4)
* **Stack:** C11 · POSIX TCP Sockets · `pthread` · GTK 3 · CMake / CTest

**Speak Note:**
> "Good morning/afternoon everyone. We are Group 7, and today we are presenting our Checkpoint progress for Topic 6: an **Online File Sharing Application** built entirely in **C11** over raw **POSIX TCP sockets**, multi-threaded with `pthread`, and paired with a **GTK 3** desktop client inspired by FileZilla."
>
> *(Chuyển slide:)* "Let's start with a quick overview of what we will cover today."

---

### Slide 2 — Table of Contents
**Slide Content:**
1. Project Overview & Goals
2. System Requirements Summary (Distilled SRS)
3. System Architecture & Custom FSP Protocol
4. Key Technical Highlights (Security & Reliability)
5. Current Progress — Checkpoint Scope (10 / 13 UCs)
6. Live Demo Plan
7. Quality Verification & Engineering Discipline
8. Roadmap to Final Defense

**Speak Note:**
> "Our presentation is structured into eight concise sections: first, the project goals and a distilled view of our SRS requirements; then our layered architecture, custom binary protocol, and core security design; followed by our current **10 out of 13 Use Cases** progress, a live Happy Path demo on the GTK 3 client, our sanitizer verification results, and finally our roadmap toward the final defense."

---

### Slide 3 — 1. Project Overview & Goals
**Slide Content:**
* **Objective:** Build a reliable, multi-user file sharing system over raw TCP sockets without high-level network libraries.
* **Core Features:**
  * Authenticated multi-user workspaces (`/home/<username>`)
  * Streaming 64 KB chunk transfer with `CRC32` integrity
  * 9-bit `rws` permissions + `PRIVATE / SHARED / PUBLIC` + explicit user `share_list` ACL
  * Non-blocking 2-pane GTK 3 GUI & CLI with **100% English (default) / Vietnamese** live toggle

**Speak Note:**
> "Our goal is to design and implement a FileZilla-like file sharing system completely from scratch using POSIX sockets—meaning no high-level frameworks like libcurl or Boost.Asio. The system supports isolated multi-user workspaces, memory-safe chunked transfers, granular permission sharing across users, and a responsive GTK 3 desktop interface with full English and Vietnamese synchronization."
>
> *(Chuyển slide:)* "Before jumping into the architecture, let's summarize the key requirements from our SRS."

---

### Slide 4 — 2. System Requirements Summary (Distilled SRS)
**Slide Content:**
* **6 Functional Pillars:**
  * **R1 Auth & Session:** Register, Login, Logout (`token`-based)
  * **R2 File Management:** `ls`, `cd`, `pwd`, `mkdir`, `rm`, `mv`
  * **R3 Single-File Transfer:** Chunked upload/download (`64 KB`, `CRC32`)
  * **R4 Folder Transfer:** Recursive manifest upload/download *(Final Defense)*
  * **R5 Search:** Permission-filtered keyword/extension search *(Final Defense)*
  * **R6 Access Control:** 9-bit `rws`, sharing levels, user ACL (`share_list`)
* **Critical Non-Functional Constraints:**
  * **O(1) Streaming RAM:** Fixed 64 KB buffer (`< 16 MiB` RSS delta for 500 MB files)
  * **Fail-Closed Security:** Strict `realpath()` sandbox + server-side `can_access()`
  * **Non-Blocking UI:** GTK main thread decoupled from socket `pthread` via `g_idle_add()`
  * **Sanitizer Clean:** Zero leaks/UB/races under ASan, UBSan, and TSan with ≥ 5 clients

**Speak Note:**
> "Rather than listing dozens of tables from our SRS, we distilled the specification into six functional pillars and four non-functional guarantees. On the functional side, R1 through R3 and R6 cover user management, remote file operations, chunked single-file transfer, and ACL sharing—all of which are complete today—while R4 folder transfer and R5 search are scheduled for the final defense.
>
> On the non-functional side, two rules drive every design choice: first, **constant O(1) memory** using fixed 64 KB buffers so large files never blow up RAM; and second, **fail-closed security**, meaning every path is locked inside the server sandbox and every operation is re-authorized on the server side."
>
> *(Chuyển slide:)* "Here is how those requirements map onto our 4-module architecture."

---

### Slide 5 — 3. System Architecture & Custom FSP Protocol
**Slide Content:**

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': { 'fontFamily': 'Segoe UI, Arial, sans-serif', 'fontSize': '16px', 'lineColor': '#475569' },
  'flowchart': { 'nodeSpacing': 48, 'rankSpacing': 68, 'padding': 18, 'curve': 'basis', 'htmlLabels': false }
}}%%
flowchart LR
    m4["M4: Client UI\nGTK 3 GUI · CLI"]
    sdk["Client SDK\nfsp_client_api · client_net · i18n"]
    tcp(["TCP Sockets\n42B Ctrl · 88B Chunk"])
    m1["M1: Server Core\nThread-per-Client · Dispatcher"]
    m2["M2: Auth & ACL\nSessions · can_access()"]
    m3["M3: VFS & Transfer\nSandbox · 64 KB CRC32"]
    state[("Shared Tables\npthread_mutex / rwlock\nUsers · Sessions · Perms")]

    m4 <-->|"g_idle_add()"| sdk
    sdk <==>|"FSP Protocol"| tcp
    tcp <==>|"POSIX Socket"| m1
    m1 --> m2
    m1 --> m3
    m2 <--> state
    m3 -.->|"Check Perm"| state

    classDef cli fill:#EFF6FF,stroke:#2563EB,stroke-width:2px,color:#1E3A8A;
    classDef net fill:#FFF7ED,stroke:#EA580C,stroke-width:2px,color:#7C2D12;
    classDef srv fill:#ECFDF5,stroke:#059669,stroke-width:2px,color:#064E3B;
    classDef db  fill:#F1F5F9,stroke:#475569,stroke-width:2px,color:#0F172A;

    class m4,sdk cli;
    class tcp net;
    class m1,m2,m3 srv;
    class state db;
```

* **42B `FSPHeader`:** Magic (`0x46`), Version, MsgType (`EVENT_REQ/RESP`, `FILE_CHUNK`, `ACK`, `PING/PONG`), Length, CRC32, Event (`24B`), Token.
* **88B `FileChunkHeader`:** Transfer ID, Offset, Chunk Size (`≤ 64 KB`), Chunk CRC32, Flags.

**Speak Note:**
> "This diagram shows our end-to-end architecture across four cleanly decoupled modules. On the client side, **M4** runs the GTK 3 interface on the main UI thread while all blocking TCP I/O runs on a background worker thread in `client_net`, communicating back safely via `g_idle_add()` so the window never freezes.
>
> Over the wire, we designed a fixed binary contract called **FSP**: a **42-byte control header** carrying the event name, payload length, CRC32, and session token, plus an **88-byte chunk header** for 64 KB file streaming. On the server side, **M1** uses a thread-per-client model and routes requests to **M2** for authentication and permissions, and **M3** for virtual filesystem and transfer operations, with all shared user, session, and ACL tables guarded by `pthread_mutex` and `rwlock`."
>
> *(Chuyển slide:)* "Next, let's look at the key security and reliability safeguards built into M2 and M3."

---

### Slide 6 — 4. Key Technical Highlights (Security & Reliability)
**Slide Content:**
* **Path Traversal Lock (`VFS`):** All client paths are virtual; server canonicalizes with `realpath()` and enforces prefix inside `./storage/server_root`.
* **8-Step `can_access()` Enforcement:** Server checks `owner → ADMIN → explicit share_list → sharing level → r/w/s bits` on every command—ignoring permissive OS bits like `0666`.
* **Atomic & Tamper-Proof Transfers:** Uploads stream to `.part` temp files; per-chunk `CRC32` mismatch immediately aborts, deletes `.part`, and returns an error. Validated files commit atomically via `linkat`.
* **Hardened Auth & Cleanup:** 16-byte random salt + SHA-256 passwords, brute-force lockout, and fail-closed disconnect hooks that revoke sessions and purge `.part` artifacts.

**Speak Note:**
> "Four technical safeguards protect the system against common socket and filesystem bugs.
> First, clients never touch real server paths—our VFS resolves parent paths using `realpath()` and rejects any attempt to escape `./storage/server_root`.
> Second, authorization is enforced strictly on the server through an 8-step `can_access()` pipeline, so even if an underlying disk file has `0666`, a `PRIVATE` file still returns `403 Forbidden` to other users.
> Third, uploads write to temporary `.part` files and validate `CRC32` on every 64 KB chunk; a single corrupted bit cancels the transfer and deletes the `.part` file immediately.
> Finally, passwords use per-user 16-byte salted SHA-256 with brute-force lockout, and sudden TCP disconnects trigger cleanup hooks automatically."
>
> *(Chuyển slide:)* "Now let's review what is ready today at this Checkpoint."

---

### Slide 7 — 5. Current Progress — Checkpoint Scope (10 / 13 UCs)
**Slide Content:**

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': { 'fontFamily': 'Segoe UI, Arial, sans-serif', 'fontSize': '15px', 'lineColor': '#64748B' },
  'flowchart': { 'nodeSpacing': 28, 'rankSpacing': 42, 'padding': 14, 'curve': 'basis', 'htmlLabels': false }
}}%%
flowchart TB
    actor(["User\n(GTK 3 GUI / CLI)"])

    subgraph system["FSP SYSTEM BOUNDARY (13 USE CASES)"]
        direction LR
        subgraph g1["R1 · Auth & Session"]
            direction TB
            uc01(["UC01: Register"])
            uc02(["UC02: Sign In"])
            uc03(["UC03: Sign Out"])
            uc01 ~~~ uc02 ~~~ uc03
        end
        subgraph g2["R2 · Remote File Ops"]
            direction TB
            uc04(["UC04: List Directory"])
            uc05(["UC05: Navigate (cd/pwd)"])
            uc06(["UC06: Create Folder"])
            uc07(["UC07: Rename / Delete"])
            uc04 ~~~ uc05 ~~~ uc06 ~~~ uc07
        end
        subgraph g3["R3 & R6 · Transfer & ACL"]
            direction TB
            uc08(["UC08: Upload File"])
            uc09(["UC09: Download File"])
            uc13(["UC13: Permissions & Share"])
            uc08 ~~~ uc09 ~~~ uc13
        end
        subgraph g4["R4 & R5 · Final Defense"]
            direction TB
            uc10(["UC10: Upload Folder"])
            uc11(["UC11: Download Folder"])
            uc12(["UC12: Search Files"])
            uc10 ~~~ uc11 ~~~ uc12
        end
    end

    actor --> g1
    actor --> g2
    actor --> g3
    actor -.-> g4

    classDef actorStyle fill:#EFF6FF,stroke:#2563EB,stroke-width:2px,color:#1E3A8A;
    classDef doneUC fill:#ECFDF5,stroke:#059669,stroke-width:1.8px,color:#064E3B;
    classDef nextUC fill:#FFFBEB,stroke:#D97706,stroke-width:1.8px,stroke-dasharray: 5 4,color:#92400E;

    class actor actorStyle;
    class uc01,uc02,uc03,uc04,uc05,uc06,uc07,uc08,uc09,uc13 doneUC;
    class uc10,uc11,uc12 nextUC;
```

* **Green (10 / 13 Complete):** `UC01`–`UC09` + `UC13` (`share_list` ACL, recursive permissions, bilingual EN/VI GUI & CLI).
* **Amber (3 / 13 Remaining):** `UC10`–`UC12` (Client API/CLI/GUI dialogs already built; Server handlers M3.4–M3.5 next).

**Speak Note:**
> "At this Checkpoint, we have completed and integrated **10 out of 13 Use Cases** end-to-end across server, client SDK, CLI, and GTK GUI—highlighted in green: user registration, login, logout (`UC01`–`UC03`), full remote directory management (`UC04`–`UC07`), chunked single-file upload and download (`UC08`–`UC09`), and complete permission management with user-level ACL sharing (`UC13`).
>
> The three remaining items in amber—recursive folder upload/download and permission-filtered search (`UC10`–`UC12`)—already have client-side protocol support and UI dialogs ready, and only require the M3.4 and M3.5 server handlers for the final defense."
>
> *(Chuyển slide:)* "Let's preview our live demo flow before switching to the running application."

---

### Slide 8 — 6. Live Demo Plan (Happy Path Overview)
**Slide Content:**
* **Setup:** `fsp_server` + 2 concurrent `fsp_client_gui` instances (`alice` & `bob`) in 100% English mode.
* **4-Act Happy Path (~5 min):**
  1. **Onboarding (`UC01`–`UC02`):** Register & sign in `alice` and `bob`; verify isolated `/home/<user>` directories.
  2. **File Ops & Upload (`UC04`–`UC08`):** Create `docs/`, upload 5 MB binary file (live Transfer Queue & Command Log), upload & rename text file.
  3. **ACL Sharing & Download (`UC13`, `UC09`):** `alice` grants `bob` recursive `READ` access via `Shared` ACL → `bob` navigates to `/home/alice/docs`, downloads the 5 MB file, and matches SHA-256.
  4. **Bilingual Toggle, Cleanup & Exit (`UC07`, `UC03`):** Live `English ↔ Tiếng Việt` UI switch, delete test file, clean sign out.

**Speak Note:**
> "Due to time constraints today, our live demo focuses on the **Happy Path** covering all 10 implemented Use Cases across two simultaneous GTK 3 clients, `alice` and `bob`. We will register and log in both users, create a remote folder, stream a 5 MB file with live progress tracking, grant `bob` recursive read access through the `share_list` dialog so `bob` can download the exact file and verify its SHA-256 checksum, showcase our live English–Vietnamese UI switching, and sign out cleanly.
>
> *(Ghi chú khi chuyển sang màn hình WSL/GUI:)* Meanwhile, all error paths—including `401` lockouts, `403` isolation, `409` conflicts, corrupted CRC32 chunks, and path traversal—are verified in our test suites and ready for Q&A."

---

### Slide 9 — 7. Quality Verification & Engineering Discipline
**Slide Content:**
* **15 / 15 CTest Suites PASS** across all verification gates (`main` `fbe3ceb`):
  * **Release (`-std=c11 -Wall -Wextra -Wpedantic`):** 15/15 PASS *(incl. GTK 3 GUI & CLI)*
  * **AddressSanitizer + UBSan:** 15/15 PASS *(`0` leaks, `0` undefined behavior)*
  * **ThreadSanitizer:** 15/15 PASS *(`0` data races)*
  * **Style Gate:** `clang-format 18.1.3 --dry-run --Werror` clean on all C/H files
* **6 Adversarial Probes Covered:**
  * Packet fragmentation/coalescing · Invalid/logged-out tokens · 8-step `can_access()` · Bit-flip CRC32 `.part` cleanup · Traversal lock · ≥ 5 concurrent clients.

**Speak Note:**
> "Beyond manual GUI testing, every core module on our `main` branch passes **15 out of 15 CTest suites** across three strict build gates: standard Release with `-Wall -Wextra -Wpedantic`, AddressSanitizer plus UndefinedBehaviorSanitizer with zero leaks, and ThreadSanitizer with zero data races—alongside `clang-format` enforcement across the entire codebase. These automated tests explicitly verify our six adversarial probes, such as flipping a single bit mid-transfer to ensure corrupted chunks never leave behind `.part` files."
>
> *(Chuyển slide:)* "Finally, let's look at our roadmap between this Checkpoint and the final defense."

---

### Slide 10 — 8. Roadmap to Final Defense
**Slide Content:**
* **1. Complete Remaining SRS Features (3 / 13 UCs):**
  * **M3.4 (`UC10`–`UC11`):** Manifest-based server handlers for folder upload & download (with skipped-item counts for restricted files).
  * **M3.5 (`UC12`):** `fsp_search.c` server handler filtered by `can_access()`.
* **2. Connection Resilience & UX Polish (Post-Checkpoint Backlog):**
  * **Keepalive + Auto-Reconnect:** 10s client `PING/PONG` heartbeat to prevent 30s idle timeouts + Exponential Backoff & Jitter reconnect state machine with transparent re-auth.
  * **Fail-Closed UI & Local Pane Ops:** Auto return to Sign In on dead sockets (`status < 0`), plus local `New Folder / Rename / Delete` actions in the GTK Local pane.
* **3. Final E2E Defense:** Full multi-user An–Bình–Chi scenario (SRS §3.4) across GUI & CLI under all CI gates.

**Speak Note:**
> "Looking ahead to our final defense, our roadmap has three clear milestones. First, implementing the M3.4 folder-transfer and M3.5 search handlers on the server to reach 13 out of 13 Use Cases. Second, upgrading client connection resilience—adding a 10-second `PING/PONG` heartbeat to prevent 30-second server idle timeouts, background auto-reconnect with exponential backoff, fail-closed redirect on dead sockets, and local folder management buttons in the Local pane for full FileZilla parity. Third, running our end-to-end multi-user An–Bình–Chi validation across both CLI and GTK GUI.
>
> Thank you for listening—now we will switch to the live terminal and GTK 3 client for our demo, and we welcome any questions afterward."
