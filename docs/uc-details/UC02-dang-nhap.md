### [UC02] Đăng nhập (User Login)

> **Trạng thái:** `v1.5 As-Built — 28 NFR` (đồng bộ theo `src/` + [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md))  
> **Phân hệ trực thuộc:** `M2 — Quản lý người dùng, Phiên & Phân quyền (Auth & Permissions)`  
> **Yêu cầu gốc:** `R1 (User Management: Account registration and login)` · **Ưu tiên:** `MUST`  
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (UC02 §3.3, FR-1.4, FR-1.6, FR-1.7, FR-7.1), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC02`: **Đăng nhập** |
| **Sự kiện FSP** | `AUTH_LOGIN` (`FSP_EV_AUTH_LOGIN`) |
| **Mức ưu tiên** | `MUST` |
| **Module / File C thực tế** | `fsp_auth_handler.c` (`handle_auth_login`), `fsp_user.c` (`fsp_user_verify_login`, `fsp_user_is_locked_out`), `fsp_session.c` (`fsp_session_create`), `gui_login.c`, `gui_login_logic.c` |
| **Tác nhân chính** | Khách (`Guest`) |

##### 1.1. Mục đích Thực chất
- Xác thực danh tính người dùng trước khi cấp quyền truy cập tài nguyên file trên server.
- Gắn kết nối TCP với một phiên làm việc có `session token` duy nhất và khởi tạo thư mục làm việc hiện tại (`cwd`) tại `/home/<username>`.

##### 1.2. Tính năng Cốt lõi
- So khớp mật khẩu bằng cách băm `SHA-256(salt + password)` với giá trị lưu trong `storage/users.json`.
- Cấp phát `session token` dạng **UUID v4 (36 ký tự)** và lưu vào bảng phiên (bảo vệ bằng `pthread_mutex_t`), giới hạn PA1 tối đa `FSP_MAX_SESSIONS_PER_USER = 8` phiên đồng thời/user (vượt trần trả `409 Conflict`, phiên hết hạn được thu hồi trước khi đếm, cùng socket đăng nhập lại chính user được tự thay slot — [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md)).
- Đặt thư mục hiện tại của phiên = `/home/<username>`.
- *(COULD — đã có)* Token hết hạn sau 30 phút không hoạt động (FR-1.6); khóa tài khoản 5 phút sau 5 lần sai mật khẩu liên tiếp (FR-1.7). Cả hai đo bằng `CLOCK_MONOTONIC` nên không bị ảnh hưởng khi đổi giờ hệ thống.

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền
- **Upstream:** Yêu cầu người dùng đã đăng ký (`UC01`).
- **Downstream:** Cung cấp `token` bắt buộc cho tất cả các Use Case từ `UC03` đến `UC13`.

```mermaid
flowchart LR
    UC01["UC01 Đăng ký"] -->|"Tạo tài khoản & /home/user"| UC02["UC02 Đăng nhập (Cấp token + cwd)"]
    UC02 -->|"token hợp lệ"| UC03["UC03 Đăng xuất (Hủy token)"]
    UC02 -->|"token + cwd"| R2["UC04–UC07 Duyệt & Quản lý thư mục"]
    UC02 -->|"token"| R34["UC08–UC11 Upload / Download"]
    UC02 -->|"token"| UC12["UC12 Tìm kiếm"]
    UC02 -->|"token"| UC13["UC13 Phân quyền"]
```

---

#### 2. Tác nhân & Ma trận Quyền

**Tác nhân:**
- **Primary Actor:** `Guest` (Khách chưa đăng nhập).

| Hành động | Đối tượng | Ai được phép | Điều kiện | Ràng buộc cấm |
| :--- | :--- | :--- | :--- | :--- |
| `AUTH_LOGIN` | Phiên làm việc (`session`) | `Guest` có tài khoản hợp lệ | Sai thông tin → `401`; đủ 8 phiên → `409` | Không cấp token khi sai mật khẩu; không cho phép bypass xác thực |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt
- **Preconditions:**
  - Client đã kết nối TCP tới server (port `8088`).
  - Tài khoản đã được tạo trước đó (`UC01`).
- **Trigger:** Người dùng nhập `Username`, `Password` trên màn hình Đăng nhập và bấm **Đăng nhập**.

---

#### 4. Điều kiện Hậu nghiệm
- **Success Guarantees:**
  - Kết nối/phiên gắn với một người dùng xác định; `session token` được lưu trong bảng phiên trên server và bộ nhớ client.
  - Thư mục hiện tại của phiên = `/home/<username>`.
  - Client chuyển từ màn hình Đăng nhập sang Màn hình chính (SRS §6.2).
- **Failure Guarantees:**
  - Không có `token` nào được tạo. Nếu socket đang có phiên hợp lệ mà đổi sang tài khoản đã đủ 8 phiên (`409`) thì phiên cũ vẫn giữ nguyên. Client giữ nguyên ở màn hình Đăng nhập và hiển thị thông báo lỗi.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

```mermaid
stateDiagram-v2
    [*] --> AUTHENTICATING: Nhận AUTH_LOGIN
    AUTHENTICATING --> REJECTED_400: JSON hỏng, thiếu trường, mật khẩu trên 128 byte
    AUTHENTICATING --> LOCKED_401: Đang bị khóa 5 phút (FR-1.7)
    AUTHENTICATING --> REJECTED_401: Sai username/password
    AUTHENTICATING --> CHECKING_CAP: Khớp SHA-256(salt + password)
    CHECKING_CAP --> REJECTED_409: Đủ 8 phiên và không phải phiên của chính socket
    CHECKING_CAP --> AUTHENTICATED: Còn slot hoặc tự thay slot của mình
    AUTHENTICATED --> [*]: Tạo token, đặt cwd = /home/username
