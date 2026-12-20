### [UC12] Tìm kiếm file theo tên và tải từ kết quả

> **Trạng thái:** `v1.5 As-Built — 28 NFR`
>
> **Phân hệ trực thuộc:** `M3 — Tìm kiếm (Search) & M2 — Phân quyền (Permission)`
>
> **Yêu cầu gốc:** `R5 (File Search)` · **Ưu tiên:** `MUST`
>
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (UC12 §3.3, FR-5.1–5.5, FR-6.1, FR-7.5), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC12`: **Tìm kiếm file theo tên + tải từ kết quả** |
| **Sự kiện FSP** | `SEARCH_QUERY` (`FSP_EV_SEARCH_QUERY`) + include `UC09` |
| **Mức ưu tiên** | `MUST` |
| **Module / File C hiện thực** | `fsp_search.c` (handle_search, search_by_name, walk_files); `fsp_perm.c`; client: `src/client_api/`, `src/client_gui/` |
| **Tác nhân chính** | Người dùng (`User`), Quản trị viên (`Admin`) |

##### 1.1. Mục đích Thực chất

- Cho phép người dùng tìm nhanh file theo chuỗi con tên file trên toàn kho server chỉ với 1 yêu cầu `SEARCH_QUERY` (khác FileZilla phải duyệt `LIST` đệ quy), đồng thời **lọc kết quả theo quyền** bằng cách chỉ trả về các file người dùng có quyền `READ`.

##### 1.2. Tính năng Cốt lõi

- Tìm theo chuỗi con trong tên file, không phân biệt hoa thường (FR-5.1).
- Lọc thêm theo đuôi file, ví dụ `.pdf` (FR-5.2 — SHOULD).
- Lọc mọi kết quả qua `fsp_can_access(user, file_path, READ)` (FR-5.3).
- Trả về đường dẫn ảo đầy đủ, kích thước, chủ sở hữu để client gọi `UC09` tải trực tiếp (FR-5.4); giới hạn tối đa **100 kết quả** (SRS §3.3).

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền

- **Include:** `UC09` (Download một file) khi người dùng chọn dòng kết quả và bấm Download.
- **Permission:** Tận dụng thiết kế không kiểm tra dây chuyền thư mục cha (SRS §4 FR-6) giúp người dùng tìm và tải được file chia sẻ dù thư mục cha là `PRIVATE`.

```mermaid
flowchart LR
    UC12["UC12 Tìm kiếm file\n(SEARCH_QUERY)"] -->|"Lọc 100% qua fsp_can_access(READ)"| RES["Tối đa 100 kết quả (đường dẫn ảo đầy đủ)"]
    RES -->|"include (bấm Download mục đã chọn)"| UC09["UC09 Download một file"]
