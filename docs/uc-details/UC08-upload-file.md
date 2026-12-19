### [UC08] Upload một file (Single File Upload)

> **Trạng thái:** `v1.5 As-Built — 28 NFR` (đồng bộ theo `src/server/fsp_transfer.c`, `src/common/fsp_packet.c` + [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md))  
> **Phân hệ trực thuộc:** `M1 — Socket/Frame & M3 — Truyền dữ liệu (Transfer)`  
> **Yêu cầu gốc:** `R3 (File Upload/Download)` · **Ưu tiên:** `MUST`  
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (UC08, FR-3.1–FR-3.5, FR-6.1, FR-6.2, NFR-A1–A4, NFR-B1–B2, NFR-D1–D4), [SDD.md](../pdf-document/SDD.md) §3.5, [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC08`: **Upload một file** |
| **Sự kiện FSP** | `FILE_UPLOAD_REQ`, `FSP_MSG_FILE_CHUNK` (`0x03`, event `FILE_CHUNK`), `FILE_UPLOAD_FINISH` |
| **Mức ưu tiên** | `MUST` |
| **Module / File C thực tế** | Server: `src/server/fsp_transfer.c` (`upload_begin`, `upload_chunk`, `upload_finish`, `fsp_transfer_abort`); Khung: `src/common/fsp_packet.c`, `src/common/fsp_crc32.c`, `src/server/fsp_server.c`; Client: `src/client_api/fsp_client_api.c` (`fsp_client_upload_file`), `src/client_net.c`, `src/client_gui/gui_main.c`, `src/client_cli/cli_cmd.c` (`put`) |
| **Tác nhân chính** | Người dùng (`User`), Quản trị viên (`Admin`) |

##### 1.1. Mục đích Thực chất
- Truyền file từ client lên server chính xác từng byte (`NFR-A1`), RAM không tăng theo kích thước file khi truyền 500 MB (`NFR-B1`), giao diện GTK không treo (`NFR-F1`).
- Bảo đảm tính nguyên tử và **không ghi đè (no-clobber)** của file đích: dữ liệu chỉ được ghi vào `<tên>.part`, sau đó công bố bằng `linkat()` — khác `rename()`, `linkat()` không bao giờ thay thế một file đích vừa được tạo bởi tiến trình/kết nối khác.

##### 1.2. Tính năng Cốt lõi
- Chia file thành khối tối đa **64 KB** (`FSP_DEFAULT_CHUNK_SIZE = 65536`), mỗi khối có `FileChunkHeader` **88 byte** kèm `chunk_crc` (CRC32) (FR-3.1).
- Bộ đệm cố định: client cấp phát đúng 1 buffer `88 + 64 KB`, server ghi trực tiếp từ payload frame (FR-3.2).
- Ghi vào `<tên>.part` (mở bằng `openat(O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0644)`), commit bằng `linkat(.part → tên thật)` rồi `unlinkat(.part)` (FR-3.4).
- **Kiểm tra lại phiên và quyền `WRITE` ở mọi chunk** và ở `FILE_UPLOAD_FINISH`; mất phiên → `401`, mất quyền → `403`, hủy và xóa `.part` ngay.
- Từ chối ghi đè: `409 Conflict` khi đích đã tồn tại trên đĩa, đã có metadata quyền, hoặc đang có upload khác trùng đường dẫn (FR-3.5).
- Gắn bản ghi quyền mặc định `owner = người upload`, `perm = 0644`, `level = PRIVATE` (FR-6.2).

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền
- **Upstream:** Phiên hợp lệ (`UC02`); quyền `WRITE` trên thư mục cha của đích (`UC13`).
- **Downstream:** Được tái sử dụng cho từng file trong `UC10` (Upload thư mục); file mới xuất hiện trong `UC04`, `UC12`.
- **Ràng buộc chéo:** `fsp_transfer_path_busy()` khiến `rm`/`mv` (`UC07`) trên đường dẫn đang upload trả `409`.

---

#### 2. Tác nhân & Ma trận Quyền

| Hành động | Đối tượng | Ai được phép | Điều kiện (`fsp_can_access`) | Ràng buộc cấm |
| :--- | :--- | :--- | :--- | :--- |
| `FILE_UPLOAD_REQ` | Thư mục cha của đích | `User`, `Admin` | `fsp_can_access(user_id, parent_path, FSP_ACCESS_WRITE)` | Cấm ghi đè (`409`); cấm `/` và tên kết thúc `.part` (`403`); cấm vượt sandbox (`403`) |
| `FILE_CHUNK` | Phiên upload đang mở | Chủ phiên upload | Token của kết nối trùng token upload + `WRITE` còn hiệu lực | Phiên hết hạn/đổi user (`401`), bị thu hồi quyền (`403`) |
| `FILE_UPLOAD_FINISH` | Phiên upload đang mở | Chủ phiên upload | Như trên + đủ byte/đủ chunk | Thiếu dữ liệu/sai `transfer_id` (`400`) |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt
- **Preconditions:** Đã đăng nhập (`token` hợp lệ, gắn với kết nối qua `ctx->token`); có quyền `WRITE` trên thư mục cha của đích; file nguồn cục bộ là file thường đọc được; kết nối chưa có upload nào đang mở.
- **Trigger:** Chọn file ở ngăn Local → bấm **[ Upload → ]** (EN) / **[ Tải lên → ]** (VI), hoặc CLI `put <local_file> <remote_path>`.

---

#### 4. Điều kiện Hậu nghiệm
- **Success Guarantees:**
  - File nằm trên server, nội dung khớp từng byte với file gốc (`sha256sum`/`cmp`).
  - Bản ghi quyền trong `storage/permissions.json` (`owner`, `perm = 0644`, `level = PRIVATE`), ghi nguyên tử qua `.tmp + rename()` (`NFR-A5`).
  - Server trả **`201 Created`** kèm `path`; hàng đợi truyền hiển thị `100%`.
- **Failure Guarantees (Fail-Closed):**
  - Sai CRC32/thứ tự/độ dài, mất phiên, mất quyền, lỗi ghi đĩa hoặc đứt TCP: phiên upload bị hủy, **`.part` bị `unlinkat()`**, không để lại file rác (`NFR-A3`, `NFR-D1`).
  - Nếu `linkat()` thất bại sau khi đã đăng ký quyền: rollback bằng `fsp_perm_remove()`, đích cũ (nếu có) nguyên vẹn.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

```mermaid
stateDiagram-v2
    [*] --> REQUESTED: FILE_UPLOAD_REQ {token, path, size}
    REQUESTED --> REJECTED: 400 size âm / 401 token / 403 WRITE, "/", ".part" / 409 đã tồn tại, busy, đã có upload
    REQUESTED --> TRANSFERRING: openat(.part, O_EXCL) + 200 {transfer_id, chunk_size, total_chunks}
    TRANSFERRING --> TRANSFERRING: FILE_CHUNK hợp lệ (phiên + WRITE + id + index + size + CRC32) -> fwrite
    TRANSFERRING --> ABORTED: 400 chunk sai / 401 / 403 / 500 ghi đĩa / đứt TCP -> unlinkat(.part)
    TRANSFERRING --> COMMITTING: FILE_UPLOAD_FINISH (đủ byte, đủ chunk)
    COMMITTING --> COMPLETED: fsp_perm_register(0644, PRIVATE) -> linkat(.part, tên) -> unlinkat(.part) -> 201
    COMMITTING --> ABORTED: 403 / linkat lỗi (EEXIST -> 409) -> fsp_perm_remove + unlinkat(.part)
```

- **Đồng thời:** `upload_begin` và `upload_finish` chạy dưới `fsp_vfs_lock()`; danh sách upload toàn cục `uploads` được dùng bởi `fsp_transfer_path_busy()` để chặn upload trùng đích và `rm`/`mv` đụng đường dẫn đang upload (`409`).
- **Mỗi kết nối tối đa 1 upload** (`ctx->upload`); upload thứ hai trên cùng kết nối → `409`.

---

#### 6. Luồng Sự kiện Chính (Happy Path)
- **Bước 1 (Client UI):** Người dùng chọn file ở ngăn Local, bấm Upload; GUI khóa nút (`busy`) và đẩy lệnh sang luồng mạng (`client_net.c`, `pthread`).
- **Bước 2 (Client SDK):** `fsp_client_upload_file()` kiểm tra file cục bộ là file thường, gửi `FILE_UPLOAD_REQ` `{token, path, size}` (`path` là đường dẫn ảo đầy đủ gồm cả tên file).
- **Bước 3 (Server Check):** `authenticate()` (JSON hợp lệ, không `\0`, token trùng `ctx->token`, `fsp_session_validate`, user còn tồn tại); `resolve_path()` chặn ký tự điều khiển (`400`), chuẩn hóa qua `vfs_resolve`, chặn `/` và đuôi `.part` (`403`); `fsp_can_access(parent, WRITE)`; `fsp_transfer_path_busy()`; `fstatat(AT_SYMLINK_NOFOLLOW)` + `fsp_perm_get_meta()` bảo đảm đích chưa tồn tại.
- **Bước 4 (Server Init):** `fsp_vfs_open_parent()` → `openat(parent_fd, "<tên>.part", O_EXCL|O_NOFOLLOW)`; sinh `transfer_id` 32 ký tự hex (`fsp_random_hex(16)`); trả `200 {transfer_id, chunk_size: 65536, total_chunks}`.
- **Bước 5 (Client Stream):** Đọc từng khối ≤ 64 KB vào buffer cố định, tính `chunk_crc`, gửi `FILE_CHUNK` (42B header + 88B `FileChunkHeader` + dữ liệu); gọi callback tiến trình → `g_idle_add()` cập nhật `%`. Server **không ACK từng chunk**.
- **Bước 6 (Server Write):** `upload_chunk()` kiểm tra lại phiên + `WRITE`, kiểm tra `transfer_id`, `chunk_index` đúng thứ tự, `total_chunks`, `chunk_size` (64 KB, khối cuối là phần dư), `payload_len == 88 + chunk_size`, CRC32; hợp lệ thì `fwrite` vào `.part`.
- **Bước 7 (Client Finish):** Gửi `FILE_UPLOAD_FINISH` `{token, transfer_id}`.
- **Bước 8 (Server Commit):** Dưới `fsp_vfs_lock()`: kiểm tra đủ byte/đủ chunk, kiểm tra lại `WRITE`, `fclose`, `fsp_perm_register(path, owner, 0644, PRIVATE)`, `linkat(.part → tên thật)`, `unlinkat(.part)`; trả `201 {path}`.
- **Bước 9 (Client UI):** Hàng đợi hiển thị `100%`, mở khóa nút, làm mới ngăn Remote (`UC04`).

```mermaid
sequenceDiagram
    actor User as Người dùng
    participant UI as GTK UI (Queue)
    participant NET as Client Net (pthread)
    participant SRV as Server fsp_transfer.c
    participant M2 as Session & Perm (M2)
    participant DISK as Storage (.part -> tên thật)

    User->>UI: Chọn file Local & bấm Upload
    UI->>NET: Đẩy lệnh vào hàng đợi (GTK không bị chặn, nút busy)
    NET->>SRV: FILE_UPLOAD_REQ {token, path, size}
    SRV->>M2: fsp_session_validate + fsp_can_access(parent, WRITE)
    alt 400 / 401 / 403 / 409
        SRV-->>NET: ERROR_RESP {status, error}
    else Hợp lệ
        SRV->>DISK: openat(<tên>.part, O_EXCL|O_NOFOLLOW)
        SRV-->>NET: 200 {transfer_id, chunk_size, total_chunks}
        loop i = 0 .. total_chunks-1 (buffer cố định 64 KB)
            NET->>SRV: FILE_CHUNK [42B][88B: id, i, N, size, crc][<= 64 KB]
            SRV->>M2: Kiểm tra lại phiên + WRITE
            alt Sai phiên (401) / mất quyền (403) / chunk sai (400) / ghi lỗi (500)
                SRV->>DISK: fclose + unlinkat(.part)
                SRV-->>NET: ERROR_RESP
            else Hợp lệ
                SRV->>DISK: fwrite vào .part
                NET-->>UI: g_idle_add() cập nhật %
            end
        end
        NET->>SRV: FILE_UPLOAD_FINISH {token, transfer_id}
        SRV->>M2: Kiểm tra lại WRITE + fsp_perm_register(0644, PRIVATE)
        SRV->>DISK: linkat(.part -> tên) rồi unlinkat(.part)
        SRV-->>NET: 201 {path}
        NET-->>UI: 100% & làm mới Remote
    end
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)
- **`AF-UC08-01` (File rỗng 0 byte):** `total_chunks = 0`; client gửi `FILE_UPLOAD_REQ` rồi `FILE_UPLOAD_FINISH` ngay → server tạo file 0 byte, trả `201`.
- **`AF-UC08-02` (Khối cuối ngắn):** File không chia hết 64 KB → chunk cuối có `chunk_size = size mod 65536`; server tính kích thước kỳ vọng từ `size - received` và chỉ chấp nhận đúng giá trị đó.
- **`AF-UC08-03` (SHA-256 toàn file — FR-3.6 `COULD`):** **Chưa hiện thực** ở cả client và server; toàn vẹn dựa trên CRC32 từng chunk + CRC32 header ngoài + kiểm tra đủ byte (`[C]` — ghi nhận giới hạn).

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)
- **`EF-UC08-01` (Token thiếu/giả/hết hạn hoặc token khác của kết nối — 401):** "Missing or invalid session token".
- **`EF-UC08-02` (Kích thước âm hoặc không phải số — 400):** "Expected a nonnegative integer file size".
- **`EF-UC08-03` (Path có ký tự điều khiển — 400; path `/`, đuôi `.part`, ngoài sandbox hoặc thiếu `WRITE` — 403):** Từ chối ở `FILE_UPLOAD_REQ`, chưa tạo `.part`.
- **`EF-UC08-04` (Đích đã tồn tại / đã có metadata / đang được upload — 409):** Không ghi đè (FR-3.5).
- **`EF-UC08-05` (Kết nối đã có upload đang mở — 409):** "This connection already has an active upload".
- **`EF-UC08-06` (Chunk sai `transfer_id`, nhảy/lặp `chunk_index`, sai `total_chunks`, sai `chunk_size`, sai độ dài payload, sai CRC32 — 400, Probe 4):** "Invalid chunk ID, sequence, length or CRC32" → hủy, `unlinkat(.part)`.
- **`EF-UC08-07` (Phiên hết hạn/đăng xuất giữa chừng — 401; bị thu hồi `WRITE` giữa chừng — 403):** "Upload session is no longer valid" / "Upload permission was revoked" → hủy, xóa `.part`.
- **`EF-UC08-08` (FINISH khi thiếu byte/chunk hoặc sai `transfer_id` — 400):** "Incomplete or mismatched upload" → hủy, xóa `.part`.
- **`EF-UC08-09` (Lỗi ghi đĩa — 500; `linkat` thất bại):** Hủy, rollback metadata bằng `fsp_perm_remove()`, xóa `.part`.
- **`EF-UC08-10` (Đứt TCP / im lặng quá 30s — `NFR-D1`, `NFR-D3`):** `fsp_recv_frame` lỗi → `dispatcher_run_cleanups()` → `fsp_transfer_abort()` xóa `.part`; không hỗ trợ resume (SRS §5.3).
- **`EF-UC08-11` (Frame dị dạng: sai magic, `payload_len > 128 KB`, sai CRC32 header ngoài):** `fsp_recv_frame` trả lỗi → đóng kết nối, cleanup như `EF-UC08-10`.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC08-01` | Khối tối đa `64 KB` (`65536` byte), `FileChunkHeader` đúng 88 byte, khối cuối bằng phần dư (FR-3.1). | **Hardcoded** (`FSPProtocol.h`) |
| `BR-UC08-02` | Bộ đệm cố định, không đọc cả file vào RAM (FR-3.2, `NFR-B1`). | **Hardcoded** |
| `BR-UC08-03` | Không ghi đè: `409` + commit bằng `linkat()` no-clobber (FR-3.5). | **Hardcoded** |
| `BR-UC08-04` | File mới mặc định `perm = 0644`, `level = PRIVATE` (FR-6.2). | **Hardcoded** (`FSP_DEFAULT_FILE_PERM`) |
| `BR-UC08-05` | Mỗi kết nối tối đa 1 upload đang mở; không ACK từng chunk. | **Hardcoded** (`ctx->upload`) |
| `BR-UC08-06` | Tên kết thúc `.part` là tên dành riêng, không được upload/tải trực tiếp. | **Hardcoded** (`resolve_path`) |

##### 9.2. Ràng buộc Phi chức năng áp dụng (NFR Integration)
| Mã NFR | Mức | Hiện thực & Mục tiêu cụ thể trong UC08 | Cách kiểm chứng |
|:---|:-:|:---|:---|
| `NFR-A1`, `NFR-A2`, `NFR-A3`, `NFR-A4` | 🟢 MUST | File 0 B–500 MB khớp từng byte; chunk ≤ 64 KB gắn CRC32; `.part` → `linkat()` → `unlinkat(.part)`; tách/ghép frame 42B chuẩn. | `test_roundtrips`, `test_corrupted_chunks`, `test_packet.c` |
| `NFR-B1`, `NFR-B2` | 🟢 MUST | Buffer cố định 64 KB; roundtrip 500 MB đo RSS `2628 KiB → 2628 KiB` (ngưỡng test tăng < 16 MiB); chặn `payload_len > FSP_BUFFER_SIZE = 128 KB`. | `FSP_M3_Transfer_Large` (`fsp_test_transfer --large`) |
| `NFR-C1`, `NFR-C2` | 🟢 MUST | ≥ 5 client upload đồng thời; danh sách `uploads` và metadata dưới `fsp_vfs_lock()`. | `test_concurrent_transfers` |
| `NFR-D1`, `NFR-D2` | 🟢 MUST | Đứt kết nối/sai CRC32 → xóa `.part`, server vẫn sống (`SIGPIPE` bị bỏ qua, `MSG_NOSIGNAL`). | `test_disconnect_logout_and_outer_crc` |
| `NFR-E1`, `NFR-E2` | 🟢 MUST | `vfs_resolve` + chặn `.part`/`/` (`403`); token gắn kết nối (`401`); `WRITE` kiểm tra lại mỗi chunk (`403`). | `test_auth_permissions_and_paths`, `test_revocation_and_database_failure` |
| `NFR-F1`, `NFR-F2` | 🟢 MUST | Truyền trên `pthread` riêng, cập nhật UI qua `g_idle_add()`; thông báo lỗi rõ nghĩa EN/VI. | GTK khi upload 500 MB |
| `NFR-G1`, `NFR-G2`, `NFR-G3`, `NFR-H1` | 🟢 MUST | C11 POSIX thuần, `goto cleanup`, sạch ASan + UBSan. | `ctest` Debug ASan+UBSan |
| `NFR-A5`, `NFR-C3`, `NFR-D3`, `NFR-D4`, `NFR-F4`, `NFR-H2` | 🟡 SHOULD | `permissions.json` ghi `.tmp + rename()`; TSan sạch; `SO_RCVTIMEO` + `SO_SNDTIMEO = 30s`; Mode 2 **không tự gửi lại lệnh upload** sau reconnect (`RPO = 0`, ADR-0001); thanh `%` theo chunk; CLI `put`. | TSan, `test_idle_recv_timeout`, `fsp_test_client_net`, CLI `put` |

---

#### 10. Đặc tả Dữ liệu & Wire Schema
- **`FILE_UPLOAD_REQ` (JSON phẳng):** `{ "token": "<64 hex>", "path": "/home/an/slide.pptx", "size": 2202009 }`
- **Phản hồi `200`:** `{ "status": 200, "transfer_id": "<32 hex>", "chunk_size": 65536, "total_chunks": 34 }`
- **`FSP_MSG_FILE_CHUNK` (nhị phân):** `FSPHeader` (42B, `type = 0x03`, event `FILE_CHUNK`) + `FileChunkHeader` (88B: `transfer_id[64]`, `chunk_index` u64, `total_chunks` u64, `chunk_size` u32, `chunk_crc` u32 — big-endian) + `data[chunk_size]`.
- **`FILE_UPLOAD_FINISH`:** `{ "token": "...", "transfer_id": "<32 hex>" }` → **`201`** `{ "status": 201, "path": "/home/an/slide.pptx" }`
- **Lỗi:** `ERROR_RESP` `{ "status": 400|401|403|409|500, "error": "<mô tả>" }`

```mermaid
flowchart LR
    subgraph WIRE["Gói FILE_CHUNK trên dây TCP"]
        H["FSPHeader (42B)\nmagic=0xAA | type=0x03 | len | event | crc32"] --> CH["FileChunkHeader (88B)\ntransfer_id[64] | idx | total | size | chunk_crc"] --> DATA["Dữ liệu file\n<= 65536 B (64 KB)"]
    end
    subgraph CLIENT["Client hai luồng (NFR-F1, NFR-B1)"]
        GTK["GTK Main Thread\nhiển thị %"] <-->|"hàng đợi / g_idle_add()"| PTHREAD["Worker Thread (pthread)\nbuffer cố định 88B + 64 KB"]
    end