```

| Thực thể | Trạng thái đầu | Hành động | Trạng thái đích | Ràng buộc Đồng thời |
| :--- | :--- | :--- | :--- | :--- |
| Phiên (`Session`) | Chưa có | `fsp_session_create` | Hoạt động (`token` hợp lệ) | Khóa `g_session_lock` khi thu hồi phiên hết hạn, đếm trần và thêm vào bảng phiên |
| Bộ đếm sai (`g_failures`) | Trống | Đăng nhập sai | Đếm 1–4, lần 5 thì khóa 5 phút | Khóa `g_user_lock`; bảng tối đa 1000 mục, mục hết hạn tự bị dọn |

---

#### 6. Luồng Sự kiện Chính (Happy Path)
- **Bước 1 (Client UI):** Khách nhập `Server`, `Port`, `Username`, `Password` và bấm **Đăng nhập**.
- **Bước 2 (Client Net):** Vô hiệu hóa nút bấm; gửi frame `FSP_MSG_EVENT_REQ` sự kiện `AUTH_LOGIN` với JSON `{username, password}`.
- **Bước 3 (Server Auth - M2):** Server tìm `username` trong danh sách user, tính `SHA-256(salt + password)` và so khớp thời gian hằng với `password_hash` đã lưu (`fsp_user_verify_login`). Đăng nhập đúng sẽ xóa bộ đếm sai.
- **Bước 4 (Server Session):** `fsp_vfs_prepare_home` bảo đảm thư mục home tồn tại; `fsp_session_create` thu hồi phiên hết hạn, kiểm tra trần 8 phiên và tạo token UUID v4; `fsp_session_set_cwd` đặt `cwd = "/home/<username>"`. Nếu socket đang có phiên cũ, upload dở bị hủy và phiên cũ bị xóa sau khi phiên mới tạo xong.
- **Bước 5 (Server Response):** Trả `FSP_MSG_EVENT_RESP` mã `200 OK` kèm `token` và `home`.
- **Bước 6 (Client UI):** Lưu `token`, chuyển sang Màn hình chính (2 ngăn Local / Remote) qua `g_idle_add()` và tự động gọi `DIR_LIST` (`UC04`) cho `/home/<username>`.

```mermaid
sequenceDiagram
    actor Guest as Khách
    participant UI as GTK UI (gui_login)
    participant NET as Client Net (pthread)
    participant SRV as Server (Dispatcher)
    participant M2 as Auth & Session (M2)

    Guest->>UI: Nhập username, password & bấm Đăng nhập
    UI->>NET: Đẩy lệnh AUTH_LOGIN
    NET->>SRV: Frame 42B [AUTH_LOGIN] {username, password}
    SRV->>M2: fsp_user_verify_login()
    alt JSON hỏng / thiếu trường
        SRV-->>NET: ERROR_RESP 400
    else Sai username/password hoặc đang bị khóa
        M2-->>SRV: 401 Unauthorized
        SRV-->>NET: ERROR_RESP 401
        NET-->>UI: g_idle_add() hiện lỗi & giữ nguyên màn hình Login
    else Đúng mật khẩu nhưng đủ 8 phiên
        M2-->>SRV: FSP_SESSION_ERR_LIMIT
        SRV-->>NET: ERROR_RESP 409
    else Mật khẩu khớp (constant-time compare)
        M2->>M2: fsp_session_create() -> token UUID v4, cwd=/home/username
        M2-->>SRV: token
        SRV-->>NET: EVENT_RESP 200 {token, home}
        NET-->>UI: g_idle_add() lưu token, mở Màn hình chính & gọi UC04
    end
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)
- **`AF-UC02-01` (Đăng nhập bằng CLI test client):**
  - Thực hiện lệnh `login <username> <password>` trong `cli_main.c` → gửi `AUTH_LOGIN` và lưu `token` cho các lệnh `ls`, `cd`, `put`, `get`, `find`, `chmod` tiếp theo.
