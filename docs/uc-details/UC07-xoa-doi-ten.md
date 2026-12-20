### [UC07] Xóa (`rm`) / Đổi tên (`mv`)

> **Trạng thái:** `v1.5 As-Built — 28 NFR`
>
> **Phân hệ trực thuộc:** `M3 — Hệ thống tệp ảo & Truyền dữ liệu (VFS & Transfer)`
>
> **Yêu cầu gốc:** `R2 (File Management Commands — similar to FTP DELE/RMD, RNFR+RNTO)` · **Ưu tiên:** `SHOULD`
>
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (FR-2.5, FR-2.6, FR-6.1, NFR-5), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC07`: **Xóa (`rm`) / Đổi tên (`mv`)** |
| **Sự kiện FSP** | `FS_DELETE` (`FSP_EV_FS_DELETE`), `FS_RENAME` (`FSP_EV_FS_RENAME`) |
| **Mức ưu tiên** | `SHOULD` |
| **Module / File C hiện thực** | `fsp_vfs.c` (handle_vfs, restore_meta; fsp_perm_remove/rename); `fsp_perm.c`; client: `src/client_api/`, `src/client_gui/` |
| **Tác nhân chính** | Người dùng (`User`), Quản trị viên (`Admin`) |

##### 1.1. Mục đích Thực chất

- Hoàn thiện bộ lệnh quản lý file cơ bản kiểu FTP cho phép dọn dẹp file/thư mục rỗng và đổi tên tài nguyên trong cùng thư mục.

##### 1.2. Tính năng Cốt lõi

- `FS_DELETE`: Xóa file hoặc **thư mục rỗng**, đồng thời xóa bản ghi quyền tương ứng.
- `FS_RENAME`: Đổi tên file/thư mục **trong cùng thư mục**, giữ nguyên bản ghi quyền (chỉ cập nhật đường dẫn).

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền

- **Downstream:** Nếu đổi tên thư mục có chứa file con, cần cập nhật đường dẫn tương ứng trong `storage/permissions.json` để tránh mất quyền truy cập các mục bên trong.

---

#### 2. Tác nhân & Ma trận Quyền

| Hành động | Đối tượng | Ai được phép | Điều kiện (`fsp_can_access`) | Ràng buộc cấm |
| :--- | :--- | :--- | :--- | :--- |
| `FS_DELETE` | File / Thư mục rỗng | `User`, `Admin` | `fsp_can_access(user, path, FSP_ACCESS_WRITE)` | Cấm xóa thư mục không rỗng; cấm xóa ngoài sandbox |
| `FS_RENAME` | File / Thư mục | `User`, `Admin` | `fsp_can_access(user, old_path, FSP_ACCESS_WRITE)` | Chỉ đổi tên trong cùng thư mục; cấm ghi đè tên đã tồn tại (`409`) |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt

- **Preconditions:** Đã đăng nhập (`token` hợp lệ); đối tượng tồn tại; có quyền `WRITE`.
- **Trigger:** Chọn file/thư mục ở ngăn Remote → menu chuột phải chọn **Xóa** hoặc **Đổi tên**.

---

#### 4. Điều kiện Hậu nghiệm

- **Success Guarantees (`FS_DELETE`):** File/thư mục rỗng bị xóa khỏi đĩa và khỏi `storage/permissions.json`.
- **Success Guarantees (`FS_RENAME`):** Đối tượng mang tên mới trong cùng thư mục; owner/group, mode, level và ACL được giữ nguyên.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

- Khóa lồng `fsp_vfs_lock → g_perm_lock → g_user_lock`; không giữ VFS khi gửi socket. Chuẩn hóa qua `fsp_vfs_normalize_virtual()` trong `vfs_resolve()`; thao tác FD bằng `O_NOFOLLOW` + `*at()`.
- `fsp_transfer_path_busy()` kiểm tra đích upload hoặc tổ tiên theo ranh giới `/` dưới khóa VFS. `rm`/`mv` thư mục chứa upload đang hoạt động → `409` khi nguồn hợp lệ. Đích upload chưa tồn tại có thể trả `404` ở resolve trước kiểm tra busy.
- `FS_DELETE`: kiểm tra thư mục rỗng; sao lưu metadata, `fsp_perm_remove()` trước `unlinkat()`. DB lỗi thì chưa xóa đĩa; unlink lỗi thì `restore_meta()` khôi phục owner/group/ACL/mode/level; rollback lỗi → `500`.
- `FS_RENAME`: `fsp_perm_rename()` cập nhật metadata cả cây trước `renameat()`; lỗi đĩa thì rename metadata ngược. Không cập nhật cwd của phiên khác.

```mermaid
stateDiagram-v2
    [*] --> CHECK: Resolve, WRITE, reservation
    CHECK --> REJECT: Path/quyền/xung đột
    CHECK --> META: Xóa hoặc đổi đường dẫn metadata
    META --> DISK: DB thành công
    DISK --> ROLLBACK: unlinkat hoặc renameat lỗi
    DISK --> DONE: 200
    ROLLBACK --> [*]: Khôi phục metadata; lỗi rollback trả 500
    DONE --> [*]
