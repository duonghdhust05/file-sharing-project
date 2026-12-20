### [UC06] Tạo thư mục (`mkdir`)

> **Trạng thái:** `v1.5 As-Built — 28 NFR`
>
> **Phân hệ trực thuộc:** `M3 — Hệ thống tệp ảo & Truyền dữ liệu (VFS & Transfer)`
>
> **Yêu cầu gốc:** `R2 (File Management Commands — similar to FTP MKD)` · **Ưu tiên:** `MUST`
>
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (FR-2.4, FR-6.1, FR-6.2, FR-6.7, NFR-5), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC06`: **Tạo thư mục (`mkdir`)** |
| **Sự kiện FSP** | `DIR_MKDIR` (`FSP_EV_DIR_MKDIR`) |
| **Mức ưu tiên** | `MUST` |
| **Module / File C hiện thực** | `fsp_vfs.c` (handle_vfs, vfs_resolve; fsp_perm_register); `fsp_perm.c`; client: `src/client_api/`, `src/client_gui/` |
| **Tác nhân chính** | Người dùng (`User`), Quản trị viên (`Admin`) |

##### 1.1. Mục đích Thực chất

- Cho phép người dùng tổ chức cây thư mục lưu trữ trên server và gắn ngay bản ghi phân quyền mặc định cho thư mục mới tạo.

##### 1.2. Tính năng Cốt lõi

- Kiểm tra quyền `WRITE` trên **thư mục cha** bằng `fsp_can_access`.
- Chuẩn hóa đường dẫn thư mục cha bằng `realpath()` (vì thư mục mới chưa tồn tại) để chống path traversal.
- Tạo bản ghi quyền mặc định (`owner` = người tạo, `perm = 0755`, `level = PRIVATE`) trong `storage/permissions.json`.

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền

- **Upstream:** Cần `token` (`UC02`) và quyền `WRITE` trên thư mục cha.
- **Downstream:** Thư mục mới sẵn sàng cho `UC04` (`DIR_LIST`), `UC08` (`Upload`), `UC13` (`PERM_SET`).

---

#### 2. Tác nhân & Ma trận Quyền

| Hành động | Đối tượng | Ai được phép | Điều kiện (`fsp_can_access`) | Ràng buộc cấm |
| :--- | :--- | :--- | :--- | :--- |
| `DIR_MKDIR` | Thư mục mới trong thư mục cha | `User`, `Admin` | `fsp_can_access(user, parent_path, FSP_ACCESS_WRITE)` | Cấm tạo ngoài sandbox; cấm ghi đè thư mục đã tồn tại (`409`) |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt

- **Preconditions:** Đã đăng nhập (`token` hợp lệ); có quyền `WRITE` trên thư mục cha.
- **Trigger:** Người dùng bấm nút **[Thư mục mới]** trên thanh công cụ ngăn Remote (SRS §6.2) và nhập tên thư mục.

---

#### 4. Điều kiện Hậu nghiệm

- **Success Guarantees:**
  - Thư mục mới tồn tại trên đĩa tại `./storage/server_root/...`.
  - Metadata `path,owner_id,group_id,perm_bits,sharing_level,acl` được lưu qua M2; `perm_bits` mặc định 0755, `sharing_level=PRIVATE` (0).
  - Ngăn Remote được làm mới (`UC04`).
- **Failure Guarantees:** Lỗi lưu metadata kích hoạt hoàn tác thư mục mới; nếu cleanup lỗi trả 500 như mục 5.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

- Khóa lồng `fsp_vfs_lock → g_perm_lock → g_user_lock`. `vfs_resolve()` gọi `fsp_vfs_normalize_virtual()` và kiểm tra realpath của cha. `fsp_vfs_open_parent()` mở FD từng thành phần với `O_NOFOLLOW`; tạo bằng `mkdirat()`.
- Sau khi tạo đĩa, `fsp_perm_register()` phải trả `201`. Lưu DB lỗi thì `unlinkat(...,AT_REMOVEDIR)` hoàn tác thư mục vừa tạo. Cleanup lỗi → `500`; không cam kết rollback chịu mọi lỗi đĩa/mất điện.
- Đóng FD, nhả VFS trước khi gửi response.

```mermaid
stateDiagram-v2
    [*] --> CHECK: Xác thực, resolve cha, WRITE
    CHECK --> REJECT: Lỗi hoặc xung đột
    CHECK --> MKDIR: mkdirat
    MKDIR --> SAVE: Đăng ký metadata PRIVATE
    SAVE --> ROLLBACK: Lưu thất bại
    SAVE --> DONE: 201 Created
    ROLLBACK --> [*]: Xóa dir mới hoặc báo 500 nếu cleanup lỗi
    DONE --> [*]
