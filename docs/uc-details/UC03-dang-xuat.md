### [UC03] Đăng xuất (User Logout)

> **Trạng thái:** `v1.5 As-Built — 28 NFR` (đồng bộ theo `src/` + [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md))  
> **Phân hệ trực thuộc:** `M2 — Quản lý người dùng, Phiên & Phân quyền (Auth & Permissions)`  
> **Yêu cầu gốc:** `R1 (User Management)` · **Ưu tiên:** `MUST`  
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (UC03, FR-1.5, `NFR-D1`), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC03`: **Đăng xuất** |
| **Sự kiện FSP** | `AUTH_LOGOUT` (`FSP_EV_AUTH_LOGOUT`) |
| **Mức ưu tiên** | `MUST` |
| **Module / File C thực tế** | `fsp_auth_handler.c` (`handle_auth_logout`), `fsp_session.c` (`fsp_session_destroy`), `fsp_transfer.c` (`fsp_transfer_abort`, `on_disconnect`), `fsp_vfs.c` (`vfs_disconnect`), `fsp_server.c`, `gui_main.c` |
| **Tác nhân chính** | Người dùng (`User`), Quản trị viên (`Admin`) |

##### 1.1. Mục đích Thực chất
- Kết thúc phiên làm việc một cách chủ động và thu hồi ngay hiệu lực của `session token`, ngăn chặn tái sử dụng token cũ.
- Bảo đảm khi client ngắt kết nối đột ngột, server cũng tự động hủy phiên và dọn tài nguyên (fail-closed).

##### 1.2. Tính năng Cốt lõi
- Hủy `token` khỏi bảng phiên khi nhận `AUTH_LOGOUT` (yêu cầu `"token"` tường minh khớp `ctx->token` của chính socket, từ chối đánh tráo hoặc thiếu token bằng `401` — [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md)).
- Hủy upload đang dở (xóa `.part`) trước khi hủy phiên; nếu không dọn được thì trả `500` và giữ nguyên phiên.
- Tự động hủy `token` và đóng kết nối khi `recv()`/`send()` trả về `<= 0` (ngắt kết nối TCP).

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền
- **Upstream:** Phiên đang hoạt động từ `UC02`.
- **Downstream:** Mọi yêu cầu sau khi đăng xuất dùng token cũ đều bị chặn `401`; nếu đang upload dở mà ngắt kết nối thì file `.part` bị xóa (`UC08`).

---

#### 2. Tác nhân & Ma trận Quyền

| Hành động | Đối tượng | Ai được phép | Điều kiện | Ràng buộc cấm |
| :--- | :--- | :--- | :--- | :--- |
| `AUTH_LOGOUT` | Phiên hiện tại | `User`, `Admin` | Gửi kèm `token` hợp lệ khớp `ctx->token` của socket | Không thể dùng token cũ sau khi đã hủy; không thể đăng xuất phiên của socket khác từ socket đã đăng nhập |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt
- **Preconditions:** Người dùng đã đăng nhập (`UC02`) và đang giữ `token` hợp lệ.
- **Trigger:** Người dùng bấm nút **[Đăng xuất]** trên thanh tiêu đề Màn hình chính (SRS §6.2) hoặc đóng kết nối TCP.

---

#### 4. Điều kiện Hậu nghiệm
- **Success Guarantees:**
  - `session token` bị xóa khỏi bảng phiên trên server.
  - Client xóa `token` cục bộ và quay về Màn hình Đăng nhập (SRS §6.1).
- **Disconnect Guarantees (`NFR-D1`):**
  - Ngắt kết nối TCP đột ngột vẫn giải phóng phiên, bộ nhớ thread và xóa file `.part` nếu có.
- **Failure Guarantees:**
  - Yêu cầu bị từ chối (`400`/`401`) hoặc lỗi dọn upload (`500`): phiên vẫn còn hiệu lực.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

```mermaid
stateDiagram-v2
    [*] --> ACTIVE: Phiên đang đăng nhập
    ACTIVE --> ACTIVE: AUTH_LOGOUT bị từ chối (400, 401) hoặc lỗi dọn upload (500)
    ACTIVE --> DESTROYED: AUTH_LOGOUT hoặc TCP Disconnect (recv <= 0)
    DESTROYED --> [*]: Token vô hiệu (mọi lệnh sau trả 401)