- **`AF-UC02-02` (Đăng nhập lại trên cùng socket khi đủ 8 phiên):**
  - Cùng tài khoản: server hủy upload dở, xóa phiên cũ của chính socket rồi cấp token mới → `200`; tổng số phiên không đổi.
  - Khác tài khoản và tài khoản đích đã đủ phiên: trả `409`, phiên đang có của socket được giữ nguyên.

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)
- **`EF-UC02-01` (Sai `username` hoặc `password` — 401):**
  - *Xử lý:* Server trả `401` (`FSP_STATUS_UNAUTHORIZED`). Client hiển thị thông báo lỗi theo ngôn ngữ đang chọn (SRS §6.1, `NFR-F2`) và ở lại màn hình đăng nhập.
- **`EF-UC02-02` (Gửi yêu cầu nghiệp vụ không token / token giả — 401):**
  - *Xử lý:* Mọi yêu cầu (trừ `AUTH_REGISTER`, `AUTH_LOGIN`) thiếu `token` hoặc `token` không có trong bảng phiên đều bị từ chối với mã `401`. Khi socket đã gắn token (`ctx->token`), gửi token của socket khác cũng nhận `401`.
  - *Giới hạn đã biết:* ràng buộc chỉ có hiệu lực khi socket đã gắn token. Socket mới chưa đăng nhập có thể dùng một token còn hiệu lực bất kỳ và sẽ được gắn với token đó.
- **`EF-UC02-03` (Khóa tạm tài khoản sau 5 lần sai — 401, FR-1.7):**
  - *Xử lý:* Lần sai thứ 5 khóa tài khoản 5 phút (`FSP_LOCKOUT_SECONDS`). Trong lúc khóa, mật khẩu đúng vẫn nhận `401` kèm thông báo thử lại sau.
