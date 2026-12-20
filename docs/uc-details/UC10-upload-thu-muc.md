### [UC10] Upload cả thư mục (Folder Upload)

> **Trạng thái:** `v1.5 As-Built — 28 NFR`
>
> **Phân hệ trực thuộc:** `M3 — Hệ thống tệp ảo & Truyền dữ liệu (VFS & Transfer)`
>
> **Yêu cầu gốc:** `R4 (Folder Upload/Download)` · **Ưu tiên:** `MUST`
>
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (FR-4.1, FR-4.2, FR-4.4, FR-3, FR-6.1, FR-6.2, NFR-1), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC10`: **Upload cả thư mục** |
| **Sự kiện FSP** | `FOLDER_UPLOAD_REQ` (`FSP_EV_FOLDER_UPLOAD_REQ`) + chuỗi `UC08` |
| **Mức ưu tiên** | `MUST` |
| **Module / File C hiện thực** | `fsp_transfer.c` (folder_upload, manifest_parse, manifest_apply); `fsp_perm.c`; client: `src/client_api/`, `src/client_gui/` |
| **Tác nhân chính** | Người dùng (`User`), Quản trị viên (`Admin`) |

##### 1.1. Mục đích Thực chất

- Tải toàn bộ cây thư mục nhiều cấp từ máy client lên server với cấu trúc thư mục và nội dung file giống hệt bản gốc (FR-4.4), đồng thời bảo đảm **mọi** thư mục và file con đều được cấp bản ghi quyền riêng.

##### 1.2. Tính năng Cốt lõi

- Duyệt đệ quy thư mục nguồn (`opendir`/`readdir`) tạo **manifest** gồm đường dẫn tương đối của từng thư mục con và file (FR-4.1).
- Server tạo trước toàn bộ cây thư mục con theo manifest, sau đó nhận từng file theo cơ chế khối 64 KB + CRC32 (`UC08`) (FR-4.2).
- Gắn bản ghi quyền (`owner` = người upload, `perm = 0755` cho thư mục / `0644` cho file, `level = PRIVATE`) cho **từng mục** tạo ra (FR-6.2).

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền

- **Upstream:** Quyền `WRITE` trên cha của root đích mới.
- **Downstream:** Gọi cơ chế `UC08` cho từng file; cung cấp dữ liệu cho `UC13` (chia sẻ đệ quy thư mục) và `UC11` (download thư mục).

```mermaid
flowchart LR
    UC10["UC10 Upload cả thư mục"] -->|"Pha 1: Manifest-First (tạo cây dir + perm 0755)"| DIRS["Cây thư mục rỗng trên Server"]
    UC10 -->|"Pha 2: Tái sử dụng từng file"| UC08["UC08 Upload file (64 KB + CRC32 + perm 0644)"]
    UC08 --> UC13["UC13 Có thể PERM_SET recursive=true"]
```

---

#### 2. Tác nhân & Ma trận Quyền

| Hành động | Đối tượng | Quyền | Ràng buộc |
| :--- | :--- | :--- | :--- |
| `FOLDER_UPLOAD_REQ` | Thư mục gốc mới tại `path` | WRITE trên cha của root, và cha từng thư mục khi tạo | Không ghi đè root có sẵn; manifest tương đối hợp lệ, cha trước con |
| Upload file sau manifest | Từng file đích mới | WRITE trên cha, re-check khi chunk/finish | Tái sử dụng UC08; metadata file chỉ được tạo khi finish |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt

- **Preconditions:** Token hợp lệ, khớp socket; cha của `path` tồn tại, có WRITE; root đích mới chưa tồn tại; nguồn client đọc được.
- **Trigger:** Chọn thư mục Local và Upload; CLI `putdir <local_dir> <remote_dir>`. `remote_dir` là đường dẫn đầy đủ của root mới, không phải chỉ thư mục cha.

---

#### 4. Điều kiện Hậu nghiệm

- **Success:** Sau khi cả pha manifest và mọi UC08 hoàn tất, cây các mục được hỗ trợ (regular file/thư mục, bỏ symlink) và byte file khớp nguồn. Mỗi thư mục có metadata `0755 PRIVATE`; file hoàn tất có `0644 PRIVATE`.
- **Lỗi pha manifest:** `manifest_apply()` hoàn tác theo thứ tự ngược các thư mục/metadata vừa tạo; không xóa cây có sẵn. Lỗi rollback trả `500`.
- **Lỗi pha file:** Dọn `.part` của file đang lỗi, giữ các thư mục/file đã thành công. Không có rollback toàn bộ batch hoặc resume.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

- Thứ tự khóa lồng `fsp_vfs_lock → g_perm_lock → g_user_lock`. `manifest_apply()` giữ VFS khi preflight, tạo cây và rollback; không giữ khóa khi gửi socket.
- `vfs_resolve()` gọi `fsp_vfs_normalize_virtual()`, kiểm tra realpath; `fsp_vfs_open_parent()` dùng `O_NOFOLLOW` và tạo bằng `mkdirat()`.
- Reservation upload đang giữ root đích → `409`; cùng socket đang có upload file cũng trả `409`. Pha manifest không giữ reservation cho toàn bộ batch sau khi trả response.

```mermaid
stateDiagram-v2
    [*] --> BUILD: Client bỏ symlink và dựng manifest
    BUILD --> VALIDATE: Server parse + preflight mọi path
    VALIDATE --> ERROR: Manifest/quyền/xung đột lỗi
    VALIDATE --> CREATE: mkdirat + metadata từng thư mục
    CREATE --> ROLLBACK: Lỗi tạo hoặc lưu
    ROLLBACK --> ERROR: Hoàn tác những mục vừa tạo
    CREATE --> FILES: 201 với dirs
    FILES --> DONE: Từng UC08 thành công
    FILES --> PARTIAL: Lỗi một file, dọn part của file đó
    DONE --> [*]
