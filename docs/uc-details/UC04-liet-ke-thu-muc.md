### [UC04] Liệt kê nội dung thư mục (`ls`)

> **Trạng thái:** `v1.5 As-Built — 28 NFR`
>
> **Phân hệ trực thuộc:** `M3 — Hệ thống tệp ảo & Truyền dữ liệu (VFS & Transfer)`
>
> **Yêu cầu gốc:** `R2 (File Management Commands — similar to FTP LIST)` · **Ưu tiên:** `MUST`
>
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (FR-2.1, FR-6.1, FR-7.2, NFR-5), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC04`: **Liệt kê nội dung thư mục (`ls`)** |
| **Sự kiện FSP** | `DIR_LIST` (`FSP_EV_DIR_LIST`) |
| **Mức ưu tiên** | `MUST` |
| **Module / File C hiện thực** | `fsp_vfs.c` (handle_vfs, list_directory, vfs_resolve); `fsp_perm.c`; client: `src/client_api/`, `src/client_gui/` |
| **Tác nhân chính** | Người dùng (`User`), Quản trị viên (`Admin`) |

##### 1.1. Mục đích Thực chất

- Hiển thị danh sách file và thư mục con trên server (ngăn Remote) kèm đầy đủ metadata về quyền kiểu Linux và mức chia sẻ để người dùng thao tác tương tự FileZilla.

##### 1.2. Tính năng Cốt lõi

- Trả về tên, loại (file/thư mục), kích thước, thời gian sửa, chủ sở hữu (`owner`), quyền (`perm`), mức chia sẻ (`level`).
- Kiểm tra an toàn đường dẫn (`vfs_resolve`) và quyền `READ` trên thư mục đích (`fsp_can_access`).

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền

- **Upstream:** Phiên đăng nhập hợp lệ (`UC02`).
- **Downstream:** Được gọi tự động để làm mới ngăn Remote sau `UC02`, `UC05`, `UC06`, `UC07`, `UC08`, `UC10`, `UC13`.

---

#### 2. Tác nhân & Ma trận Quyền

| Hành động | Đối tượng | Ai được phép | Điều kiện (`fsp_can_access`) | Ràng buộc cấm |
| :--- | :--- | :--- | :--- | :--- |
| `DIR_LIST` | Thư mục trên server | `User`, `Admin` | Vượt qua `fsp_can_access(user, path, FSP_ACCESS_READ)` | Cấm liệt kê ngoài `./storage/server_root`; từ chối `403` nếu không có quyền `READ` |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt

- **Preconditions:** Đã đăng nhập (`token` hợp lệ); thư mục đích tồn tại và người dùng có quyền `READ`.
- **Trigger:** Mở Màn hình chính, nhấp đúp thư mục ở ngăn Remote, đổi thư mục (`UC05`) hoặc làm mới danh sách.

---

#### 4. Điều kiện Hậu nghiệm

- **Success Guarantees:** Client nhận danh sách mục và cập nhật bảng ngăn Remote (Tên, Kích thước, Quyền dạng `rwxr-xr-x`, Mức `PRV`/`SHR`/`PUB`).
- **Failure Guarantees:** Không tiết lộ nội dung thư mục không có quyền đọc hoặc nằm ngoài sandbox.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

- Khóa lồng theo thứ tự `fsp_vfs_lock → g_perm_lock → g_user_lock`; không giữ khóa VFS khi gửi response. M2 tự khóa bảng quyền/user trong API.
- `vfs_resolve()` dùng `fsp_vfs_normalize_virtual()`, sau đó kiểm tra `realpath()` theo ranh giới root hoặc root + `/`. `fsp_vfs_open_parent()` mở từng thành phần với `O_NOFOLLOW`.
- Danh sách được dựng dưới khóa VFS; kiểm tra READ của thư mục và từng mục con. Nhả khóa trước I/O socket.

```mermaid
stateDiagram-v2
    [*] --> AUTH: DIR_LIST
    AUTH --> ERROR: Token sai 401
    AUTH --> RESOLVE: Token hợp lệ
    RESOLVE --> ERROR: Path lỗi hoặc thiếu READ
    RESOLVE --> FILTER: Mở FD thư mục an toàn
    FILTER --> REPLY: Lọc từng mục và ghép metadata
    REPLY --> [*]: Nhả khóa rồi gửi JSON + TSV