```

---

#### 6. Luồng Sự kiện Chính (Happy Path)

1. Gửi `FS_DELETE {token,path}` hoặc `FS_RENAME {token,path,new_name}`.
2. `handle_vfs()` xác thực phiên và binding token/socket; khóa VFS, resolve, mở FD cha nofollow. Cấm gốc `/`, hậu tố `.part`, symlink và file đặc biệt; kiểm tra WRITE trên đối tượng và reservation upload.
3. Delete chỉ nhận file thường hoặc thư mục rỗng. Thư mục không rỗng → `409` trước khi sửa metadata. Xóa DB trước `unlinkat()` (thư mục dùng `AT_REMOVEDIR`); hoàn tác như mục 5.
4. Rename nhận `new_name` là basename không rỗng, không `/`, không `.`/`..`, không ký tự điều khiển, không hậu tố `.part`. Kiểm tra reservation đích và cấm ghi đè; đổi sang tên cũ là no-op `200` sau kiểm tra nguồn.
5. `fsp_perm_rename(user_id,old,destination)` rồi `renameat(parent,leaf,parent,new_name)`; lỗi đĩa thì rollback metadata.
6. Đóng FD, nhả khóa rồi trả `200`, làm mới Remote. Đây không phải giao dịch chống mất điện hoặc chống mọi thay đổi ngoài tiến trình.

```mermaid
flowchart TD
    A["Xác thực, khóa VFS, resolve + WRITE"] --> B{"Nguồn hoặc đích busy?"}
    B -- Có --> X["409; không sửa dữ liệu"]
    B -- Không --> C["Kiểm tra rỗng hoặc basename/đích chưa tồn tại"]
    C --> D["Cập nhật metadata trước"]
    D --> E{"unlinkat / renameat thành công?"}
    E -- Có --> OK["Nhả khóa; 200"]
    E -- Không --> R["Khôi phục metadata; nhả khóa; trả lỗi"]
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)

- **`AF-UC07-01` (Xác nhận trước khi xóa trên GUI):** Client hiện hộp thoại xác nhận trước khi gửi `FS_DELETE`.

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)

