### [UC11] Download cả thư mục (Folder Download)

> **Trạng thái:** `v1.5 As-Built — 28 NFR`
>
> **Phân hệ trực thuộc:** `M3 — Hệ thống tệp ảo & Truyền dữ liệu (VFS & Transfer)`
>
> **Yêu cầu gốc:** `R4 (Folder Upload/Download)` · **Ưu tiên:** `MUST`
>
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (FR-4.1–4.4, FR-3, FR-6.1, NFR-1), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC11`: **Download cả thư mục** |
| **Sự kiện FSP** | `FOLDER_DOWNLOAD_REQ` (`FSP_EV_FOLDER_DOWNLOAD_REQ`) + chuỗi `UC09` |
| **Mức ưu tiên** | `MUST` |
| **Module / File C hiện thực** | `fsp_transfer.c` (folder_download, manifest_build, walk_manifest); `fsp_perm.c`; client: `src/client_api/`, `src/client_gui/` |
| **Tác nhân chính** | Người dùng (`User`), Quản trị viên (`Admin`) |

##### 1.1. Mục đích Thực chất

- Cho phép người dùng tải trọn bộ thư mục từ server về máy cục bộ, đồng thời **lọc theo quyền `READ`** trên từng mục con để không rò rỉ file `PRIVATE` bên trong một thư mục được chia sẻ (FR-4.3).

##### 1.2. Tính năng Cốt lõi

- Server duyệt đệ quy thư mục nguồn, chỉ đưa vào **manifest** các thư mục con và file mà người dùng có quyền `READ`.
- Các mục không có quyền `READ` bị bỏ qua và báo lại bằng số đếm `skipped` cho client (FR-4.3).
- Client tạo trước cây thư mục con cục bộ rồi tải lần lượt từng file bằng cơ chế `UC09` (64 KB + CRC32).

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền

- **Upstream:** Quyền `READ` trên thư mục nguồn (`fsp_can_access`).
- **Downstream:** Tái sử dụng luồng `UC09` cho từng file trong manifest.

```mermaid
flowchart LR
    UC11["UC11 Download cả thư mục"] -->|"Lọc từng mục theo fsp_can_access(READ)"| MAN["Manifest được phép + số skipped"]
    MAN -->|"Tạo cây thư mục đích trước"| UC09["UC09 Download từng file (64 KB + CRC32)"]
```

---

#### 2. Tác nhân & Ma trận Quyền

| Hành động | Đối tượng | Ai được phép | Điều kiện (`fsp_can_access`) | Ràng buộc cấm |
| :--- | :--- | :--- | :--- | :--- |
| `FOLDER_DOWNLOAD_REQ` | Thư mục nguồn & mục con | `User`, `Admin` | `READ` trên thư mục gốc; lọc `READ` trên từng mục con | Cấm đưa mục không có quyền `READ` vào manifest |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt

- **Preconditions:** Đã đăng nhập (`token` hợp lệ); thư mục tồn tại và có quyền `READ` trên thư mục gốc.
- **Trigger:** Chọn thư mục ở ngăn Remote → bấm **[ ← Download ]** hoặc menu chuột phải → Download.

---

#### 4. Điều kiện Hậu nghiệm

- **Success:** Tạo cây và tải byte của các file được phép đọc. Response chỉ chứa tên/path của mục có READ và số `skipped`, không có tên mục bị từ chối.
- **Failure:** Manifest lỗi không gửi danh sách một phần; file tải lỗi hủy theo UC09 và dọn `.part` cục bộ. Các file đã tải thành công không rollback cả batch.
- `skipped` là số mục bị từ chối ở những thư mục đã duyệt; thư mục con bị chặn tăng 1 rồi không duyệt sâu, không đếm toàn bộ cây ẩn.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

- Khóa lồng `fsp_vfs_lock → g_perm_lock → g_user_lock`; `manifest_build()` giữ VFS khi dựng danh sách rồi nhả trước response/socket.
- `vfs_resolve()` dùng `fsp_vfs_normalize_virtual()` và realpath; duyệt bằng `fdopendir/readdir/fstatat(AT_SYMLINK_NOFOLLOW)`, xuống cây qua `openat(O_DIRECTORY | O_NOFOLLOW)`.
- Manifest là danh sách tại thời điểm dựng, không phải snapshot quyền cho toàn bộ batch. Từng UC09 kiểm tra lại phiên và READ trước truyền mỗi chunk.

```mermaid
stateDiagram-v2
    [*] --> CHECK: Token, resolve root, READ
    CHECK --> ERROR: 401 hoặc lỗi path/quyền
    CHECK --> WALK: Duyệt nofollow
    WALK --> FILTER: READ từng mục
    FILTER --> WALK: Từ chối thì tăng skipped và bỏ nhánh
    FILTER --> REPLY: Hoàn tất, nhả khóa
    REPLY --> FILES: 200 count,skipped + TSV
    FILES --> [*]: Client tạo dir và tải từng UC09