```

---

#### 6. Luồng Sự kiện Chính (Happy Path)

1. Client gửi `DIR_MKDIR {token,path}`. `handle_vfs()` xác thực phiên và binding token/socket.
2. Lấy khóa VFS, `vfs_resolve(...,must_exist=false)` chuẩn hóa path và kiểm tra realpath của cha; mở FD cha nofollow.
3. Cấm sửa gốc `/` và tên đích kết thúc `.part` (`403`). Kiểm tra WRITE trên cha, reservation upload và metadata đích (`409` khi xung đột).
4. `mkdirat(parent_fd,leaf,0755)` tạo thư mục; nếu đích tồn tại trả `409`. Mode trên đĩa chịu `umask`; metadata mặc định `0755`.
5. `fsp_perm_register(vpath,user_id,FSP_DEFAULT_DIR_PERM,FSP_LEVEL_PRIVATE)` lưu metadata. Lỗi thì hoàn tác như mục 5.
6. Đóng FD, nhả khóa; trả `{"status":201}`. Client làm mới Remote.

```mermaid
sequenceDiagram
    participant C as Client
    participant V as handle_vfs
    participant P as Permission DB
    C->>V: DIR_MKDIR {token,path}
    V->>V: Khóa VFS, resolve cha, WRITE, mkdirat
    V->>P: fsp_perm_register(path,user,0755,PRIVATE)
    alt Lưu thành công
        P-->>V: 201
    else Lỗi lưu
        P-->>V: Lỗi
        V->>V: unlinkat AT_REMOVEDIR
    end
    V->>V: Nhả VFS
    V-->>C: 201 hoặc ERROR_RESP
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)

- **`AF-UC06-01` (Mặc định PRIVATE):** Cha đã chia sẻ vẫn tạo con `0755`, `PRIVATE`. Kế thừa quyền cha (FR-6.7 COULD) chưa hiện thực; không mô tả như hành vi đang có.

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)

- **`EF-UC06-01` (Thiếu WRITE trên cha):** `403`, không tạo thư mục.
- **`EF-UC06-02` (Đích/metadata tồn tại hoặc reservation upload):** `409`.
- **`EF-UC06-03` (Path sai / traversal):** Rỗng, quá dài, ký tự điều khiển → `400`; `..` vượt `/` → `403`; cha không tồn tại → `404`. `..` trong biên gốc được chuẩn hóa hợp lệ.
- **`EF-UC06-04` (Lỗi lưu metadata):** Hoàn tác thư mục mới; lỗi DB/cleanup → `500`.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC06-01` | Thư mục mới mặc định `perm = 0755` (`FSP_DEFAULT_DIR_PERM`), `level = PRIVATE` (FR-6.2). | **Hardcoded** |
| `BR-UC06-02` | Cần quyền `WRITE` trên thư mục cha (FR-2.4). | **Hardcoded** |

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
| `NFR-A5` | SHOULD | Metadata ghi qua `.tmp` + `fsync` + `rename()` của M2; lỗi lưu hoàn tác RAM; phối hợp rollback đĩa theo mục 5–6. | Fault injection DB/đĩa thật |

---

#### 10. Đặc tả Dữ liệu & Wire Schema

- Request `DIR_MKDIR`: `{"token":"...","path":"/home/an/BaoCao"}`.
- Response: `{"status":201}`. Không có trường `message` thành công.
- Lỗi `FSP_MSG_ERROR_RESP`: JSON `status,error`.

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI

- EN mặc định, VI tùy chọn qua `fsp_i18n`; worker mạng trong `client_net`, cập nhật GTK qua `g_idle_add()`. Giữ thông báo wire của server, dịch phần hiển thị phía client.
- `gui_main_logic` dùng `nav_busy`/`op_busy` và `req_id` cho điều hướng/thao tác, tránh phát lệnh trùng và nhận nhầm kết quả. Làm mới Remote sau thao tác thành công.
- CLI: `mkdir <path>`. Xem [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) cho Mode 2: chỉ retry các lệnh đọc được cho phép, không retry ghi/truyền file.

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp

- Tạo thư mục thật trong `./storage/server_root/` và thêm bản ghi vào `storage/permissions.json`.

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)

- **`AC-UC06-01`:** Given có quyền `WRITE` trên `/home/an`; When gọi `DIR_MKDIR("/home/an/NewDir")`; Then thư mục tồn tại và có bản ghi `0755`, `PRIVATE` trong `permissions.json`.
- **`AC-UC06-02`:** Given chỉ có quyền `READ` trên thư mục cha; When gọi `DIR_MKDIR`; Then trả `403`.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)

- **`PROBE-UC06-01` (Traversal):** `mkdir /home/an/../../../evil` → `403`; không tạo ngoài sandbox. `/home/an/../../evil` là `/evil` trong sandbox, kết quả phụ thuộc WRITE tại `/`.
- **`PROBE-UC06-02` (Conflict):** Tạo cùng tên hai lần → lần sau `409`.
- `test_database_failures()` trong [test_vfs_commands.c](../../tests/test_vfs_commands.c) gây lỗi ghi DB thật, kiểm tra đĩa và metadata được dọn.

##### 14.1. Căn cứ đồng bộ Đợt 1

- Baseline `48b1af8`; [fsp_vfs.c](../../src/server/fsp_vfs.c), [test_vfs_commands.c](../../tests/test_vfs_commands.c) (`test_database_failures`). Các tên test là bằng chứng truy vết hiện có; kết quả chạy được ghi riêng khi kiểm chứng.
- Giữ `v1.5 As-Built — 28 NFR`. Bảng `14.2 Red-Team Sign-off` thuộc Đợt 2 sau GATE 1 theo [WBS §6](../WBS.md).
