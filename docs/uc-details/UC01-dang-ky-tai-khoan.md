### [UC01] Đăng ký tài khoản (Account Registration)

> **Trạng thái:** `v1.5 As-Built — 28 NFR` (đồng bộ theo `src/` + [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md))  
> **Phân hệ trực thuộc:** `M2 — Quản lý người dùng, Phiên & Phân quyền (Auth & Permissions)`  
> **Yêu cầu gốc:** `R1 (User Management: Account registration and login)` · **Ưu tiên:** `MUST`  
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (UC01, FR-1.1–FR-1.3, FR-6.2, FR-7.1), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC01`: **Đăng ký tài khoản** |
| **Sự kiện FSP** | `AUTH_REGISTER` (`FSP_EV_AUTH_REGISTER`) |
| **Mức ưu tiên** | `MUST` |
| **Module / File C thực tế** | `fsp_auth_handler.c` (`handle_auth_register`), `fsp_user.c` (`fsp_user_register`, `fsp_user_remove`), `fsp_vfs.c` (`fsp_vfs_prepare_home`), `fsp_sha256.c`, `fsp_perm.c` (`fsp_perm_register`), `gui_login.c`, `gui_login_logic.c` |
| **Tác nhân chính** | Khách (`Guest`) |

##### 1.1. Mục đích Thực chất
- **Tự phục vụ tạo tài khoản (Khác FileZilla):** Cho phép người dùng mới trong mạng LAN tự đăng ký tài khoản trên server mà không cần Quản trị viên tạo thủ công.
- **Cô lập không gian lưu trữ & bảo mật mật khẩu:** Cấp phát ngay không gian cá nhân `/home/<username>` ở mức `PRIVATE` và lưu mật khẩu dưới dạng băm SHA-256 kèm salt ngẫu nhiên.

##### 1.2. Tính năng Cốt lõi
- Kiểm tra hợp lệ `username` (3–32 ký tự `[A-Za-z0-9_]`), `password` (6–128 **byte**, không phải ký tự: một chữ có dấu UTF-8 chiếm 2–3 byte) và `full_name` tùy chọn (tối đa 100 byte).
- Chống trùng `username` (so khớp không phân biệt chữ hoa/thường ASCII để chống va chạm `/home/<username>` trên NTFS/WSL2 — [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md)) với mã lỗi `409 Conflict` (`FSP_STATUS_CONFLICT`). Khi đăng nhập vẫn phải gõ đúng hoa/thường.
- Mọi tài khoản đăng ký mới đều bình đẳng (`user_id >= 1`, không có vai trò Admin đặc quyền) và có nhóm riêng mặc định `group_id = user_id`.
- Tự động tạo thư mục `/home/<username>` và bản ghi quyền mặc định (`owner` = user mới, `perm = 0755`, `level = PRIVATE`) trong `storage/permissions.json`.

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền
- **Upstream:** Kết nối TCP thành công tới server (cổng mặc định `8088`).
- **Downstream:** Tạo điều kiện tiên quyết cho `UC02` (Đăng nhập), `UC04`–`UC06` (duyệt/tạo thư mục trong `/home/<username>`) và `UC13` (chia sẻ tài nguyên).
- **Concurrency:** Nhiều khách hàng đăng ký cùng lúc cùng một `username` được tuần tự hóa bằng `pthread_mutex_t` bảo vệ bảng user và `storage/users.json`.

---

#### 2. Tác nhân & Ma trận Quyền

**Tác nhân:**
- **Primary Actor:** `Guest` (Khách — người mở client nhưng chưa đăng nhập).

| Hành động | Đối tượng | Ai được phép | Điều kiện | Ràng buộc cấm |
| :--- | :--- | :--- | :--- | :--- |
| `AUTH_REGISTER` | Tài khoản mới & `/home/<username>` | `Guest` (chưa cần token) | Kết nối TCP hợp lệ | Cấm trùng `username`; cấm ghi đè tài khoản đã tồn tại; cấm lưu mật khẩu plaintext |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt
- **Preconditions:**
  - Client đã thiết lập kết nối TCP tới server (mặc định port `8088`).
  - Client đang hiển thị màn hình Đăng nhập/Đăng ký (SRS §6.1).
- **Trigger:** Khách nhập `Server`, `Port`, `Username`, `Password` và bấm nút **Đăng ký**.

---

#### 4. Điều kiện Hậu nghiệm
- **Success Guarantees:**
  - Bản ghi người dùng `{id, username, salt, password_hash, full_name, group_id, created_at}` được lưu bền vững vào `storage/users.json` (mặc định `group_id = id`), ghi nguyên tử: `users.json.tmp` → `fsync` → `rename`.
  - Thư mục thật `./storage/server_root/home/<username>` tồn tại trên đĩa.
  - Bản ghi quyền của `/home/<username>` (`owner` = user mới, `perm = 0755`, `level = PRIVATE`) được lưu trong `storage/permissions.json`.
- **Failure Guarantees (Fail-Closed):**
  - Sai định dạng, trùng tên hoặc lỗi ghi `users.json`: không có bản ghi user nào được giữ lại.
  - `fsp_vfs_prepare_home()` thất bại: server gọi `fsp_user_remove()` để gỡ bản ghi user. Thư mục `/home/<username>` nếu đã kịp tạo trên đĩa thì **không** bị xóa; lần đăng ký sau với cùng tên vẫn thành công và dùng lại thư mục này.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

```mermaid
stateDiagram-v2
    [*] --> VALIDATING: Nhận AUTH_REGISTER
    VALIDATING --> REJECTED_400: Sai định dạng username/password
    VALIDATING --> CHECKING_DUP: Định dạng hợp lệ (Lock g_user_lock)
    CHECKING_DUP --> REJECTED_409: Trùng username
    CHECKING_DUP --> SAVING_USER: Username chưa tồn tại
    SAVING_USER --> ERROR_500: Lỗi ghi users.json (gỡ user khỏi RAM)
    SAVING_USER --> CREATING_HOME: Đã lưu users.json
    CREATING_HOME --> REGISTERED_201: Tạo thư mục + bản ghi quyền
    CREATING_HOME --> ROLLBACK_USER: fsp_vfs_prepare_home lỗi (gọi fsp_user_remove)
