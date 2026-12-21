### [UC13] Xem / đặt quyền và mức chia sẻ (Permissions & Sharing Management)

> **Trạng thái:** `v1.6 As-Built — 28 NFR` (đồng bộ theo `src/`, [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md) & giao diện Phân quyền kiểu Google Drive)  
> **Phân hệ trực thuộc:** `M2 — Quản lý người dùng, Phiên & Phân quyền (Auth & Permissions)`  
> **Yêu cầu gốc:** `R6 (Permission Management — similar to Linux)` · **Ưu tiên:** `MUST`  
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (UC13 §3.3, FR-6.1–6.7, FR-7.6), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC13`: **Xem / đặt quyền và mức chia sẻ** |
| **Sự kiện FSP** | `PERM_GET` (`FSP_EV_PERM_GET`), `PERM_SET` (`FSP_EV_PERM_SET`) |
| **Mức ưu tiên** | `MUST` |
| **Module / File C thực tế** | `fsp_auth_handler.c` (`handle_perm_get`, `handle_perm_set`), `fsp_perm.c` (`fsp_can_access`, `fsp_perm_get_meta`, `fsp_perm_update`), `fsp_vfs.c` (`fsp_vfs_normalize_virtual`), `gui_dialogs.c` |
| **Tác nhân chính** | Người dùng (`User`: chủ sở hữu hoặc có quyền `SHARE`) |

##### 1.1. Mục đích Thực chất
- Kết hợp mô hình phân quyền 9 bit kiểu Linux (`r`/`w`/`s` cho Chủ / Nhóm / Người khác) với 3 mức chia sẻ (`PRIVATE`, `SHARED`, `PUBLIC`) và danh sách chia sẻ đích danh (`share_list`), cho phép chủ sở hữu kiểm soát chính xác ai được xem, sửa hoặc chia sẻ tiếp tài nguyên.

##### 1.2. Tính năng Cốt lõi
- `PERM_GET`: Đọc chủ sở hữu, nhóm, 9 bit quyền (`r=4, w=2, s=1`), mức chia sẻ và `share_list` (hiển thị theo `username`).
- `PERM_SET`: Cập nhật `perm`, `level`, thêm/xóa **một** `username` mỗi yêu cầu (`grant_user` / `revoke_user`), nguyên tử qua `fsp_perm_update()` (1 khóa `g_perm_lock` + 1 lần ghi đĩa + rollback, chuẩn hóa đường dẫn ảo `fsp_vfs_normalize_virtual()`, ràng buộc `ctx->token`, trần 32 mục ACL trả `413 Payload Too Large` — [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md)).
- Hỗ trợ tùy chọn **đệ quy (`recursive`)** trên thư mục để áp dụng quyền/chia sẻ cho các mục con mà actor thực sự có quyền `SHARE` (kể cả gốc `"/"`, chặn leo thang quyền sang tệp của user khác — FR-6.4).
- Lưu bền vững vào `storage/permissions.json` (FR-6.5).

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền
- **Upstream:** Phiên đăng nhập (`UC02`), bản ghi quyền được tạo từ `UC01`, `UC06`, `UC08`, `UC10`.
- **Downstream:** Quyết định trực tiếp kết quả cho phép/từ chối của mọi thao tác trong `UC04`–`UC12`.

---

#### 2. Tác nhân & Ma trận Quyền

**Thuật toán kiểm tra quyền `fsp_can_access(user_id, path, access)` (7 bước, 0–6 trong SRS §4 FR-6):**

| Bước | Điều kiện | Kết quả |
|:-:|:---|:---|
| 0 | Đường dẫn chưa có bản ghi quyền, `user_id == 0` (`system`), hoặc user không tồn tại | **Từ chối** |
| 1 | Người dùng là chủ sở hữu (`owner`) | `READ`, `SHARE`: luôn cho phép · `WRITE`: theo bit `w` của bộ **Chủ** |
| 2 | `level = PRIVATE` | **Từ chối** (bỏ qua mọi bit Nhóm / Người khác) |
| 3 | Cùng nhóm với chủ sở hữu (`group_id != 0`) **và** bit tương ứng của bộ **Nhóm** bật | **Cho phép** |
| 4 | `level = PUBLIC` **và** `action = READ` | **Cho phép** |
| 5 | `level = SHARED` **và** người dùng có trong `share_list` với quyền tương ứng | **Cho phép** |
| 6 | Mọi trường hợp còn lại | **Từ chối** (`403`) |

> **Lưu ý:** Bộ bit **Người khác** không được dùng để cấp quyền; người ngoài nhóm chỉ truy cập qua `PUBLIC` (chỉ đọc) hoặc qua `share_list`. **Strict Owner Authority:** chỉ chủ sở hữu (`owner`) mới được đổi `perm_bits` và `sharing_level`; người có quyền `SHARE` qua Group/ACL chỉ được quản lý `share_list`.
>
> **Thứ tự trong mã:** `fsp_can_access` kiểm tra bản ghi đường dẫn và `user_id != 0` trước tiên, còn việc user có tồn tại được kiểm tra sau bước 1 và 2. Kết quả không đổi với yêu cầu qua mạng, vì các handler đã từ chối user không tồn tại bằng `401` trước đó.

```mermaid
flowchart TD
    S0["Bước 0: Có bản ghi path & user hợp lệ?"] -- "Không" --> DENY["Từ chối (403)"]
    S0 -- "Có" --> S1{"Bước 1: user là owner?"}
    S1 -- "Có" --> S1A{"READ/SHARE hoặc (WRITE & bit 0200)?"}
    S1A -- "Đúng" --> ALLOW["Cho phép"]
    S1A -- "Sai" --> DENY
    S1 -- "Không" --> S2{"Bước 2: level == PRIVATE?"}
    S2 -- "Có (bỏ qua 0666)" --> DENY
    S2 -- "Không" --> S3{"Bước 3: Cùng group & bit Nhóm bật?"}
    S3 -- "Có" --> ALLOW
    S3 -- "Không" --> S4{"Bước 4: level == PUBLIC & action == READ?"}
    S4 -- "Có" --> ALLOW
    S4 -- "Không" --> S5{"Bước 5: level == SHARED & có trong share_list?"}
    S5 -- "Có" --> ALLOW
    S5 -- "Không (Bước 6)" --> DENY