```

---

#### 6. Luồng Sự kiện Chính (Happy Path)

1. Gửi `FOLDER_DOWNLOAD_REQ {token,path}`. `folder_download()` xác thực token/phiên và binding socket.
2. `manifest_build()` khóa VFS, resolve root trong sandbox và kiểm tra READ root; mở FD thư mục nofollow.
3. `walk_manifest()` bỏ `.`/`..`, hậu tố `.part`, symlink và loại file đặc biệt. Các mục này không tăng `skipped`. Path không hợp lệ hoặc tràn giới hạn làm cả request lỗi.
4. Với từng mục file/dir hợp lệ: READ bị từ chối → tăng `skipped`, không ghi tên/path. Nếu là thư mục bị từ chối thì không đi xuống; READ hợp lệ → ghi TSV, thư mục được duyệt cha trước con.
5. Tối đa 1024 mục xuất và vùng TSV không quá `FSP_BUFFER_SIZE - 256`; vượt giới hạn → `413`, không trả danh sách một phần.
6. Đóng FD, nhả VFS; trả `200,count,skipped` và TSV. Client tạo các thư mục rồi tải tuần tự file bằng UC09; READ có thể đã thay đổi và bị từ chối lúc tải.

```mermaid
flowchart TD
    A["Token + root READ + nofollow"] --> B["Duyệt mục hợp lệ"]
    B --> C{"READ từng mục?"}
    C -- Không --> D["Tăng skipped; không xuất tên; không xuống dir"]
    C -- Có --> E["Ghi TSV; xuống dir được phép"]
    D --> F["Nhả VFS; 200 count,skipped + TSV"]
    E --> F
    F --> G["Client tạo dir, tải mỗi file qua UC09"]
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)

- **`AF-UC11-01` (Quyền hỗn hợp):** Tải các mục có READ; file PRIVATE của user khác không có tên trong TSV; `skipped` tăng số đếm.
- Thư mục rỗng: `{"status":200,"count":0,"skipped":0}` với TSV rỗng. Thư mục con bị chặn tính 1, không liệt kê hoặc đếm các hậu duệ.

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)