```

---

#### 2. Tác nhân & Ma trận Quyền

| Hành động | Đối tượng | Ai được phép | Điều kiện (`fsp_can_access`) | Ràng buộc cấm |
| :--- | :--- | :--- | :--- | :--- |
| `SEARCH_QUERY` | Toàn bộ kho `./storage/server_root` | `User`, `Admin` | Chỉ giữ file đạt `fsp_can_access(user, path, FSP_ACCESS_READ)` | File không có quyền `READ` **không bao giờ xuất hiện** trong kết quả |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt

- **Preconditions:** Đã đăng nhập (`token` hợp lệ).
- **Trigger:** Bấm nút **[Tìm kiếm]** trên Màn hình chính (SRS §6.2) → nhập từ khóa (và đuôi file nếu muốn) → bấm **[Tìm]**.

---

#### 4. Điều kiện Hậu nghiệm

- **Success:** Tối đa 100 file khớp tên/đuôi và có READ. Mỗi dòng có path ảo đầy đủ, size, owner dạng username (fallback ID số nếu thiếu bản ghi user).
- **Empty:** Không khớp hoặc chỉ khớp file không có READ → `{"status":200,"count":0}` với TSV rỗng, không phải mảng JSON `[]`.
- Download từ kết quả dùng UC09, kiểm tra quyền lại; kết quả tìm không cấp quyền hoặc giữ chỗ cho file.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

- `search_by_name()` giữ `fsp_vfs_lock` khi duyệt; khóa lồng theo `fsp_vfs_lock → g_perm_lock → g_user_lock`. Nhả VFS trước serialize username và trước gửi socket.
- Root được resolve qua `vfs_resolve()`/`fsp_vfs_normalize_virtual()`; duyệt FD bằng `fstatat(AT_SYMLINK_NOFOLLOW)` và `openat(O_DIRECTORY | O_NOFOLLOW)`.
- Bỏ symlink, `.part`, file đặc biệt, tên có ký tự điều khiển. Không đọc nội dung file. Duyệt qua cả thư mục PRIVATE để tìm file con được chia sẻ, theo quy tắc không kiểm tra chuỗi cha của SRS FR-6.

```mermaid
stateDiagram-v2
    [*] --> AUTH: SEARCH_QUERY
    AUTH --> ERROR: JSON sai 400 hoặc token sai 401
    AUTH --> WALK: Hợp lệ
    WALK --> FILTER: Khớp tên và ext
    FILTER --> WALK: Không có READ thì bỏ
    FILTER --> RESULTS: Tối đa 100 mục sau lọc
    RESULTS --> [*]: Nhả VFS; 200 count + TSV
```

---

#### 6. Luồng Sự kiện Chính (Happy Path)

1. Client gửi `SEARCH_QUERY {token,keyword,ext}`; `ext` tùy chọn. `handle_search()` kiểm tra JSON một dòng, phiên/user và token khớp socket đã gắn.
2. `search_by_name()` duyệt từ `/` dưới khóa VFS, không theo symlink; không kiểm tra READ chuỗi thư mục cha.
3. Khớp substring trong basename, fold ASCII `A–Z`; UTF-8 ngoài ASCII đối chiếu byte, không Unicode case-fold. `keyword` rỗng hoặc có ký tự điều khiển → `400`.
4. `ext` so khớp suffix không phân biệt ASCII hoa/thường: `pdf` hoặc `.pdf`, hỗ trợ `.tar.gz`; ext rỗng/bỏ qua không lọc đuôi. Không regex.
5. Mỗi regular file khớp phải có `fsp_can_access(user_id,path,READ)` và metadata. Chỉ tính vào giới hạn 100 sau lọc; không xuất tên/path file PRIVATE của user khác.
6. Nhả VFS, đổi `owner_id` sang username bằng `resolve_owner_name()` (fallback ID số); gửi JSON `status,count` + TSV `path,size,owner`.
7. Người dùng chọn kết quả và Download → UC09 kiểm tra lại quyền trên path đó.

```mermaid
flowchart TD
    A["Duyệt từ root, bỏ symlink và part"] --> B{"Tên và ext khớp?"}
    B -- Không --> SKIP["Bỏ qua"]
    B -- Có --> C{"READ file?"}
    C -- Không --> SKIP
    C -- Có --> D["Thêm path,size,owner_id; tối đa 100"]
    D --> E["Nhả VFS; resolve username"]
    E --> F["200 count + TSV"]
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)

- **`AF-UC12-01` (Tìm kiếm không chỉ định đuôi file):** `ext` để trống → tìm mọi file có tên chứa `keyword` và có quyền `READ`.

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)