```

| Thực thể | Trạng thái đầu | Hành động | Trạng thái đích | Ràng buộc Đồng thời |
| :--- | :--- | :--- | :--- | :--- |
| Tài khoản | Chưa tồn tại | `fsp_user_register` | Đã lưu (`users.json`) | Khóa `g_user_lock` khi kiểm tra trùng & ghi file |
| `/home/<username>` | Chưa tồn tại | `fsp_vfs_prepare_home` (`mkdirat` + `fsp_perm_register`) | `PRIVATE` (`0755`) | Khóa `vfs_lock` → `g_perm_lock` → `g_user_lock` |

---

#### 6. Luồng Sự kiện Chính (Happy Path)
- **Bước 1 (Client UI):** Khách nhập thông tin trên màn hình Đăng nhập/Đăng ký và bấm **Đăng ký**.
- **Bước 2 (Client Net):** Nút bấm bị vô hiệu hóa tạm thời; luồng mạng (`pthread`) đóng gói frame FSP 42 byte (`type = FSP_MSG_EVENT_REQ`, `event = "AUTH_REGISTER"`, `checksum = CRC32(payload)`) với payload JSON `{username, password}` và gửi qua `send_exact()`.
- **Bước 3 (Server Dispatcher):** Server nhận đủ 42 byte header + `payload_len` byte qua `recv_exact()`, kiểm tra CRC32 frame và điều phối tới handler `AUTH_REGISTER`.
- **Bước 4 (Server Auth - M2):**
  - `handle_auth_register` đọc JSON, rồi `fsp_user_register` kiểm tra `username` (3–32 ký tự `[A-Za-z0-9_]`), `password` (6–128 byte) và `full_name` (≤ 100 byte).
  - Khóa `g_user_lock`, kiểm tra `username` chưa tồn tại (không phân biệt hoa/thường ASCII).
  - Sinh `salt` ngẫu nhiên và tính `password_hash = SHA-256(salt_hex + password)`.
  - Gán `user_id` tuần tự (`>= 1`, mọi tài khoản bình đẳng), `group_id = user_id`, lưu vào `storage/users.json`.
- **Bước 5 (Server VFS & Perm):** `fsp_vfs_prepare_home` tạo `./storage/server_root/home/<username>`, ghi bản ghi quyền (`owner_id`, `group_id`, `perm_bits = 0755`, `sharing_level = FSP_LEVEL_PRIVATE`) vào `storage/permissions.json`.
- **Bước 6 (Server Response):** Trả frame `FSP_MSG_EVENT_RESP` với `{"status":201,"user_id":N}`.
- **Bước 7 (Client UI):** Qua `g_idle_add()`, luồng GTK hiển thị thông báo đăng ký thành công và cho phép người dùng đăng nhập (`UC02`).

```mermaid
sequenceDiagram
    actor Guest as Khách
    participant UI as GTK UI (gui_login)
    participant NET as Client Net (pthread)
    participant SRV as Server (Dispatcher)
    participant M2 as Auth & Perm (M2)
    participant FS as Disk (users/perm/root)

    Guest->>UI: Nhập username, password & bấm Đăng ký
    UI->>NET: Đẩy lệnh AUTH_REGISTER (khóa nút bấm)
    NET->>SRV: Frame 42B [AUTH_REGISTER] {username, password}
    SRV->>M2: fsp_user_register() [Lock g_user_lock]
    alt Sai định dạng (username/password)
        M2-->>SRV: 400 Bad Request
        SRV-->>NET: ERROR_RESP 400
    else Trùng username
        M2-->>SRV: 409 Conflict
        SRV-->>NET: ERROR_RESP 409
    else Hợp lệ
        M2->>M2: Sinh salt 16B + SHA-256(salt + password)
        M2->>FS: Ghi atomic users.json (.tmp -> fsync -> rename)
        SRV->>FS: fsp_vfs_prepare_home() tạo /home/username + permissions.json (0755, PRIVATE)
        alt Tạo home thất bại
            SRV->>M2: fsp_user_remove(user_id)
            SRV-->>NET: ERROR_RESP 500 / 403
        else Thành công
            SRV-->>NET: EVENT_RESP 201 {user_id}
        end
    end
    NET-->>UI: g_idle_add() mở lại nút & hiện kết quả
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)
- **`AF-UC01-01` (Đăng ký tài khoản đầu tiên):**
  - *Điều kiện:* Hệ thống chưa có tài khoản nào trong `storage/users.json`.
  - *Xử lý:* Server cấp `user_id = 1` (tài khoản thường bình đẳng như mọi tài khoản khác; thư mục khung `/`, `/home`, `/groups` thuộc chủ sở hữu hệ thống `owner_id = 0`).

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)
- **`EF-UC01-01` (Trùng `username` — Conflict 409):**
  - *Kịch bản:* Khách đăng ký `username` đã có trên hệ thống (hoặc 2 client đăng ký trùng tên cùng lúc).
  - *Xử lý:* Server trả `FSP_MSG_ERROR_RESP` với `status = 409` (`FSP_STATUS_CONFLICT`). Client hiển thị thông báo lỗi dễ hiểu (`NFR-F2`).
  - *Biến thể hoa/thường:* đã có `Alice` thì `alice`, `ALICE`, `AlIcE` đều nhận `409`.
