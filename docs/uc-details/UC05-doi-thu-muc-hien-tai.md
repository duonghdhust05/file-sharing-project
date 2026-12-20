### [UC05] Đổi thư mục hiện tại (`cd`, `pwd`)

> **Trạng thái:** `v1.5 As-Built — 28 NFR`
>
> **Phân hệ trực thuộc:** `M3 — Hệ thống tệp ảo & Truyền dữ liệu (VFS & Transfer)`
>
> **Yêu cầu gốc:** `R2 (File Management Commands — similar to FTP CWD, PWD)` · **Ưu tiên:** `MUST`
>
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (FR-2.2, FR-2.3, FR-6.1, FR-7.2, NFR-5), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC05`: **Đổi thư mục hiện tại (`cd`, `pwd`)** |
| **Sự kiện FSP** | `DIR_CHANGE` (`FSP_EV_DIR_CHANGE`), `DIR_PWD` (`FSP_EV_DIR_PWD`) |
| **Mức ưu tiên** | `MUST` |
| **Module / File C hiện thực** | `fsp_vfs.c` (handle_vfs, vfs_resolve; fsp_session_set_cwd); `fsp_perm.c`; client: `src/client_api/`, `src/client_gui/` |
| **Tác nhân chính** | Người dùng (`User`), Quản trị viên (`Admin`) |

##### 1.1. Mục đích Thực chất

- Duy trì và điều hướng vị trí thư mục làm việc hiện tại (`cwd`) của phiên trên server, hỗ trợ đường dẫn tuyệt đối, tương đối và `..` giống lệnh `CWD`/`PWD` của FTP.
- Bảo đảm mọi thao tác điều hướng (`cd ../../..`) luôn bị chặn cứng trong sandbox `./storage/server_root`.

##### 1.2. Tính năng Cốt lõi

- `DIR_CHANGE`: Chuẩn hóa đường dẫn đích, kiểm tra tồn tại là thư mục, kiểm tra quyền `READ`, cập nhật `cwd` của phiên.
- `DIR_PWD`: Trả về đường dẫn ảo hiện tại (ví dụ `/home/an/BaoCao`).

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền

- **Upstream:** Phiên đăng nhập (`UC02`) khởi tạo `cwd = /home/<username>`.
- **Downstream:** Làm đường dẫn gốc mặc định cho `UC04` (`DIR_LIST`), `UC06` (`DIR_MKDIR`), `UC08`–`UC11` (upload/download theo đường dẫn tương đối).

---

#### 2. Tác nhân & Ma trận Quyền

| Hành động | Đối tượng | Ai được phép | Điều kiện (`fsp_can_access`) | Ràng buộc cấm |
| :--- | :--- | :--- | :--- | :--- |
| `DIR_CHANGE` | Thư mục đích | `User`, `Admin` | `fsp_can_access(user, target_path, FSP_ACCESS_READ)` | Cấm thoát khỏi `/` ảo (`./storage/server_root`) |
| `DIR_PWD` | Phiên hiện tại | `User`, `Admin` | `token` hợp lệ | Không tiết lộ đường dẫn thật trên hệ điều hành server |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt

- **Preconditions:** Người dùng đã đăng nhập (`token` hợp lệ).
- **Trigger:** Người dùng nhấp đúp thư mục ở ngăn Remote, bấm nút lên thư mục cha `[↑]`, hoặc nhập đường dẫn vào ô địa chỉ Remote (SRS §6.2).

---

#### 4. Điều kiện Hậu nghiệm

- **Success Guarantees:** `cwd` của phiên được cập nhật sang đường dẫn ảo mới (bắt đầu bằng `/`); thanh địa chỉ ngăn Remote cập nhật và gọi `DIR_LIST` (`UC04`).
- **Failure Guarantees:** `cwd` của phiên giữ nguyên giá trị trước đó.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

- Khóa lồng theo thứ tự `fsp_vfs_lock → g_perm_lock → g_user_lock`. Không giữ khóa VFS khi gửi socket.
- `vfs_resolve()` gọi `fsp_vfs_normalize_virtual()` rồi kiểm tra realpath; mở cha/đích bằng FD nofollow. `cwd` là chuỗi đường dẫn ảo riêng của từng session, không phải working directory của tiến trình.
- `DIR_PWD` cũng resolve và kiểm tra READ: nếu cwd đã bị phiên khác xóa thì trả `404`, không tự sửa cwd.

```mermaid
stateDiagram-v2
    [*] --> AUTH: DIR_CHANGE hoặc DIR_PWD
    AUTH --> RESOLVE: Token hợp lệ
    RESOLVE --> ERROR: Path lỗi hoặc thiếu READ
    RESOLVE --> UPDATE: DIR_CHANGE hợp lệ
    RESOLVE --> REPLY: DIR_PWD hợp lệ
    UPDATE --> REPLY: fsp_session_set_cwd thành công
    REPLY --> [*]: Nhả khóa rồi 200 với path