- **`EF-UC07-01` (Thư mục không rỗng):** `409`; không xóa đệ quy.
- **`EF-UC07-02` (Đích rename tồn tại):** `409`, không ghi đè; cùng tên nguồn là no-op `200` sau các kiểm tra nguồn.
- **`EF-UC07-03` (new_name sai):** Chứa `/`, rỗng, `.`/`..`, ký tự điều khiển → `400`; hậu tố `.part` → `403`.
- **`EF-UC07-04` (Thiếu WRITE / vượt sandbox / symlink):** `403`. Đối tượng không tồn tại có thể trả `404` trước kiểm tra quyền; không hứa che sự tồn tại ở mọi API.
- **`EF-UC07-05` (Upload busy):** Không xóa/đổi tên thư mục tổ tiên của upload đang hoạt động; `409` sau khi nguồn đã qua kiểm tra hợp lệ.
- **`EF-UC07-06` (DB/đĩa lỗi):** DB lỗi chưa chạm đĩa; lỗi đĩa khôi phục metadata; rollback lỗi → `500`.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC07-01` | `FS_DELETE` chỉ xóa file hoặc **thư mục rỗng** (FR-2.5). | **Hardcoded** |
| `BR-UC07-02` | `FS_RENAME` chỉ đổi tên **trong cùng thư mục** (FR-2.6). | **Hardcoded** |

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

- `FS_DELETE`: `{"token":"...","path":"/home/an/old.txt"}`.
- `FS_RENAME`: `{"token":"...","path":"/home/an/old.txt","new_name":"new.txt"}`.
- Response: `{"status":200}`. Không dùng `old_path`/`new_path`; không có `message` thành công.
- Lỗi `FSP_MSG_ERROR_RESP`: JSON `status,error`.

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI

- EN mặc định, VI tùy chọn qua `fsp_i18n`; worker mạng trong `client_net`, cập nhật GTK qua `g_idle_add()`. Giữ thông báo wire của server, dịch phần hiển thị phía client.
- `gui_main_logic` dùng `nav_busy`/`op_busy` và `req_id` cho điều hướng/thao tác, tránh phát lệnh trùng và nhận nhầm kết quả. Làm mới Remote sau thao tác thành công.
- CLI: `rm <path>, mv <path> <new_name>`. Xem [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) cho Mode 2: chỉ retry các lệnh đọc được cho phép, không retry ghi/truyền file.

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp

- Đồng bộ cập nhật `./storage/server_root` và `storage/permissions.json` dưới khóa mutex.

```mermaid
erDiagram
    FS_NODE ||--|| PERM_ENTRY : "1-1 path key"
    PERM_ENTRY ||--o{ DESCENDANT_ENTRY : "FS_RENAME cap nhat ca cay con"
    FS_NODE {
        string realpath "./storage/server_root/..."
        string kind "file | empty_dir"
    }
    PERM_ENTRY {
        string path "/home/an/old_name"
        uint32 owner_id "Giu nguyen khi rename"
        uint16 perm_bits "Giu nguyen khi rename"
        string level "Giu nguyen khi rename"
    }
    DESCENDANT_ENTRY {
        string path "/home/an/old_name/*"
    }
```

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)

- **`AC-UC07-01`:** Given file có quyền `WRITE`; When gọi `FS_DELETE`; Then file bị xóa trên đĩa và không còn trong `permissions.json`.
- **`AC-UC07-02`:** Given thư mục không rỗng; When gọi `FS_DELETE`; Then bị từ chối, dữ liệu bên trong còn nguyên.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)

- **`PROBE-UC07-01`:** User chỉ READ trên file SHARED gọi delete → `403`; file còn nguyên.
- **`PROBE-UC07-02`:** `new_name="../../outside"` → `400`; nguồn và metadata không đổi.
- `test_database_failures()` / `test_disk_failures_restore_metadata()` trong [test_vfs_commands.c](../../tests/test_vfs_commands.c) kiểm tra lỗi thật và rollback.
- `test_vfs_conflicts()` trong [test_transfer.c](../../tests/test_transfer.c) kiểm tra rm/mv đụng upload.

##### 14.1. Căn cứ đồng bộ Đợt 1

- Baseline `48b1af8`; [fsp_vfs.c](../../src/server/fsp_vfs.c), [test_vfs_commands.c](../../tests/test_vfs_commands.c) (`test_disk_failures_restore_metadata`). Các tên test là bằng chứng truy vết hiện có; kết quả chạy được ghi riêng khi kiểm chứng.
- Giữ `v1.5 As-Built — 28 NFR`. Bảng `14.2 Red-Team Sign-off` thuộc Đợt 2 sau GATE 1 theo [WBS §6](../WBS.md).