- **`EF-UC01-02` (Dữ liệu đầu vào không hợp lệ — Bad Request 400):**
  - *Kịch bản:* `username` chứa ký tự đặc biệt (`../`, khoảng trắng) hoặc ngắn hơn 3 / dài hơn 32 ký tự; `password` ngắn hơn 6 hoặc dài hơn 128 byte; `full_name` dài hơn 100 byte; JSON dị dạng hoặc thiếu trường.
  - *Xử lý:* Server từ chối với `status = 400` (`FSP_STATUS_BAD_REQUEST`), không tạo thư mục hay user.
- **`EF-UC01-03` (Lỗi hệ thống khi tạo thư mục/ghi file — 500):**
  - *Kịch bản:* Lỗi cấp phát bộ nhớ, lỗi ghi `users.json`, hoặc không tạo được `/home/<username>` (ví dụ đã có một file thường trùng tên).
  - *Xử lý:* Lỗi ghi `users.json` → gỡ user khỏi RAM, trả `500`. Lỗi `fsp_vfs_prepare_home` → `fsp_user_remove()` rồi trả mã lỗi của hàm này: thường là `500`, hoặc `403` nếu `/home/<username>` đã có bản ghi quyền thuộc user khác.
  - *Giới hạn đã biết:* thư mục home đã tạo trên đĩa không được dọn; `fsync` chỉ áp dụng cho file, không áp dụng cho thư mục cha sau `rename`.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC01-01` | `username` phải dài 3–32 ký tự thuộc `[A-Za-z0-9_]`; `password` dài 6–128 byte; `full_name` tối đa 100 byte; trùng tên xét không phân biệt hoa/thường ASCII (FR-1.1). | **Hardcoded** |
| `BR-UC01-02` | Mật khẩu bắt buộc băm bằng SHA-256 kèm salt ngẫu nhiên, tuyệt đối không lưu plaintext (FR-1.3). | **Hardcoded** |
| `BR-UC01-03` | Mọi tài khoản đều bình đẳng (`user_id >= 1`, không có vai trò Admin); mỗi user mặc định có nhóm riêng `group_id = user_id`. | **Hardcoded** |
| `BR-UC01-04` | Đường truyền LAN không mã hóa TLS trong phạm vi đồ án (SRS §5 Giới hạn đã biết). | **Scope Boundary** |

##### 9.2. Ràng buộc Phi chức năng áp dụng (NFR Integration)
| Mã NFR | Mức | Hiện thực & Mục tiêu cụ thể trong UC01 | Cách kiểm chứng |
|:---|:-:|:---|:---|
| `NFR-A4`, `NFR-C2` | 🟢 MUST | Frame `AUTH_REGISTER` chuẩn 42B (`send_exact`/`recv_exact`); kiểm tra trùng `username` và ghi bảng user/quyền đồng bộ dưới `pthread_mutex_t`. | `test_nfr_g5_race_duplicate_register` (`test_concurrency.c`) |
| `NFR-D2`, `NFR-E3` | 🟢 MUST | Bỏ qua `SIGPIPE`, bật `SO_REUSEADDR`; mật khẩu băm `SHA-256(16B salt + pass)`, không lưu plaintext. | Kiểm tra `users.json` chỉ có `salt` & `password_hash`; `test_users` |
| `NFR-F2`, `NFR-F3` | 🟢 MUST | Lỗi `400`/`409` hiển thị rõ nghĩa (EN mặc định / VI tùy chọn); nút `[Đăng ký]` bị khóa khi đang chờ phản hồi để tránh double-submit. | `test_login_error_formatting`, `test_login_state_machine_and_double_submit` |
| `NFR-G1`–`G3`, `NFR-H1` | 🟢 MUST | C11 POSIX thuần (`-Wall -Wextra -Wpedantic`), `clang-format`, test headless sạch dưới ASan + UBSan trên Linux/WSL2. | `ctest` build `Debug` (ASan + UBSan) trên CI |
| `NFR-A5`, `NFR-C3`, `NFR-E4`, `NFR-H2` | 🟡 SHOULD | Ghi `users.json` & `permissions.json` nguyên tử qua `.tmp` + `fsync` + `rename()`; test đăng ký đa luồng sạch dưới TSan; chặn `\u0000` trong JSON; hỗ trợ đăng ký qua CLI test. | `test_perm_and_user_persistence_rollback`, `test_nfr_g6_json_control_and_escape_fuzz`, `test_tier3_cli_loopback_auth_and_perm` |

---

#### 10. Đặc tả Dữ liệu & Wire Schema
- **FSP Header (42 byte):** `magic = 0xAA`, `type = FSP_MSG_EVENT_REQ (0x01)`, `event = "AUTH_REGISTER"`.
- **Request Payload (JSON):**
  ```json
  { "username": "an", "password": "secret_password", "full_name": "Nguyen Van An" }
  ```
  `full_name` là tùy chọn.
- **Response Payload (JSON):**
  ```json
  { "status": 201, "user_id": 2 }
  ```
  Mã lỗi: `400` (JSON hoặc dữ liệu không hợp lệ), `409` (trùng tên), `500` (lỗi hệ thống), `403` (home thuộc user khác).
- **Lưu trữ (`storage/users.json`, mỗi dòng một JSON):** `{"id", "username", "salt", "password_hash", "full_name", "group_id", "created_at"}`.

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI
- **GTK (`gui_login.c`, `gui_login_logic.c`):** Khung nhập `Server`, `Port`, `Username`, `Password` (ẩn ký tự), ô chọn ngôn ngữ và hai nút Đăng nhập / Đăng ký. GUI và CLI không có ô nhập `full_name`.
- **Đa ngôn ngữ:** chuỗi hiển thị lấy từ `fsp_i18n` (`fsp_i18n_tr`), mặc định tiếng Anh (`FSP_LANG_EN`), đổi sang tiếng Việt (`FSP_LANG_VI`) ngay trên màn hình.
- **Chống bấm đúp:** khi đang chờ, `busy = true` làm mờ toàn bộ ô nhập và nút; kết quả chỉ được nhận nếu `req_id` khớp `pending_req_id`.
- **CLI:** `register <username> <password>`; đổi ngôn ngữ bằng `lang en|vi` hoặc tham số `--lang`.

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp
- **Lưu trữ:** Cập nhật `storage/users.json`, `storage/permissions.json` và tạo thư mục `./storage/server_root/home/<username>`.
- **Tích hợp:** Toàn bộ thao tác `permissions.json` đi qua module `fsp_perm.c` (M2); thư mục home do `fsp_vfs_prepare_home` (M3) tạo.

```mermaid
erDiagram
    USER_RECORD ||--|| HOME_DIR : "owns (/home/username)"
    HOME_DIR ||--|| PERM_RECORD : "tracked in permissions.json"
    USER_RECORD {
        uint32 id "id >= 1 (User), 0 = system"
        string username "3..32 ky tu [A-Za-z0-9_]"
        string salt "16 bytes random = 32 hex"
        string password_hash "SHA-256(salt + pass)"
        string full_name "Tuy chon, <= 100 byte"
        uint32 group_id "Mac dinh = user.id"
        int64 created_at "Unix time"
    }
    HOME_DIR {
        string vpath "/home/<username>"
        string realpath "./storage/server_root/home/<username>"
    }
    PERM_RECORD {
        string path "/home/<username>"
        uint32 owner_id "user.id"
        uint16 perm_bits "0755"
        int sharing_level "0 = PRIVATE"
    }