- **`EF-UC11-01` (Root thiếu READ / symlink không an toàn):** `403`, không trả manifest.
- **`EF-UC11-02` (Root không tồn tại / không phải dir):** `404`.
- **`EF-UC11-03` (CRC32/lỗi truyền một file):** Hủy file đó và xóa `.part` cục bộ theo UC09; giữ các file đã hoàn tất.
- Token/phiên/binding sai hoặc JSON không qua authenticate → `401`; thiếu `path` sau xác thực → `400`; manifest vượt giới hạn → `413`; lỗi I/O không thuộc mã cụ thể → `500`.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC11-01` | Server lọc từng mục theo `fsp_can_access(..., READ)` khi dựng manifest; mục bị bỏ qua phải báo lại cho client (FR-4.3). | **Hardcoded** |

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
| `NFR-A1`, `NFR-A2`, `NFR-A3`, `NFR-B1`, `NFR-D1` | MUST | Từng file dùng 64 KB + CRC32 + `.part`; giữ byte/cấu trúc các mục được hỗ trợ; manifest có giới hạn; lỗi file không rollback cả batch. | `test_tree_roundtrip`, `test_folder_file_failures`, `diff -r`; RSS phải đo riêng |
| `NFR-C1` | MUST | ≥ 5 client đồng thời; dữ liệu thật và cleanup. | `test_five_clients` |
| `NFR-E2` | MUST | Zero-Leak: TSV chỉ mục có READ; `skipped` là số đếm, không trả tên; symlink/part không tăng số đếm. | `test_filtered_manifest` |

---

#### 10. Đặc tả Dữ liệu & Wire Schema

- Request: `{"token":"...","path":"/home/an/BaoCao"}`.
- Response: JSON dòng đầu + TSV tương đối, không có dòng root:
  ```text
  {"status":200,"count":2,"skipped":1}
  d	chuong1
  f	chuong1/bai1.pdf	102400
  ```
- TSV: `d⇥rel` / `f⇥rel⇥size`. `count` gồm file và thư mục xuất; `skipped` là integer, không có `root_name`, mảng `dirs/files` hoặc danh sách tên bị chặn.
- Lỗi: `FSP_MSG_ERROR_RESP`, JSON `status,error`.

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI

- EN mặc định, VI tùy chọn qua `fsp_i18n`; worker mạng trong `client_net`, cập nhật GTK qua `g_idle_add()`. Giữ thông báo wire của server, dịch phần hiển thị phía client.
- Hàng đợi truyền ghép tiến trình và kết quả theo `req_id`; chuẩn bị manifest/truyền file ở luồng mạng. Không tự retry lệnh ghi hoặc truyền file khi mất mạng.
- Hiển thị **số** mục bỏ qua, không danh sách tên bị từ chối; `skipped > 0` được đưa vào log/kết quả hàng đợi.
- CLI: `getdir <remote_dir> <local_dir>`. Xem [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) cho Mode 2: chỉ retry các lệnh đọc được cho phép, không retry ghi/truyền file.

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp

- Ghi nhật ký kết quả `FOLDER_DOWNLOAD_REQ` và số mục bỏ qua (nếu có).

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)

- **`AC-UC11-01`:** Cây 3 cấp, 20 file đủ READ → cấu trúc/byte đích khớp nguồn, bỏ symlink.
- **`AC-UC11-02`:** Root SHARED chứa file PRIVATE của user khác → không tải file đó, không lộ tên/path trong response, `skipped` tăng 1.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)

- **`PROBE-UC11-01`:** Root có file công khai và file PRIVATE + mode 0666; user khác nhận TSV chỉ file được đọc và `skipped:1`, không có tên file ẩn.
- [test_folder_transfer.c](../../tests/test_folder_transfer.c), `test_filtered_manifest()` kiểm tra file PRIVATE, thư mục PRIVATE, symlink, `.part` và số đếm thực; `test_manifest_bounds()` kiểm tra giới hạn.

##### 14.1. Căn cứ đồng bộ Đợt 1

- Baseline `48b1af8`; [fsp_transfer.c](../../src/server/fsp_transfer.c), [test_folder_transfer.c](../../tests/test_folder_transfer.c) (`test_filtered_manifest`). Các tên test là bằng chứng truy vết hiện có; kết quả chạy được ghi riêng khi kiểm chứng.
- Giữ `v1.5 As-Built — 28 NFR`. Bảng `14.2 Red-Team Sign-off` thuộc Đợt 2 sau GATE 1 theo [WBS §6](../WBS.md).