```

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI
- **GTK (`gui_main.c`):** Hàng đợi truyền hiển thị `↑ slide.pptx [████░░] 62%` → `100%`; nút Upload khóa trong lúc truyền (`busy`), bấm thêm hiện `FSP_MSG_DLG_BUSY_TRANSFER` ("Another transfer operation is in progress. Please wait." / tiếng Việt tương ứng). Ngăn Local vẫn cuộn/bấm được (`NFR-F1`).
- **Đa ngôn ngữ (`fsp_i18n`, EN mặc định / VI tùy chọn):**
  - `409`: "Target file or folder already exists or another transfer is in progress (409)." / "Tệp hoặc thư mục đích đã tồn tại hoặc đang có thao tác truyền trùng đích (409)."
  - `400`: "Invalid transfer request, manifest, or corrupted chunk (400)." / "Dữ liệu truyền tải hoặc cấu trúc thư mục không hợp lệ (400)."
  - Lỗi CRC32: "CRC32 checksum verification failed during file transfer." / "Kiểm tra CRC32 thất bại khi truyền tệp."
- **CLI (`fsp_client_cli`):** `put <local_file> <remote_path>` (bắt buộc đủ 2 tham số), in tiến trình `%`.

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp
- Dữ liệu: `storage/server_root/<đường dẫn ảo>.part` → `linkat` → `storage/server_root/<đường dẫn ảo>`; metadata `storage/permissions.json`.
- Cleanup khi ngắt kết nối đăng ký qua `dispatcher_register_cleanup()` (M1) → `fsp_transfer_abort()` (M3).
- Lỗi dọn dẹp không hoàn toàn được ghi `stderr`: `[transfer] could not completely clean up disconnected upload`.

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)
- **`AC-UC08-01` (`NFR-A1`, `NFR-B1`):** Upload 0 B, 1 KB, 10 MB, 500 MB → khớp `sha256sum`/`cmp`; RSS roundtrip 500 MB giữ `2628 KiB` (`FSP_M3_Transfer_Large`).
- **`AC-UC08-02` (`NFR-D1`):** Tắt client giữa chừng → server không sập, không còn `.part` (`CHECK_NO_PART_FILES`).
- **`AC-UC08-03` (FR-3.5):** Upload trùng tên → `409`, file cũ nguyên vẹn.
- **`AC-UC08-04` (`NFR-E2`):** Thu hồi `WRITE` hoặc đăng xuất khi đang upload → `403`/`401`, `.part` bị xóa.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)
- **`PROBE-UC08-01` (Probe 4 — Corrupted Chunk):** Lật 1 bit payload ở chunk đầu/giữa/cuối → `400`, không còn `.part` — `test_corrupted_chunks`, `test_adversarial_multichunk_and_download_edges`.
- **`PROBE-UC08-02` (Probe 1 — TCP Framing):** Frame dính/tách từng byte → `recv_exact()` ghép đúng — `test_packet.c`, `test_byte_by_byte_over_tcp`, `test_nfr_g6_chunk_boundary_fuzz`.
- **`PROBE-UC08-03` (Duplicate / No-Clobber):** Upload trùng tên → `409`, file cũ nguyên vẹn — `test_finish_and_no_overwrite`, `test_vfs_conflicts`.
- **`PROBE-UC08-04` (Sequence Attack):** Gửi lặp chunk, nhảy index, FINISH sớm → `400` + xóa `.part` — `test_pending_and_duplicate_chunk`.
- **`PROBE-UC08-05` (Revocation mid-transfer):** Thu hồi quyền / lỗi ghi metadata giữa chừng → `403`/rollback — `test_revocation_and_database_failure`.
- **`PROBE-UC08-06` (Disconnect & Outer CRC):** Đứt TCP, đăng xuất, sai CRC32 header ngoài → cleanup `.part` — `test_disconnect_logout_and_outer_crc`.