```

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)
- **`AC-UC01-01`:** Given `username` hợp lệ chưa tồn tại; When gửi `AUTH_REGISTER`; Then nhận `201` kèm `user_id`, thư mục `./storage/server_root/home/<username>` được tạo với `perm = 0755`, `level = PRIVATE`, và `storage/users.json` chỉ chứa `salt` + `password_hash` SHA-256, không có mật khẩu gốc.
- **`AC-UC01-02`:** Given `username` đã tồn tại; When gửi `AUTH_REGISTER` cùng `username` đó (kể cả khác hoa/thường); Then server trả `409 Conflict`.
- **`AC-UC01-03`:** Given `username` chứa `../` hoặc `password` < 6 byte hoặc > 128 byte; When gửi `AUTH_REGISTER`; Then server trả `400 Bad Request`.
- **`AC-UC01-04`:** Given không tạo được `/home/<username>`; When gửi `AUTH_REGISTER`; Then server trả lỗi và `username` không còn trong `storage/users.json`.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)
- **`PROBE-UC01-01` (Duplicate & Race):** Gửi 2 yêu cầu `AUTH_REGISTER` cùng `username` đồng thời từ 2 thread → đúng 1 yêu cầu thành công (`201`), yêu cầu còn lại nhận `409` (SRS §9). Bằng chứng: `test_nfr_g5_race_duplicate_register`.
- **`PROBE-UC01-02` (Path Injection in Username):** Gửi `username = "../../etc"` → bị từ chối `400` ngay tại kiểm tra `[A-Za-z0-9_]`, không tạo thư mục ngoài sandbox.
- **`PROBE-UC01-03` (Memory Cleanliness):** Chạy test đăng ký dưới ASan + UBSan (`-fsanitize=address,undefined`) → không rò rỉ bộ nhớ (Probe 6).
- **`PROBE-UC01-04` (Case Collision):** Đã có `Alice`, đăng ký `alice` / `ALICE` / `AlIcE` → `409`. Bằng chứng: `test_case_insensitive_username_and_perm_virtual_paths`.
- **`PROBE-UC01-05` (Home Failure Rollback):** Đặt file thường chắn tại `home/doomed_user` → đăng ký lỗi và bản ghi user bị gỡ. Bằng chứng: `test_register_rollback_on_home_failure`.
- **`PROBE-UC01-06` (Password Boundary):** Biên 128 byte của mật khẩu. Bằng chứng: `test_password_128_and_monotonic_lockout_eviction`, `test_tier3_password_128_with_json_escapes`.