```

---

#### 6. Luồng Sự kiện Chính (Happy Path)
- **Bước 1 (Client UI):** Người dùng bấm **[Đăng xuất]** trên Màn hình chính.
- **Bước 2 (Client Net):** Gửi frame `FSP_MSG_EVENT_REQ` sự kiện `AUTH_LOGOUT` kèm `token`.
- **Bước 3 (Server Auth):** `handle_auth_logout` kiểm tra `token` (có mặt, khớp `ctx->token`, còn trong bảng phiên), rồi thực hiện theo thứ tự: `fsp_transfer_abort` hủy upload dở → `fsp_session_destroy` xóa phiên (khóa `g_session_lock`) → xóa `token`, `user_id`, `cwd` trong `ctx`.
- **Bước 4 (Server Response):** Trả `{"status":200}` (`FSP_MSG_EVENT_RESP`). Kết nối TCP vẫn mở, có thể đăng nhập lại.
- **Bước 5 (Client UI):** Xóa `token` lưu trên client, đóng các hộp thoại, ngắt kết nối (`CMD_DISCONNECT`), ẩn Màn hình chính và mở lại Màn hình Đăng nhập qua `g_idle_add()`.

```mermaid
sequenceDiagram
    actor User as Người dùng
    participant UI as GTK UI (gui_main)
    participant NET as Client Net (pthread)
    participant SRV as Server (client_thread)
    participant M2 as Auth & Session (M2)
    participant M3 as Transfer (M3)

    alt Luồng 1: Đăng xuất chủ động
        User->>UI: Bấm nút [Đăng xuất]
        UI->>NET: Đẩy lệnh AUTH_LOGOUT
        NET->>SRV: Frame 42B [AUTH_LOGOUT] {token}
        SRV->>M2: handle_auth_logout() kiểm tra token khớp ctx.token
        alt Thiếu, sai hoặc của socket khác
            M2-->>NET: ERROR_RESP 401 (phiên giữ nguyên)
        else Token đúng
            M2->>M3: fsp_transfer_abort() xóa .part
            M2->>M2: fsp_session_destroy() [Lock g_session_lock], xóa ctx
            M2-->>NET: EVENT_RESP 200
        end
        NET-->>UI: g_idle_add() xóa token & quay về Login
    else Luồng 2: Ngắt kết nối TCP đột ngột (NFR-D1)
        NET-xSRV: recv() <= 0 (EOF / ECONNRESET)
        SRV->>M3: dispatcher_run_cleanups(ctx) -> on_disconnect xóa .part
        SRV->>M2: dispatcher_run_cleanups(ctx) -> vfs_disconnect hủy phiên
        SRV->>SRV: Đóng socket & giải phóng client_node
    end
    Note over SRV,M2: Mọi request sau dùng lại token cũ -> 401 Unauthorized (Probe 2)
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)
- **`AF-UC03-01` (Ngắt kết nối TCP không gửi `AUTH_LOGOUT`):**
  - *Điều kiện:* Client tắt đột ngột hoặc rớt mạng, `recv()` trả về `<= 0` (khác `EINTR`).
  - *Xử lý:* Worker thread gọi `dispatcher_run_cleanups`, chạy các hook đã đăng ký: `on_disconnect` (`fsp_transfer.c`) hủy upload dở/xóa `.part` và `vfs_disconnect` (`fsp_vfs.c`) gọi `fsp_session_destroy`. Sau đó `fsp_server.c` đóng socket và kết thúc thread.

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)
- **`EF-UC03-01` (Dùng lại token sau khi đã đăng xuất — Probe 2):**
  - *Kịch bản:* Client gửi lại lệnh (ví dụ `DIR_LIST`) với `token` đã gọi `AUTH_LOGOUT`.
  - *Xử lý:* Server không tìm thấy token trong bảng phiên → trả `401` (`FSP_STATUS_UNAUTHORIZED`).