- **`EF-UC12-01` (Token sai):** Thiếu/giả/hết hạn/đã logout hoặc token không khớp socket → `401`. JSON dị dạng, NUL nhúng hoặc dòng TSV thừa → `400` trước xác thực.
- **`EF-UC12-02` (Chỉ khớp file PRIVATE của user khác):** `200,count:0`, TSV rỗng; không lộ tên/path/owner của file bị lọc.
- **`EF-UC12-03` (Regex — WON'T):** Ký tự regex chỉ là ký tự substring thường.
- Keyword rỗng, quá dài, có ký tự điều khiển hoặc ext sai kiểu → `400`. Lỗi đường dẫn khi duyệt/tràn buffer trả lỗi tương ứng `403/404/413/500`, không gửi kết quả một phần.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC12-01` | Tìm theo chuỗi con không phân biệt hoa thường (FR-5.1), không dùng regex (FR-5.5 WON'T). | **Hardcoded** |
| `BR-UC12-02` | Bắt buộc lọc qua `fsp_can_access(..., READ)` (FR-5.3). | **Hardcoded** |
| `BR-UC12-03` | Giới hạn tối đa **100 kết quả** trên một truy vấn (SRS §3.3). | **Hardcoded** (`max = 100`) |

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
| `NFR-E2`, `NFR-E4` | MUST / SHOULD | Lọc READ trước giới hạn 100; owner username; chặn keyword rỗng/ký tự điều khiển và JSON chứa NUL. | `test_matching_and_permissions`, `test_tokens_and_bad_requests` |

---

#### 10. Đặc tả Dữ liệu & Wire Schema

- Request `SEARCH_QUERY`: `{"token":"...","keyword":"baocao","ext":".pdf"}`.
- Response JSON dòng đầu + TSV:
  ```text
  {"status":200,"count":1}
  /home/an/BaoCao/baocao_v1.pdf	1258291	an
  ```
- TSV có 3 cột `path⇥size⇥owner`. Owner là username; fallback chuỗi ID số nếu không tra được user. Không có trường JSON `results`.
- Response không có kết quả: `{"status":200,"count":0}` + TSV rỗng. Lỗi: `FSP_MSG_ERROR_RESP`, JSON `status,error`.

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI

- EN mặc định, VI tùy chọn qua `fsp_i18n`; worker mạng trong `client_net`, cập nhật GTK qua `g_idle_add()`. Giữ thông báo wire của server, dịch phần hiển thị phía client.
- `gui_dialogs.c` dùng `search_req_id` để khóa nút tìm, nhận đúng response; bảng path/size/owner và nút Download mục đã chọn. Download kiểm tra lại quyền bằng UC09.
- CLI: `find <keyword> [ext]`. Xem [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) cho Mode 2: chỉ retry các lệnh đọc được cho phép, không retry ghi/truyền file.

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp

- [fsp_search.c](../../src/server/fsp_search.c): `handle_search()` → `search_by_name(user_id,keyword,ext,results,limit,out_count)` → `walk_files()`; kiểm tra trực tiếp `fsp_can_access()` của M2.
- Chỉ đọc metadata/thuộc tính filesystem, không đọc nội dung hoặc lưu chỉ mục. Log client không được suy ra tên file bị lọc.

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)

- **`AC-UC12-01`:** File được chia sẻ READ tìm thấy và tải được; user không có READ nhận `count:0`/TSV rỗng. File PUBLIC/SHARED có thể tìm được dù cha PRIVATE.
- **`AC-UC12-02`:** `ext=".pdf"` hoặc `"pdf"` chỉ nhận suffix PDF, không nhận `notpdf`.
- Owner trên wire là username; PRIVATE + 0666 vẫn không lộ. Tối đa 100 kết quả sau lọc quyền.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)

- **`PROBE-UC12-01` (Private File Leakage):** User A có file `secret_baocao.pdf` mức `PRIVATE` (dù `perm = 0666`); User B tìm `"secret"` → kết quả trả `count:0` và TSV rỗng.
- **`PROBE-UC12-02` (Result Cap):** Tạo 150 file khớp từ khóa → kết quả trả về đúng tối đa 100 mục, không tràn bộ đệm.

##### 14.1. Căn cứ đồng bộ Đợt 1

- Baseline `48b1af8`; [fsp_search.c](../../src/server/fsp_search.c), [test_search.c](../../tests/test_search.c) (`test_matching_and_permissions`). Các tên test là bằng chứng truy vết hiện có; kết quả chạy được ghi riêng khi kiểm chứng.
- Giữ `v1.5 As-Built — 28 NFR`. Bảng `14.2 Red-Team Sign-off` thuộc Đợt 2 sau GATE 1 theo [WBS §6](../WBS.md).