```

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt
- **Preconditions:** Đã đăng nhập (`token` hợp lệ); đối tượng tồn tại trên server; với `PERM_SET`, người dùng phải có quyền `SHARE` (`fsp_can_access(user_id, path, FSP_ACCESS_SHARE)`); với `PERM_GET`, cần `READ` hoặc `SHARE`.
- **Trigger:** Chuột phải vào file/thư mục ở ngăn Remote → **Quyền…** hoặc bấm nút **[Quyền]** trên thanh công cụ (SRS §6.2).

---

#### 4. Điều kiện Hậu nghiệm
- **Success Guarantees:**
  - `perm`, `level`, `share_list` mới được lưu bền vững vào `storage/permissions.json` (tồn tại sau khi restart server — FR-6.5).
  - Nếu `recursive = true` trên thư mục, các mục con mà người gọi có quyền `SHARE` được cập nhật trong cùng một lần khóa và một lần ghi đĩa (FR-6.4). Mục không có quyền `SHARE` bị bỏ qua, phản hồi không báo số mục bị bỏ qua.
  - Khi đệ quy, danh sách chia sẻ của thư mục gốc **thay thế** toàn bộ danh sách của từng mục con được cập nhật; `perm` và `level` chỉ đổi nếu có trong yêu cầu.
  - Ngăn Remote cập nhật cột Quyền và Mức chia sẻ.
- **Failure Guarantees:** Thiếu quyền, `username` không tồn tại, danh sách đầy (`413`) hoặc lỗi ghi đĩa (`500`) đều không để lại thay đổi nào; `fsp_perm_update` khôi phục toàn bộ dữ liệu trong RAM.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

```mermaid
stateDiagram-v2
    [*] --> GET_PERM: PERM_GET
    GET_PERM --> DIALOG_OPEN: Trả 200 OK (owner, perm, level, share_list)
    DIALOG_OPEN --> SET_PERM: Người dùng sửa & bấm Lưu (PERM_SET)
    SET_PERM --> REJECT_400: Trường không hợp lệ
    SET_PERM --> REJECT_403: Không có quyền SHARE / Ngoài sandbox
    SET_PERM --> REJECT_404: Path hoặc grant_user/revoke_user không tồn tại
    SET_PERM --> SAVING: Khóa g_perm_lock, cập nhật (+ đệ quy nếu chọn)
    SAVING --> REJECT_413: Thêm mục chia sẻ thứ 33 (rollback)
    SAVING --> ERROR_500: Lỗi ghi đĩa (rollback)
    SAVING --> [*]: Lưu storage/permissions.json -> Trả 200 OK