```

---

#### 6. Luồng Sự kiện Chính (Happy Path)

1. `fsp_client_upload_folder()` dùng `walk_local_dir()`, `lstat()` để bỏ symlink, lập manifest cha trước con. Không dùng `manifest_build()` server để duyệt nguồn client.
2. Gửi `FOLDER_UPLOAD_REQ`: JSON dòng đầu `token,path`, theo sau TSV `d⇥rel` hoặc `f⇥rel⇥size`.
3. `folder_upload()` xác thực phiên/binding; `manifest_parse()` kiểm tra tối đa 1024 mục, path tương đối, không trùng, không thành phần `.`/`..` hoặc `.part`, cha phải xuất hiện trước con; size thập phân không âm, không quá LLONG_MAX.
4. `manifest_apply()` khóa VFS; resolve root mới; kiểm tra WRITE trên cha, busy, mọi path ghép/escape và xung đột metadata trước mutation.
5. Tạo root và các thư mục bằng `mkdirat(0755)`, đăng ký metadata PRIVATE. Lỗi thì xóa metadata và `unlinkat(AT_REMOVEDIR)` theo thứ tự ngược, chỉ các mục vừa tạo.
6. Trả `201` với `dirs`, bao gồm root. Dòng `f` chỉ mô tả file, chưa tạo placeholder hoặc metadata file.
7. Client upload tuần tự từng file qua UC08 (64 KB + CRC32, `.part`, publish `linkat` không ghi đè). Lỗi pha này không hoàn tác các file đã commit.

```mermaid
flowchart TD
    A["Client: walk_local_dir, bỏ symlink"] --> B["JSON token,path + TSV"]
    B --> C["Server: manifest_parse, validate, manifest_apply"]
    C --> D{"Tạo root và dir + metadata thành công?"}
    D -- Không --> E["Rollback riêng pha manifest; trả lỗi"]
    D -- Có --> F["201 với dirs"]
    F --> G["Client upload từng file bằng UC08"]
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)

- **`AF-UC10-01` (Thư mục nguồn rỗng hoặc có thư mục con rỗng):** Server vẫn tạo đủ cây thư mục con rỗng theo manifest và cấp quyền `0755` `PRIVATE`.

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)