- **`EF-UC03-02` (Thiếu token hoặc token của socket khác — 401):** Server không tự lấy `ctx->token` thay thế. Yêu cầu bị từ chối và cả hai phiên vẫn còn.
- **`EF-UC03-03` (JSON không hợp lệ — 400):** Payload có nội dung nhưng sai cú pháp. Payload rỗng được coi là thiếu token (`401`).
- **`EF-UC03-04` (Không dọn được upload dở — 500):** Phiên được giữ nguyên để có thể thử lại.
- **Giới hạn đã biết:** socket mới chưa gắn token có thể gửi `AUTH_LOGOUT` với một token còn hiệu lực bất kỳ và hủy được phiên đó.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC03-01` | Đăng xuất hoặc ngắt kết nối TCP đều phải hủy token ngay lập tức (FR-1.5). | **Hardcoded** |
| `BR-UC03-02` | `recv()`/`send()` trả về `<= 0` (trừ `EINTR`) bắt buộc đóng kết nối, giải phóng phiên (Fail-Closed). | **Hardcoded** |
| `BR-UC03-03` | `AUTH_LOGOUT` phải gửi `token` tường minh khớp `ctx->token` (ADR-0002). | **Hardcoded** |

##### 9.2. Ràng buộc Phi chức năng áp dụng (NFR Integration)
| Mã NFR | Mức | Hiện thực & Mục tiêu cụ thể trong UC03 | Cách kiểm chứng |
|:---|:-:|:---|:---|
| `NFR-A4`, `NFR-C2` | 🟢 MUST | Hủy phiên dưới khóa `g_session_lock` an toàn khi nhiều client logout/ngắt kết nối cùng lúc. | `test_five_clients` (`test_vfs_commands.c`), `test_probe6_six_concurrent_fsp_clients` |
| `NFR-D1`, `NFR-D2`, `NFR-E2` | 🟢 MUST | Client ngắt TCP đột ngột không làm sập server (`SIGPIPE` ignored), `dispatcher_run_cleanups` hủy token ngay khi phát hiện mất kết nối; dùng lại token cũ → `401`. | `test_disconnect_logout_and_outer_crc`, `test_nfr_g5_abrupt_disconnect_burst_mid_chunk` |
| `NFR-G1`–`G3`, `NFR-H1` | 🟢 MUST | Giải phóng sạch `client_node_t`, đóng `fd`, 0 leak dưới ASan + UBSan. | `ctest` Debug ASan/UBSan |
| `NFR-D3`, `NFR-H2` | 🟡 SHOULD | Đặt `SO_RCVTIMEO = 30s` (`FSP_SOCKET_TIMEOUT_S`) / `PING`/`PONG` để tự thu hồi kết nối treo im lặng; hỗ trợ CLI `logout`. | `test_idle_recv_timeout`, `test_send_timeout_closes_slow_reader` |

---

#### 10. Đặc tả Dữ liệu & Wire Schema
- **FSP Header (42 byte):** `type = FSP_MSG_EVENT_REQ (0x01)`, `event = "AUTH_LOGOUT"`.
- **Request Payload (JSON):** `{ "token": "<session_token>" }`
- **Response Payload (JSON):** `{ "status": 200 }` (không có trường `message`)
- **Mã lỗi:** `400` (JSON không hợp lệ), `401` (thiếu/sai token), `500` (không dọn được upload dở).

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI
- Sau khi bấm **[Đăng xuất]**, GUI đóng các hộp thoại, ẩn màn hình chính và quay về màn hình Đăng nhập kèm thông báo.
- **Chống bấm đúp:** `logout_req_id` khác 0 thì nút Đăng xuất và các nút thao tác bị khóa cho đến khi nhận kết quả có `req_id` khớp.
- **Đăng xuất cục bộ & fail-closed lỗi mạng:** `fsp_client_logout` luôn xóa `token` và đặt `is_logged_in = false` phía client; trả `0` khi nhận phản hồi từ server, hoặc trả `-1` và ngắt kết nối ngay (`fsp_client_disconnect`) nếu socket gửi/nhận bị đứt. GUI đóng kết nối ngay sau đó nên server vẫn dọn phiên.
- **Đa ngôn ngữ:** nhãn và thông báo lấy từ `fsp_i18n`, mặc định tiếng Anh, tùy chọn tiếng Việt.
- **CLI:** `logout`.

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp
- Dọn phiên và upload dở qua hook của `dispatcher_run_cleanups`; đóng file descriptor socket trong `fsp_server.c`.

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)
- **`AC-UC03-01`:** Given phiên đang hợp lệ; When gọi `AUTH_LOGOUT`; Then nhận `200 OK` và mọi lệnh tiếp theo dùng lại `token` cũ đều bị từ chối `401`.
- **`AC-UC03-02`:** Given client ngắt kết nối TCP đột ngột; When server phát hiện `recv() <= 0`; Then phiên bị hủy, server không sập và các client khác vẫn hoạt động.
- **`AC-UC03-03`:** Given hai socket đã đăng nhập; When socket 1 gửi `AUTH_LOGOUT` với token của socket 2; Then nhận `401` và cả hai phiên vẫn hợp lệ.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)
- **`PROBE-UC03-01` (Probe 2 — Replay Old Token):** Thực hiện `AUTH_LOGIN` → `AUTH_LOGOUT` → gọi `DIR_PWD` với `token` cũ → phải nhận `401`.
- **`PROBE-UC03-02` (Disconnect Cleanup):** Đóng socket client đột ngột trong khi vẫn còn 4 client khác đang kết nối → server không crash, chạy sạch dưới ASan/UBSan.
- **`PROBE-UC03-03` (Token Swap):** `AUTH_LOGOUT` thiếu token hoặc dùng token của socket khác → `401`, hai phiên còn nguyên. Bằng chứng: `test_session_cap_pa1_and_ctx_token_binding`.
- **Bằng chứng bổ sung:** `test_logout` (`test_vfs_commands.c`), `test_disconnect_logout_and_outer_crc` (`test_transfer.c`).