```

---

#### 6. Luồng Sự kiện Chính (Happy Path)
- **Bước 1 (Client UI):** Người dùng chọn file/thư mục ở ngăn Remote và mở **Quyền…**.
- **Bước 2 (Client Net):** Gửi `PERM_GET` kèm `token` và `path`.
- **Bước 3 (Server Perm):** Xác thực `token` (khớp `ctx->token`), chuẩn hóa `path` bằng `fsp_vfs_normalize_virtual()` theo `cwd` của phiên (chỉ xử lý chuỗi, không truy cập đĩa), lấy bản ghi bằng `fsp_perm_get_meta`, kiểm tra quyền `READ` hoặc `SHARE`, đổi `user_id` sang `username` và trả `200 OK`.
- **Bước 4 (Client UI):** Mở **Hộp thoại phân quyền kiểu Google Drive** (SRS §6.3, FR-7.6) với 3 mức `Riêng tư`/`Chia sẻ`/`Công khai` kèm nhãn mô tả động, checkbox `Bảo vệ chỉ đọc` (Owner-only bits `0600`/`0700` hoặc `0400`/`0500`, xóa sạch `0077` chống lộ quyền nhóm), khung `Chia sẻ đích danh` (chỉ hiện khi chọn `Chia sẻ`) dùng dropdown vai trò (`Viewer (Read)` / `Editor (Read & Write)`), và checkbox *"Áp dụng cho toàn bộ bên trong thư mục"* (mặc định bật cho thư mục).
- **Bước 5 (Client Net):** Bấm **[ Lưu ]** → gửi `PERM_SET` với `perm_bits`, `level`, `recursive`. Bấm **[ Thêm ]** trong danh sách chia sẻ gửi **ngay** yêu cầu nguyên tử `fsp_client_grant_perm_ex` (đồng thời đặt `level="SHARED"`, cập nhật `perm_bits` Owner-only, cấp `grant_user` + `grant_mask`, kèm `recursive`), không cần bấm Lưu trước. Bấm **[ Xóa ]** gửi `revoke_user` ngay.
- **Bước 6 (Server Check):** Theo thứ tự: `token` (`401`) → `path` (`400`/`403`) → có bản ghi quyền (`404`) → quyền `SHARE` (`403`) → giá trị các trường (`400`) → `grant_user`/`revoke_user` tồn tại (`404`).
- **Bước 7 (Server Save):** `fsp_perm_update()` giữ `g_perm_lock` một lần, kiểm tra lại quyền `SHARE`, áp dụng grant → revoke → `perm` → `level` → đệ quy, rồi ghi `storage/permissions.json` một lần (`.tmp` → `fsync` → `rename`). Thứ tự khóa: `g_perm_lock` → `g_user_lock`.
- **Bước 8 (Server & Client):** Trả `200 OK`; client đóng hộp thoại khi Lưu và làm mới ngăn Remote (`UC04`).

```mermaid
sequenceDiagram
    actor Owner as Chủ file / SHARE
    participant UI as GTK UI (Dialog Quyền)
    participant NET as Client Net (pthread)
    participant SRV as Server (Dispatcher)
    participant M2 as Permission (M2)
    participant DISK as permissions.json

    Owner->>UI: Chuột phải mục Remote -> Quyền...
    UI->>NET: PERM_GET path
    NET->>SRV: Frame [PERM_GET] {token, path}
    SRV->>M2: fsp_vfs_normalize_virtual() + fsp_perm_get_meta() + kiểm tra READ hoặc SHARE
    SRV-->>NET: EVENT_RESP 200 {owner, perm, sharing_level, ...} + dòng username/mask
    NET-->>UI: g_idle_add() mở Hộp thoại phân quyền
    Owner->>UI: Sửa quyền rồi bấm Lưu, hoặc thêm/xóa một người
    UI->>NET: PERM_SET path + các trường thay đổi
    NET->>SRV: Frame [PERM_SET] {...}
    SRV->>M2: fsp_can_access(user_id, path, SHARE)
    alt Thiếu quyền SHARE
        SRV-->>NET: ERROR_RESP 403
    else Username không tồn tại
        SRV-->>NET: ERROR_RESP 404
    else Danh sách đã đủ 32 người
        SRV-->>NET: ERROR_RESP 413
    else Hợp lệ
        SRV->>M2: fsp_perm_update() [Lock g_perm_lock]
        M2->>DISK: Ghi atomic một lần (.tmp -> fsync -> rename)
        SRV-->>NET: EVENT_RESP 200 OK
        NET-->>UI: g_idle_add() đóng dialog & làm mới Remote (UC04)
    end
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)
- **`AF-UC13-01` (Đổi chủ sở hữu và đổi nhóm user — COULD FR-6.6):** Chỉ hỗ trợ qua hàm nội bộ phía server (`fsp_perm_chown` và `fsp_user_set_group`), không phơi qua giao thức `PERM_SET`.
- **`AF-UC13-02` (Đường dẫn tương đối):** `doc.txt`, `./doc.txt`, `BaoCao/` được chuẩn hóa theo `cwd` của phiên trước khi tra quyền.
- **`AF-UC13-03` (Cập nhật người đã có khi danh sách đầy):** Đổi `grant_mask` của người đã có trong 32 mục vẫn trả `200`.

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)
- **`EF-UC13-01` (Không có quyền `SHARE` — 403):** User không phải chủ sở hữu và không có bit/ACL `s` gọi `PERM_SET` → trả `403` (`FSP_STATUS_FORBIDDEN`).
- **`EF-UC13-02` (`grant_user` hoặc `revoke_user` không tồn tại — 404):** Server trả `404` (`FSP_STATUS_NOT_FOUND`), không lưu thay đổi.
- **`EF-UC13-03` (Đường dẫn không có bản ghi quyền — 404 / Vượt ra ngoài gốc ảo — 403 / Rỗng hoặc sai — 400):** Từ chối trước khi đọc/ghi quyền.
- **`EF-UC13-04` (Giá trị trường không hợp lệ — 400):** `perm_bits` ngoài `0`–`0777`, `perm` không phải bát phân, `level` khác `PRIVATE`/`SHARED`/`PUBLIC`, `grant_mask` ngoài 1–7.
- **`EF-UC13-05` (Thêm người thứ 33 — 413):** Trả `413` (`FSP_STATUS_PAYLOAD_TOO_LARGE`), không áp dụng phần nào của yêu cầu.
- **`EF-UC13-06` (Thiếu token hoặc token của socket khác — 401):** Không dùng `ctx->token` thay thế.
- **`EF-UC13-07` (Lỗi ghi đĩa — 500):** Khôi phục toàn bộ quyền, mức chia sẻ và danh sách trong RAM.
- **Giới hạn đã biết:**
  - Server trả `404` khi không có bản ghi và `403` khi có nhưng không đủ quyền, nên người ngoài có thể suy ra một đường dẫn có tồn tại hay không.
  - Socket mới chưa gắn token có thể dùng một token còn hiệu lực bất kỳ (xem `UC02`).
  - `fsync` chỉ áp dụng cho file, không áp dụng cho thư mục cha sau `rename`.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC13-01` | Quyền 9 bit `r=4, w=2, s=1` (`s` thay cho `x` của Linux); `FSP_ACCESS_READ=1, WRITE=2, SHARE=4`. | **Hardcoded** (`FSPProtocol.h`) |
| `BR-UC13-02` | `level = PRIVATE` chặn mọi truy cập từ người khác, bỏ qua bit Nhóm/Người khác (Bước 3 `fsp_can_access`). | **Hardcoded** |
| `BR-UC13-03` | Giao diện nhập theo `username`, server ánh xạ và lưu theo mã user (SRS §4 FR-6). | **Hardcoded** |
| `BR-UC13-04` | Dữ liệu quyền lưu bền vững tại `storage/permissions.json` (FR-6.5). | **Hardcoded** |
| `BR-UC13-05` | Tối đa 32 người trong danh sách chia sẻ của mỗi đường dẫn. | `FSP_MAX_ACL_ENTRIES = 32` |
| `BR-UC13-06` | Đệ quy chỉ sửa mục con mà người gọi có quyền `SHARE` (chống leo thang quyền). | **Hardcoded** |

##### 9.2. Ràng buộc Phi chức năng áp dụng (NFR Integration)
| Mã NFR | Mức | Hiện thực & Mục tiêu cụ thể trong UC13 | Cách kiểm chứng |
|:---|:-:|:---|:---|
| `NFR-A4`, `NFR-C2` | 🟢 MUST | Frame `PERM_GET`/`PERM_SET` 42B; cập nhật quyền đơn lẻ hoặc đệ quy (`recursive=true`) bảo vệ bởi `g_perm_lock`, hoàn tác nếu lỗi. | `test_perm_atomic_update_recursive_share_guard_and_acl_limit`, `test_recursive_perms` |
| `NFR-E1`, `NFR-E2` | 🟢 MUST | `fsp_vfs_normalize_virtual` chặn đường dẫn vượt gốc ảo; thực thi đầy đủ **7 bước `0–6`** của `fsp_can_access` (Strict Owner Authority); bắt buộc `SHARE` khi sửa; `PRIVATE` bit `0666` vẫn từ chối `403`. | Probe 3: `test_permissions`, `test_case_insensitive_username_and_perm_virtual_paths` |
| `NFR-F1`–`F3` | 🟢 MUST | Giao tiếp `PERM_GET`/`PERM_SET` chạy trên `pthread` + `g_idle_add()`; khóa nút Lưu/Thêm/Xóa khi đang chờ; báo lỗi rõ khi `403`/`404`/`413`. | `test_perm_dialog_bit_mapping_and_level`, thử tay trên GTK |
| `NFR-G1`–`G3`, `NFR-H1` | 🟢 MUST | C11 POSIX thuần, 0 memory leak dưới ASan + UBSan. | `ctest` Debug ASan/UBSan |
| `NFR-A5`, `NFR-B3`, `NFR-C3`, `NFR-F4`, `NFR-H2` | 🟡 SHOULD | Lưu `permissions.json` nguyên tử qua `.tmp` + `fsync` + `rename()` (còn nguyên sau restart); phản hồi ≤ 1s; sạch dưới TSan; ghi nhật ký; hỗ trợ CLI `chmod`, `share`, `unshare`, `getperm`. | Restart server → kiểm tra quyền còn nguyên; TSan |

---

#### 10. Đặc tả Dữ liệu & Wire Schema
- **`PERM_GET` — yêu cầu:** `{ "token": "...", "path": "/home/an/BaoCao" }`
- **`PERM_GET` — phản hồi:** một dòng JSON phẳng, tiếp theo là mỗi người được chia sẻ một dòng `username<TAB>mask`:
  ```text
  {"status":200,"owner_id":2,"owner":"an","group_id":2,"perm_bits":480,"perm":"0740","sharing_level":1}
  binh	1
  ```
  `perm_bits` là số thập phân (`480` = `0740`); `sharing_level`: `0` = PRIVATE, `1` = SHARED, `2` = PUBLIC.
- **`PERM_SET` — yêu cầu:** JSON phẳng, không có mảng `share_list`.
  ```json
  {
    "token": "...",
    "path": "/home/an/BaoCao",
    "perm": "0740",
    "level": "SHARED",
    "grant_user": "binh",
    "grant_mask": 1,
    "recursive": true
  }
  ```

  | Trường | Bắt buộc | Ý nghĩa |
  | :--- | :-: | :--- |
  | `token`, `path` | Có | Phiên và đường dẫn ảo (tuyệt đối hoặc tương đối theo `cwd`) |
  | `perm_bits` hoặc `perm` | Không | Số nguyên 0–511 hoặc chuỗi bát phân; nếu có cả hai thì `perm_bits` được dùng |
  | `level` | Không | `PRIVATE`, `SHARED` hoặc `PUBLIC` |
  | `grant_user` + `grant_mask` | Không | Thêm hoặc cập nhật một người; `grant_mask` 1–7 (`READ=1`, `WRITE=2`, `SHARE=4`) |
  | `revoke_user` | Không | Xóa một người; người này không có trong danh sách vẫn trả `200` |
  | `recursive` | Không | Mặc định `false` |

- **`PERM_SET` — phản hồi:** `{ "status": 200 }`, không có số mục đã cập nhật.
- **Mã lỗi:** `400`, `401`, `403`, `404`, `413` (chỉ `PERM_SET`), `500`.
- **Lưu trữ (`storage/permissions.json`, mỗi dòng một JSON):** `{"path", "owner_id", "group_id", "perm_bits", "sharing_level", "acl"}`, trong đó `acl` là chuỗi `"uid:mask,uid:mask"`.

```mermaid
erDiagram
    PATH_META ||--o{ ACL_ENTRY : "co danh sach share_list (<= 32)"
    USER ||--o{ ACL_ENTRY : "duoc cap mask r/w/s"
    USER ||--o{ PATH_META : "so huu (owner_id)"
    PATH_META {
        string path "/home/an/BaoCao"
        uint32 owner_id "Chu so huu"
        uint32 group_id "Nhom"
        uint16 perm_bits "9-bit rwsrwsrws"
        int sharing_level "0 PRIVATE, 1 SHARED, 2 PUBLIC"
    }
    ACL_ENTRY {
        uint32 user_id "Anh xa tu username"
        uint8 mask "READ=1 | WRITE=2 | SHARE=4"
    }
    USER {
        uint32 id "user_id"
        string username "Ten dang nhap"
        uint32 group_id "Ma nhom"
    }
```

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI
- **GTK (`gui_dialogs.c`):** Hộp thoại phân quyền tối giản kiểu Google Drive (SRS §6.3, FR-7.6):
  - Radio chọn mức `Private` / `Shared` / `Public` kèm dòng giải thích động; khung `Shared with` tự ẩn khi không chọn `Shared`.
  - Checkbox `Read-only protection` cho chủ sở hữu (tự sinh Owner-only bits `0600`/`0700` hoặc `0400`/`0500`, xóa bit Group/Others `0077` để tránh lọt quyền chia sẻ theo nhóm).
  - Dropdown vai trò (`Viewer (Read)` / `Editor (Read & Write)`) thay cho 3 ô tick rời; nút **Add** gọi nguyên tử `fsp_client_grant_perm_ex` (`level="SHARED"` + `perm_bits` + `grant` + `recursive`); checkbox đệ quy mặc định bật với thư mục.
  - Người chỉ có quyền `READ` (không phải owner và `can_share == false`) chỉ xem được thông tin quyền ở chế độ chỉ đọc, không thể bấm Lưu/Thêm/Xóa.
- **Chống bấm đúp:** `perm_set_req_id` khác 0 thì các nút Lưu/Thêm/Xóa bị khóa (`perm_set_busy`); kết quả chỉ được nhận nếu `req_id` khớp. Trong lúc chờ `PERM_GET`, `perm_get_req_id` khóa nút Quyền.
- **Đa ngôn ngữ:** nhãn và thông báo lấy từ `fsp_i18n`, mặc định tiếng Anh, tùy chọn tiếng Việt.
- **CLI:**
  - `getperm <path>`
  - `chmod <path> <mode> [PRIVATE|SHARED|PUBLIC] [-R]`. Khi bỏ trống mức chia sẻ, client không gửi trường `level` trong `PERM_SET`, nên server giữ nguyên mức chia sẻ hiện tại (`PRIVATE`/`SHARED`/`PUBLIC`).
  - `share <path> <user> <quyền> [-R]`, với `<quyền>` là số `1`–`7` theo mask ACL hoặc tổ hợp chữ `r`, `w`, `s`
  - `unshare <path> <user> [-R]`

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp
- Đồng bộ `storage/permissions.json` dưới `g_perm_lock`; đọc danh sách user từ `fsp_user.c` để ánh xạ `username` ↔ `user_id`.

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)
- **`AC-UC13-01` (SRS §3.4):** An upload `BaoCao/`, gửi `PERM_SET` với `level = SHARED`, `grant_user = binh`, `grant_mask = 1`, `recursive = true` → Bình tìm thấy và tải được; Chi không thấy và bị từ chối `403`.
- **`AC-UC13-02` (FR-6.5):** Khởi động lại server → quyền đã đặt trong `permissions.json` vẫn còn nguyên hiệu lực.
- **`AC-UC13-03`:** Given thư mục của An có file thuộc Bình; When An đặt `PUBLIC` đệ quy; Then file của An đổi mức, file của Bình giữ nguyên.
- **`AC-UC13-04`:** Given danh sách chia sẻ đã có 32 người; When thêm người thứ 33; Then nhận `413` và quyền không đổi.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)
- **`PROBE-UC13-01` (Probe 3 — các bước 0–6 của `fsp_can_access`):** Bằng chứng: `test_permissions`, `test_tier3_perm_share_list_and_probe3` (SRS §9, AGENTS.md).
- **`PROBE-UC13-02` (Probe 3 — `PRIVATE` với `0666`):** Đặt file của An có `perm = 0666` nhưng `level = PRIVATE` → mọi user khác (kể cả user `id = 1`) gọi `READ`/`WRITE`/`SHARE` đều phải bị từ chối `403` ở Bước 2.
- **`PROBE-UC13-03` (Non-existent Share Target):** Gửi `PERM_SET` với `grant_user = "ghost_user"`, `grant_mask = 1` → trả `404`, `permissions.json` không bị thay đổi. Bằng chứng: `test_tier3_perm_share_list_and_probe3`.
- **`PROBE-UC13-04` (Cập nhật nguyên tử, đệ quy, trần 32):** Chặn ghi `permissions.json.tmp` → `500` và rollback; đệ quy không đụng file của user khác; mục thứ 33 → `413`. Bằng chứng: `test_perm_atomic_update_recursive_share_guard_and_acl_limit`.
- **`PROBE-UC13-05` (Đường dẫn ảo):** `doc.txt`, `./doc.txt` → `200`; rỗng → `400`; `../../../../etc/passwd`, `/..` → `403`. Bằng chứng: `test_case_insensitive_username_and_perm_virtual_paths`.
- **`PROBE-UC13-06` (Tráo token):** `PERM_GET`/`PERM_SET` thiếu token hoặc dùng token của socket khác → `401`. Bằng chứng: `test_session_cap_pa1_and_ctx_token_binding`.