```

---

#### 6. Luồng Sự kiện Chính (Happy Path)

1. Client gửi `DIR_LIST {token,path}`; thiếu trường `path` thì dùng `session.cwd`. Chuỗi path rỗng trả `400`.
2. `handle_vfs()` xác thực phiên, user và token phải khớp `ctx->token` nếu socket đã được gắn token; lấy khóa VFS, resolve rồi kiểm tra READ thư mục.
3. Mở thư mục bằng `openat(O_DIRECTORY | O_NOFOLLOW)`; `list_directory()` dùng `fdopendir/readdir/fstatat(AT_SYMLINK_NOFOLLOW)`.
4. Bỏ `.`/`..`, tên kết thúc `.part`, tên có ký tự điều khiển, symlink và loại file đặc biệt. Mỗi mục còn lại phải vượt `fsp_can_access(user_id,child,READ)` và có metadata.
5. Owner được đổi sang username qua `fsp_user_find_by_id()`; nếu thiếu bản ghi user hoặc username không an toàn thì fallback chuỗi ID số. Đây là lọc Zero-Leak cho các mục không có READ, không phải cam kết che mọi mã lỗi tồn tại ở mọi API.
6. Đóng FD, nhả khóa rồi trả `200` với JSON dòng đầu và TSV 7 cột. Tràn vùng chứa danh sách trả `413`, không gửi kết quả một phần.

```mermaid
sequenceDiagram
    participant C as Client
    participant V as handle_vfs / list_directory
    participant P as M2 Permission / User
    C->>V: DIR_LIST {token,path}
    V->>V: Xác thực, khóa VFS, resolve và mở FD
    V->>P: READ thư mục và từng mục, metadata/username
    P-->>V: Các mục được phép
    V->>V: Đóng FD, nhả khóa
    V-->>C: EVENT_RESP 200 JSON + TSV
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)

- **`AF-UC04-01` (Thư mục rỗng hoặc mọi mục con đều bị lọc):** Trả `{"status":200,"path":"...","count":0}` và phần TSV rỗng; không có mảng `[]` trên wire.

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)

- **`EF-UC04-01` (Path Traversal — Probe 5):**
  - *Kịch bản:* Client gửi `path = "../../../../etc"`.
  - *Xử lý:* `vfs_resolve` phát hiện vượt biên `./storage/server_root` → trả `403` (`FSP_STATUS_FORBIDDEN`).
- **`EF-UC04-02` (Không có quyền `READ` — 403):**
  - *Kịch bản:* User B gửi `DIR_LIST` tới `/home/an` (`PRIVATE`).
  - *Xử lý:* `fsp_can_access` trả từ chối ở bước 3 → trả `403`.