```

---

#### 6. Luồng Sự kiện Chính (Happy Path)

1. Gửi `DIR_CHANGE {token,path}` hoặc `DIR_PWD {token}`.
2. `handle_vfs()` xác thực token/phiên và kiểm tra binding với socket; lấy `session.cwd`. `DIR_PWD` luôn dùng cwd, bỏ qua trường path nếu gửi kèm.
3. Khóa VFS; `vfs_resolve()` chuẩn hóa, kiểm tra tồn tại trong sandbox; `fsp_vfs_open_parent()` và `openat(O_DIRECTORY | O_NOFOLLOW)` mở thư mục an toàn. Đích cần READ.
4. Với `DIR_CHANGE`, gọi `fsp_session_set_cwd(token,vpath)` rồi cập nhật `ctx->cwd`; lỗi cập nhật phiên trả `401`.
5. Đóng FD và nhả khóa trước response `200` kèm trường `path` (không phải `cwd`). Client đổi thanh địa chỉ và làm mới DIR_LIST.

```mermaid
sequenceDiagram
    participant C as Client
    participant V as handle_vfs
    participant S as Session
    C->>V: DIR_CHANGE {token,path}
    V->>V: Khóa VFS, resolve + nofollow + READ
    V->>S: fsp_session_set_cwd(token,vpath)
    S-->>V: Thành công
    V->>V: Nhả VFS
    V-->>C: 200 {path}
    C->>V: DIR_PWD {token}
    V-->>C: 200 {path} nếu cwd tồn tại và có READ
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)

- **`AF-UC05-01` (DIR_PWD):** Trả `200` với `path` ảo nếu cwd còn tồn tại và có READ.
- Path tuyệt đối/tương đối, dấu `/` lặp, `.` và `..` trong biên gốc được chuẩn hóa. Ví dụ `/home/an/../an` → `/home/an`.

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)

- **`EF-UC05-01` (Traversal):** `../../..` từ `/home/an` hoặc `/../../../../etc/passwd` → `403`, giữ nguyên cwd; không kẹp im lặng về `/`.
- **`EF-UC05-02` (Đích là file hoặc không tồn tại):** `404`; cwd không đổi.
- **`EF-UC05-03` (Thiếu READ / symlink không an toàn):** `403`. Path rỗng/quá dài/ký tự điều khiển → `400`; thiếu/sai/hết hạn token hoặc token không khớp socket → `401`.
- Phiên khác được phép xóa thư mục rỗng đang là cwd của phiên này. `pwd`/`ls` ở cwd đã mất trả `404`; có thể `cd` bằng đường dẫn tuyệt đối hợp lệ để phục hồi.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC05-01` | Hỗ trợ đường dẫn tuyệt đối (`/a/b`), tương đối (`b`), và `..` (FR-2.2). | **Hardcoded** |
| `BR-UC05-02` | Đường dẫn trả về luôn là đường dẫn ảo bắt đầu bằng `/` (FR-2.3). | **Hardcoded** |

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

- `DIR_CHANGE`: `{"token":"...","path":"BaoCao"}`.
- `DIR_PWD`: `{"token":"..."}`.
- Response cho cả hai: `{"status":200,"path":"/home/an/BaoCao"}`; không có TSV.
- Lỗi `FSP_MSG_ERROR_RESP`: JSON `status,error`.

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI

- EN mặc định, VI tùy chọn qua `fsp_i18n`; worker mạng trong `client_net`, cập nhật GTK qua `g_idle_add()`. Giữ thông báo wire của server, dịch phần hiển thị phía client.
- `gui_main_logic` dùng `nav_busy`/`op_busy` và `req_id` cho điều hướng/thao tác, tránh phát lệnh trùng và nhận nhầm kết quả. Làm mới Remote sau thao tác thành công.
- CLI: `cd <path>, pwd`. Xem [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) cho Mode 2: chỉ retry các lệnh đọc được cho phép, không retry ghi/truyền file.

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp

- Lưu `cwd` trong struct phiên của `fsp_session.c`; không ghi xuống đĩa.

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)

- **`AC-UC05-01`:** Given đang ở `/home/an`; When gọi `DIR_CHANGE("BaoCao")` rồi `DIR_PWD`; Then trả `/home/an/BaoCao`.
- **`AC-UC05-02`:** Given đang ở `/`; When gọi `DIR_CHANGE("../../..")`; Then không thoát khỏi `./storage/server_root`.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)

- **`PROBE-UC05-01` (Probe 5 — Sandbox Escape):** Thực hiện chuỗi `cd ../../..` và `cd /../../../../etc` → `DIR_PWD` không bao giờ hiển thị đường dẫn ngoài `/`, `/../../../../etc` bị chặn `403` (SRS §9).

##### 14.1. Căn cứ đồng bộ Đợt 1

- Baseline `48b1af8`; [fsp_vfs.c](../../src/server/fsp_vfs.c), [test_vfs_commands.c](../../tests/test_vfs_commands.c) (`test_navigation_and_listing`). Các tên test là bằng chứng truy vết hiện có; kết quả chạy được ghi riêng khi kiểm chứng.
- Giữ `v1.5 As-Built — 28 NFR`. Bảng `14.2 Red-Team Sign-off` thuộc Đợt 2 sau GATE 1 theo [WBS §6](../WBS.md).