- **`EF-UC10-01` (Thiếu WRITE / path vượt sandbox):** `403`; không tạo cây đích.
- **`EF-UC10-02` (Manifest sai):** Path tuyệt đối hoặc thành phần `..`/`.part` → `403`; dòng sai/trùng/cha chưa có/size sai → `400`; quá 1024 mục hoặc quá bộ đệm manifest → `413`. Frame vượt 128 KB bị tầng packet từ chối và đóng kết nối.
- **`EF-UC10-03` (Root/metadata có sẵn hoặc busy):** `409`, không ghi đè.
- **`EF-UC10-04` (Lỗi mkdir/lưu metadata giữa chừng):** Rollback cây vừa tạo và metadata theo thứ tự ngược; trả mã lỗi, `500` nếu cleanup thất bại.
- Sai/thiếu token hoặc lỗi xác thực JSON tại handler → `401`; thiếu `path` sau xác thực → `400`. Một file lỗi CRC/mạng ở pha UC08 chỉ hủy file đó.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC10-01` | Tạo toàn bộ thư mục con theo manifest trước, sau đó mới truyền từng file theo FR-3 (FR-4.2). | **Hardcoded** |
| `BR-UC10-02` | Mỗi file/thư mục con được tạo ra bắt buộc có bản ghi quyền riêng trong `permissions.json` (FR-6.2). | **Hardcoded** |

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
| `NFR-A5` | SHOULD | Metadata ghi qua `.tmp` + `fsync` + `rename()` của M2; lỗi lưu hoàn tác RAM; phối hợp rollback đĩa theo mục 5–6. | Fault injection DB/đĩa thật |
| `NFR-A1`, `NFR-A2`, `NFR-A3`, `NFR-B1`, `NFR-D1` | MUST | Từng file dùng 64 KB + CRC32 + `.part`; giữ byte/cấu trúc các mục được hỗ trợ; manifest có giới hạn; lỗi file không rollback cả batch. | `test_tree_roundtrip`, `test_folder_file_failures`, `diff -r`; RSS phải đo riêng |
| `NFR-C1` | MUST | ≥ 5 client đồng thời; dữ liệu thật và cleanup. | `test_five_clients` |

---

#### 10. Đặc tả Dữ liệu & Wire Schema

- Request `FSP_MSG_EVENT_REQ` event `FOLDER_UPLOAD_REQ`; TSV dùng tab thật:
  ```text
  {"token":"...","path":"/home/an/BaoCao"}
  d	chuong1
  f	chuong1/bai1.pdf	102400
  d	chuong2
  ```
- Root không nằm trong TSV. `d` có 2 cột; `f` có 3 cột; không có `dest_dir`, `root_name` hoặc mảng JSON `dirs/files`.
- Response: `{"status":201,"dirs":3}` (root + 2 thư mục con).
- Request chỉ có JSON, không có TSV cũng hợp lệ: tạo root rỗng (`dirs:1`). Lỗi: `FSP_MSG_ERROR_RESP`, JSON `status,error`.

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI

- EN mặc định, VI tùy chọn qua `fsp_i18n`; worker mạng trong `client_net`, cập nhật GTK qua `g_idle_add()`. Giữ thông báo wire của server, dịch phần hiển thị phía client.
- Hàng đợi truyền ghép tiến trình và kết quả theo `req_id`; chuẩn bị manifest/truyền file ở luồng mạng. Không tự retry lệnh ghi hoặc truyền file khi mất mạng.
- CLI: `putdir <local_dir> <remote_dir>`. Xem [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) cho Mode 2: chỉ retry các lệnh đọc được cho phép, không retry ghi/truyền file.

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp

- Lưu cấu trúc thật tại `./storage/server_root/...` và cập nhật hàng loạt bản ghi trong `storage/permissions.json`.

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)

- **`AC-UC10-01` (SRS §9):** Upload thư mục 3 cấp gồm 20 file → cấu trúc thư mục và nội dung cả 20 file giống hệt bản gốc; tất cả 20 file và thư mục con đều có bản ghi quyền trong `permissions.json`.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)

- **`PROBE-UC10-01`:** TSV `f⇥../../outside.txt⇥1` → `403`, không tạo ngoài sandbox.
- **`PROBE-UC10-02`:** Hoàn tất cây rồi kiểm tra metadata của từng file/dir và quyền user khác.
- [test_folder_transfer.c](../../tests/test_folder_transfer.c): `test_manifest_parser`, `test_tree_roundtrip`, `test_phase_one_rollback`, `test_folder_file_failures`, `test_manifest_bounds`, `test_five_clients`. Lỗi DB thật qua `permissions.json.tmp` và lỗi NAME_MAX kiểm tra cleanup đĩa + metadata.

##### 14.1. Căn cứ đồng bộ Đợt 1

- Baseline `48b1af8`; [fsp_transfer.c](../../src/server/fsp_transfer.c), [test_folder_transfer.c](../../tests/test_folder_transfer.c) (`test_phase_one_rollback`). Các tên test là bằng chứng truy vết hiện có; kết quả chạy được ghi riêng khi kiểm chứng.
- Giữ `v1.5 As-Built — 28 NFR`. Bảng `14.2 Red-Team Sign-off` thuộc Đợt 2 sau GATE 1 theo [WBS §6](../WBS.md).
