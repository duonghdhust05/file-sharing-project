# Đặc tả chi tiết các Use Case (`docs/uc-details` — Baseline v1.0 → Lộ trình v2.0)

Thư mục này chứa bản đặc tả chi tiết **14 mục + biểu đồ Mermaid + tích hợp 28 NFR chính thức** cho toàn bộ **13 Use Case chính thức** của dự án, đối chiếu với [SRS.md](../pdf-document/SRS.md) v3.2, [SDD.md](../pdf-document/SDD.md) v2.1, [NFR-CHECKLIST.md](NFR-CHECKLIST.md), [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md), [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md) và [FSPProtocol.h](../../include/common/FSPProtocol.h).

> * Theo dõi tiến độ nghiệm thu tổng thể tại: [UC-CHECKLIST.md](UC-CHECKLIST.md)
> * Tài liệu NFR đã chốt (20 Core MUST + 8 Bổ trợ SHOULD = 28 NFR): [NFR-CHECKLIST.md](NFR-CHECKLIST.md)
> * Kế hoạch điều phối 2 đợt cho 4 thành viên: [WBS.md §6](../WBS.md#6-kế-hoạch-điều-phối-2-đợt-đồng-bộ-tài-liệu--phản-biện-chéo-chốt-dự-án)

---

## 1. Danh sách 13 Use Case & Bảng Phân công 2 Đợt

| Mã | Tên Use Case | R | Ưu tiên | Đợt 1 — Đồng bộ `src/` | Đợt 2 — Red-Team | Trạng thái (`Đ1` / `Đ2`) | Tài liệu |
|:-:|:---|:-:|:-:|:-:|:-:|:-:|:---|
| UC01 | Đăng ký tài khoản | R1 | MUST | M2 (Hiếu) | M3 (Minh Dương) | `[x]` / `[ ]` | [UC01-dang-ky-tai-khoan.md](UC01-dang-ky-tai-khoan.md) |
| UC02 | Đăng nhập | R1 | MUST | M2 (Hiếu) | M3 (Minh Dương) | `[x]` / `[ ]` | [UC02-dang-nhap.md](UC02-dang-nhap.md) |
| UC03 | Đăng xuất | R1 | MUST | M2 (Hiếu) | M3 (Minh Dương) | `[x]` / `[ ]` | [UC03-dang-xuat.md](UC03-dang-xuat.md) |
| UC04 | Liệt kê nội dung thư mục (`ls`) | R2 | MUST | M3 (Minh Dương) | M2 (Hiếu) | `[ ]` / `[ ]` | [UC04-liet-ke-thu-muc.md](UC04-liet-ke-thu-muc.md) |
| UC05 | Đổi thư mục hiện tại (`cd`, `pwd`) | R2 | MUST | M3 (Minh Dương) | M2 (Hiếu) | `[ ]` / `[ ]` | [UC05-doi-thu-muc-hien-tai.md](UC05-doi-thu-muc-hien-tai.md) |
| UC06 | Tạo thư mục (`mkdir`) | R2 | MUST | M3 (Minh Dương) | M2 (Hiếu) | `[ ]` / `[ ]` | [UC06-tao-thu-muc.md](UC06-tao-thu-muc.md) |
| UC07 | Xóa (`rm`) / Đổi tên (`mv`) | R2 | SHOULD | M3 (Minh Dương) | M2 (Hiếu) | `[ ]` / `[ ]` | [UC07-xoa-doi-ten.md](UC07-xoa-doi-ten.md) |
| UC08 | Upload một file | R3 | MUST | M1 (Nguyên) | M3 (Minh Dương) | `[ ]` / `[ ]` | [UC08-upload-file.md](UC08-upload-file.md) |
| UC09 | Download một file | R3 | MUST | M1 (Nguyên) | M3 (Minh Dương) | `[ ]` / `[ ]` | [UC09-download-file.md](UC09-download-file.md) |
| UC10 | Upload cả thư mục | R4 | MUST | M3 (Minh Dương) | M1 (Nguyên) | `[ ]` / `[ ]` | [UC10-upload-thu-muc.md](UC10-upload-thu-muc.md) |
| UC11 | Download cả thư mục | R4 | MUST | M3 (Minh Dương) | M1 (Nguyên) | `[ ]` / `[ ]` | [UC11-download-thu-muc.md](UC11-download-thu-muc.md) |
| UC12 | Tìm kiếm file theo tên + tải từ kết quả | R5 | MUST | M3 (Minh Dương) | M2 (Hiếu) | `[ ]` / `[ ]` | [UC12-tim-kiem-file.md](UC12-tim-kiem-file.md) |
| UC13 | Xem / đặt quyền và mức chia sẻ | R6 | MUST | M2 (Hiếu) | M3 (Minh Dương) | `[x]` / `[ ]` | [UC13-phan-quyen-chia-se.md](UC13-phan-quyen-chia-se.md) |

*(Ghi chú: M4 — Hà Đức Dương phụ trách phản biện E2E Client SDK / CLI / GTK GUI / Failover Mode 2 trên toàn bộ `UC01`–`UC13` ở Đợt 2; với `UC08`–`UC09`, M1 đồng bộ tầng truyền tải theo `src/server/fsp_transfer.c` + `src/common/fsp_packet.c` và M3 + M4 phản biện chéo VFS/GUI.)*

---

## 2. Quy chuẩn Nâng cấp mỗi file `UC01`–`UC13` (`v1.0 → v2.0`)

### A. Checklist Đợt 1 — Đồng bộ theo `src/` mới nhất (`As-Built Sync`)
Trước khi đánh dấu `[x]` cột `Đ1` cho một file `UCxx`:
1. **Sửa sạch lỗi chính tả/cú pháp cũ:** rà và sửa toàn bộ dấu `.` bị thay nhầm cho dấu `(` (VD: `.Account Registration)`, `SHA-256.salt + password)`, `g_idle_add.)`).
2. **Cập nhật Header:** đổi `v1.0 Baseline — 27 NFR` → `v1.5 As-Built — 28 NFR` (sau Đợt 2 đổi thành `v2.0 Hardened`), xác nhận link `[SRS.md](../pdf-document/SRS.md)`, `[FSPProtocol.h](../../include/common/FSPProtocol.h)`, `[AGENTS.md](../../AGENTS.md)` hợp lệ.
3. **Khớp 100% mã nguồn thật (`src/` & `include/`):**
   * Đúng tên hàm C thực tế (`fsp_vfs_normalize_virtual`, `fsp_perm_update`, `fsp_session_create`, `fsp_client_*`...).
   * Đúng Wire JSON/TSV và mã trạng thái thực tế (`200`, `201`, `400`, `401`, `403`, `404`, `409`, `413`, `500`).
   * Đúng ràng buộc Wave 2 + [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) + [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md).
   * Cập nhật mục `11` (Giao diện GTK & CLI): phản ánh đúng đa ngôn ngữ EN mặc định / VI tùy chọn qua `fsp_i18n` và nút khóa `busy`/`req_id`.
4. **Chạy cổng kiểm chứng:** `python3 scripts/check_docs_governance.py` báo `PASSED`.

### B. Bộ 7 Trục Đối Kháng bắt buộc cho Đợt 2 (`Red-Team Cross-Review`)
Người phản biện chéo kiểm tra **đủ 7 trục** sau trên từng UC được giao và đối chiếu với `src/` + `tests/`:
1. **Trục 1 — Đầu vào & Biên (`400`/`413`):** rỗng, khoảng trắng đầu/cuối, độ dài biên (`511`/`512`/`128`/`129`), ký tự điều khiển `\0`/`\n`/`\t`, JSON dị dạng/tràn buffer, path tương đối/`//`/`trailing /`.
2. **Trục 2 — Xác thực & Phiên (`401`/`409`):** thiếu token, token giả/hết TTL 30p/đã logout, đánh tráo token của socket khác (`ctx->token` mismatch), vượt trần PA1 8 phiên/user (`409`), đứt TCP đột ngột.
3. **Trục 3 — Phân quyền & Sandbox (`403`/`404`):** đủ 7 bước `0–6` của `fsp_can_access`, `PRIVATE + 0666`, Strict Owner Authority, `../` & symlink `O_NOFOLLOW`, Zero-Leak (không lộ sự tồn tại qua `404` vs `403`, `DIR_LIST`, `SEARCH`, `FOLDER_DOWNLOAD`), đệ quy không leo thang quyền file của user khác.
4. **Trục 4 — Đa người dùng & Đồng thời (Race/TOCTOU):** 2 tab cùng user thao tác song song (Lost Update), 2 user tranh chấp cùng đích (`upload` đụng `upload`/`rm`/`mv` `409`, quyền đổi giữa lúc đang truyền file lớn, `rm` thư mục khi phiên khác đang `cd` bên trong).
5. **Trục 5 — Sự cố, Failover & Lưu trữ (`NFR-A3/A5/D1/D4`):** sập mạng giữa chunk (`.part` sạch), lỗi ghi `.tmp` (rollback RAM + đĩa), Primary chết → Standby (`--backup`, read-only retry vs write fail-closed), khóa split-brain `storage/.fsp_server.lock`.
6. **Trục 6 — Đặc thù Hệ điều hành:** NTFS/WSL2 không phân biệt hoa/thường (`Alice` vs `alice`), file `0 byte` & `500 MB` (RSS O(1)), lỗi đĩa/quyền local.
7. **Trục 7 — UI/CLI & i18n (`NFR-F1..F4`):** chống double-click (`req_id`/`busy`), giữ GTK mượt khi truyền lớn, chuỗi lỗi đồng nhất 100% EN/VI, tránh state cũ/buffer trùng trên dialog.

### C. Khung Bảng Ký duyệt Red-Team chuẩn (dán vào cuối Mục 14 mỗi file `UCxx` ở Đợt 2)

```markdown
##### 14.2. Nhật ký Phản biện Chéo & Phân loại (Red-Team Sign-off — UC v2.0)
* **Người đồng bộ (Đợt 1):** <Tên — M?> · **Người phản biện (Đợt 2):** <Tên — M?> · **Ngày chốt:** YYYY-MM-DD

| Mã kịch bản | Trục (1–7) | Tình huống đối kháng cụ thể | Hành vi `src/` hiện tại | Triage (`[A]`/`[B]`/`[C]`) | Bằng chứng (`EF-UCxx` / `@covers` / ADR) |
| :--- | :-: | :--- | :--- | :-: | :--- |
| `RT-UCxx-01` | 2 | <Mô tả tình huống> | <Đang trả mã gì / bug gì> | `[A]` / `[B]` / `[C]` | <Tên hàm test / mục `EF` / ADR> |
```

> **Ý nghĩa nhãn Triage:** `[A]` = Lỗ hổng thật cần sửa ngay theo TDD trước Gate 2 · `[B]` = Code đã chặn đúng, chỉ cần bổ sung luồng `AF`/`EF` + test hồi quy · `[C]` = Ngoài phạm vi đồ án, ghi vào `SRS §5.3` / ADR (không mở rộng code).