- **`EF-UC02-04` (Yêu cầu không hợp lệ — 400):** JSON dị dạng, thiếu `username`/`password`, hoặc `password` dài hơn 128 byte.
- **`EF-UC02-05` (Đủ 8 phiên đồng thời — 409, PA1):** Server trả `409` (`FSP_STATUS_CONFLICT`), không đá phiên nào đang chạy.
- **`EF-UC02-06` (Lỗi hệ thống — 500):** Không chuẩn bị được home, không tạo được phiên, hoặc không dọn được upload cũ. Phiên mới nếu đã tạo sẽ bị hủy.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC02-01` | Mọi yêu cầu trừ `AUTH_REGISTER`/`AUTH_LOGIN` bắt buộc phải có `token` hợp lệ (FR-1.4). | **Hardcoded** |
| `BR-UC02-02` | Token tự hết hạn sau 30 phút không hoạt động (FR-1.6 — COULD). | `FSP_SESSION_TIMEOUT_S = 1800` |
| `BR-UC02-03` | Khóa tài khoản 5 phút sau 5 lần nhập sai liên tiếp (FR-1.7 — COULD). | `FSP_MAX_FAILED_LOGINS = 5`, `FSP_LOCKOUT_SECONDS = 300` |
| `BR-UC02-04` | Mỗi user tối đa 8 phiên đồng thời (PA1, ADR-0002). | `FSP_MAX_SESSIONS_PER_USER = 8` |
| `BR-UC02-05` | `username` khi đăng nhập phân biệt hoa/thường, dù đăng ký thì không. | **Hardcoded** |

##### 9.2. Ràng buộc Phi chức năng áp dụng (NFR Integration)
| Mã NFR | Mức | Hiện thực & Mục tiêu cụ thể trong UC02 | Cách kiểm chứng |
|:---|:-:|:---|:---|
| `NFR-A4`, `NFR-C1`, `NFR-C2` | 🟢 MUST | Phục vụ đồng thời ≥ 5 client đăng nhập qua `1 thread/client`; bảng `session` & `user` khóa `pthread_mutex_t` không race. | `test_probe6_six_concurrent_fsp_clients` |
| `NFR-D2`, `NFR-E2`, `NFR-E3` | 🟢 MUST | Fail-Closed: sai mật khẩu/thiếu token → `401`; so sánh hash constant-time (`fsp_constant_time_memcmp`). | Probe 2: `test_sessions`, `test_session_cap_pa1_and_ctx_token_binding` |
| `NFR-F2`, `NFR-F3` | 🟢 MUST | Hiển thị lỗi đăng nhập rõ nghĩa (EN mặc định / VI tùy chọn); vô hiệu hóa nút `[Đăng nhập]` khi đang chờ server. | `test_login_error_formatting`, `test_login_state_machine_and_double_submit` |
| `NFR-G1`–`G3`, `NFR-H1` | 🟢 MUST | C11 POSIX thuần, `clang-format`, test headless sạch dưới ASan + UBSan trên Linux/WSL2. | CI `build-and-test` |
| `NFR-C3`, `NFR-E4`, `NFR-H2` | 🟡 SHOULD | Khóa tạm 5 phút sau 5 lần sai, token hết hạn sau 30 phút không hoạt động, chặn `\u0000` JSON; sạch dưới TSan; hỗ trợ CLI `login`. | `test_password_128_and_monotonic_lockout_eviction`, `test_session_monotonic_ttl_and_const_time_token`, TSan |

---

#### 10. Đặc tả Dữ liệu & Wire Schema
- **FSP Header (42 byte):** `type = FSP_MSG_EVENT_REQ (0x01)`, `event = "AUTH_LOGIN"`.
- **Request Payload (JSON):**
  ```json
  { "username": "an", "password": "secret_password" }
  ```
- **Response Payload (JSON):**
  ```json
  { "status": 200, "token": "<uuid-v4, 36 ký tự>", "home": "/home/an" }
  ```
- **Mã lỗi:** `400` (yêu cầu không hợp lệ), `401` (sai thông tin hoặc đang bị khóa), `409` (đủ 8 phiên), `500` (lỗi hệ thống).

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI
- **Đa ngôn ngữ:** chuỗi hiển thị lấy từ `fsp_i18n`, mặc định tiếng Anh, đổi sang tiếng Việt bằng ô chọn ngôn ngữ trên màn hình đăng nhập.
- **Chống bấm đúp:** khi đang chờ, `busy = true` làm mờ ô nhập và nút; kết quả chỉ được nhận nếu `req_id` khớp `pending_req_id`.
- Lỗi hiển thị ngay tại vùng thông báo trên màn hình đăng nhập (SRS §6.1) bằng câu rõ nghĩa, không chỉ hiện mã số (`NFR-F2`).
- **CLI:** `login <username> <password>`; đổi ngôn ngữ bằng `lang en|vi` hoặc tham số `--lang`.

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp
- Bảng phiên trên RAM được bảo vệ bởi mutex; đọc thông tin user từ `storage/users.json`.
- Khi chuyển sang màn hình chính, vùng nhật ký ghi nhận dòng kết nối/đăng nhập thành công.

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)
- **`AC-UC02-01`:** Given tài khoản đã đăng ký; When gửi `AUTH_LOGIN` đúng mật khẩu; Then nhận `200 OK` kèm `token` hợp lệ và `home = "/home/<username>"`.
- **`AC-UC02-02`:** Given sai mật khẩu hoặc sai `username`; When gửi `AUTH_LOGIN`; Then nhận `401` và không tạo phiên.
- **`AC-UC02-03`:** Given chưa đăng nhập hoặc dùng token giả; When gọi `DIR_LIST`; Then server trả `401`.
- **`AC-UC02-04`:** Given tài khoản đã có 8 phiên; When một socket khác gửi `AUTH_LOGIN` đúng mật khẩu; Then nhận `409` và 8 phiên cũ vẫn hoạt động.
- **`AC-UC02-05`:** Given đã sai mật khẩu 5 lần liên tiếp; When đăng nhập đúng mật khẩu trong vòng 5 phút; Then vẫn nhận `401`.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)
- **`PROBE-UC02-01` (Probe 2 — Token giả / Không token):** Gọi các sự kiện được bảo vệ với `token = ""` hoặc `token = "fake_token_123"` → tất cả trả `401` (`FSP_STATUS_UNAUTHORIZED`).
- **`PROBE-UC02-02` (Concurrent Logins):** 5 client đăng nhập đồng thời → tất cả nhận 5 `token` độc lập, không ghi đè phiên của nhau (`NFR-C1`).
- **`PROBE-UC02-03` (Trần phiên PA1):** Vượt trần → `409`; đăng nhập lại cùng socket → thay slot; đổi sang tài khoản đã đủ phiên → `409` và giữ phiên cũ. Bằng chứng: `test_session_cap_pa1_and_ctx_token_binding`.
- **`PROBE-UC02-04` (Thu hồi phiên & khóa tạm):** Bằng chứng: `test_session_proactive_reaping`, `test_password_128_and_monotonic_lockout_eviction`, `test_nfr_g5_concurrent_lockout_and_perm_storm`.