- **`EF-UC04-03` (Thư mục không tồn tại — 404):**
  - *Xử lý:* Trả `404` (`FSP_STATUS_NOT_FOUND`).

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC04-01` | Client chỉ thấy đường dẫn ảo bắt đầu bằng `/`; server ánh xạ `/` → `./storage/server_root`. | **Hardcoded** |
| `BR-UC04-02` | Bắt buộc kiểm tra `fsp_can_access(..., READ)` trước khi đọc nội dung thư mục (FR-6.1). | **Hardcoded** |

##### 9.2. Ràng buộc Phi chức năng áp dụng (28 NFR chính thức)

Các dòng dưới là cơ chế và tiêu chí cần kiểm chứng, không phải xác nhận đã chạy toàn bộ CI trong Đợt 1. Mã/mức ưu tiên theo [SRS §5](../pdf-document/SRS.md); không có số đo latency/RSS mới trong thay đổi tài liệu này.

| Mã NFR | Mức | Cơ chế / tiêu chí áp dụng | Kiểm chứng |
| :--- | :--- | :--- | :--- |
| `NFR-A4`, `NFR-B2` | MUST | FSP header 42B, tầng packet chặn payload > 128 KB trước cấp phát; JSON/TSV đúng mục 10. | `test_packet` và test module |
| `NFR-C2` | MUST | Khóa lồng VFS → Perm → User; nhả VFS trước socket. | Test đồng thời |
| `NFR-C3` | SHOULD | Kiểm tra data race dưới TSan theo chuẩn chung; không nâng mức ưu tiên khi đồng bộ. | CI TSan |
| `NFR-E1`, `NFR-E2` | MUST | Chuẩn hóa path ảo + realpath và FD nofollow; kiểm tra token/binding và quyền từng thao tác. Không theo symlink. | Probe 2/3/5 + test module |
| `NFR-F1`, `NFR-F2`, `NFR-F3` | MUST | Luồng mạng + `g_idle_add()`; trạng thái busy/req_id, thông báo lỗi/i18n theo mục 11. | Test logic GUI + kiểm tra GTK |
| `NFR-G1`, `NFR-G2`, `NFR-G3`, `NFR-H1` | MUST | C11/POSIX, không thư viện mạng cấp cao; yêu cầu sạch ASan+UBSan và format. | Build, sanitizer và governance |
| `NFR-F4`, `NFR-H2` | SHOULD | Nhật ký, CLI tương ứng và tiến trình khi truyền file. | CLI + GUI |
| `NFR-B3` | SHOULD | Mục tiêu ≤ 1 giây trên LAN với kho < 1.000 file; cần đo trong môi trường demo. | Đo thời gian CLI, không suy ra từ code |

---

#### 10. Đặc tả Dữ liệu & Wire Schema

- Request: `FSP_MSG_EVENT_REQ`, event `DIR_LIST`; payload `{"token":"...","path":"/home/an"}`.
- Response `FSP_MSG_EVENT_RESP`, cùng event:
  ```text
  {"status":200,"path":"/home/an","count":1}
  BaoCao	d	4096	1700000000	an	0755	0
  ```
- Cột TSV: `name\ttype(f/d)\tsize\tmtime\towner\tperm(octal)\tlevel`; `owner` là username, fallback ID số khi không tra được user. `level`: `0=PRIVATE`, `1=SHARED`, `2=PUBLIC`. `count` tính sau lọc quyền.
- Lỗi `FSP_MSG_ERROR_RESP`: JSON `status,error`; payload frame tối đa 128 KB.

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI

- EN mặc định, VI tùy chọn qua `fsp_i18n`; worker mạng trong `client_net`, cập nhật GTK qua `g_idle_add()`. Giữ thông báo wire của server, dịch phần hiển thị phía client.
- `gui_main_logic` dùng `nav_busy`/`op_busy` và `req_id` cho điều hướng/thao tác, tránh phát lệnh trùng và nhận nhầm kết quả. Làm mới Remote sau thao tác thành công.
- CLI: `ls [path]`. Xem [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) cho Mode 2: chỉ retry các lệnh đọc được cho phép, không retry ghi/truyền file.

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp

- Ghi dòng nhật ký ở vùng Nhật ký trên Màn hình chính (FR-7.7 — SHOULD): `> DIR_LIST /home/an ... 200 OK (N mục)`.

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)

- **`AC-UC04-01`:** Given user có quyền `READ`; When gọi `DIR_LIST`; Then nhận `200 OK` kèm đầy đủ 7 trường metadata của từng mục.
- **`AC-UC04-02`:** Given đường dẫn ngoài sandbox; When gọi `DIR_LIST`; Then nhận `403 Forbidden`.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)

- **`PROBE-UC04-01` (Probe 5 — Traversal):** Gửi `DIR_LIST` với `../../../../etc` và `/home/an/../../../etc` → đều trả `403`.
- **`PROBE-UC04-02` (Unauthorized Read):** User không được chia sẻ gọi `DIR_LIST` vào thư mục `PRIVATE` của user khác → trả `403`.

##### 14.1. Căn cứ đồng bộ Đợt 1

- Baseline `48b1af8`; [fsp_vfs.c](../../src/server/fsp_vfs.c), [test_vfs_commands.c](../../tests/test_vfs_commands.c) (`test_navigation_and_listing`). Các tên test là bằng chứng truy vết hiện có; kết quả chạy được ghi riêng khi kiểm chứng.
- Giữ `v1.5 As-Built — 28 NFR`. Bảng `14.2 Red-Team Sign-off` thuộc Đợt 2 sau GATE 1 theo [WBS §6](../WBS.md).
