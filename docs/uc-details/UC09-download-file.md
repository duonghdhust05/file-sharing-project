### [UC09] Download một file (Single File Download)

> **Trạng thái:** `v1.5 As-Built — 28 NFR` (đồng bộ theo `src/server/fsp_transfer.c`, `src/common/fsp_packet.c`, `src/client_api/fsp_client_api.c` + [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md))  
> **Phân hệ trực thuộc:** `M1 — Socket/Frame & M3 — Truyền dữ liệu (Transfer)`  
> **Yêu cầu gốc:** `R3 (File Upload/Download)` · **Ưu tiên:** `MUST`  
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (UC09, FR-3.1–FR-3.3, FR-6.1, FR-7.3, FR-7.4, NFR-A1–A4, NFR-B1–B2, NFR-D1–D4), [SDD.md](../pdf-document/SDD.md) §3, [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC09`: **Download một file** |
| **Sự kiện FSP** | `FILE_DOWNLOAD_REQ`, `FSP_MSG_FILE_CHUNK` (`0x03`, event `FILE_CHUNK`) |
| **Mức ưu tiên** | `MUST` |
| **Module / File C thực tế** | Server: `src/server/fsp_transfer.c` (`download_file`); Khung: `src/common/fsp_packet.c`, `src/common/fsp_crc32.c`, `src/server/fsp_server.c` (`SO_SNDTIMEO`); Client: `src/client_api/fsp_client_api.c` (`fsp_client_download_file`), `src/client_net.c`, `src/client_gui/gui_main.c`, `src/client_cli/cli_cmd.c` (`get`) |
| **Tác nhân chính** | Người dùng (`User`), Quản trị viên (`Admin`) |

##### 1.1. Mục đích Thực chất
- Tải file từ server (ngăn Remote hoặc kết quả tìm kiếm `UC12`) về máy cục bộ, khớp từng byte, RAM O(1) và giao diện không treo khi tải 500 MB.

##### 1.2. Tính năng Cốt lõi
- Kiểm tra `fsp_can_access(user_id, path, FSP_ACCESS_READ)` trên **chính file** (không kiểm tra dây chuyền thư mục cha — FR-6).
- Server đẩy tuần tự các khối ≤ 64 KB (`FILE_CHUNK`) kèm `FileChunkHeader` 88 byte và CRC32, dùng buffer cố định `88 + 64 KB` trên stack.
- **Kiểm tra lại phiên và quyền `READ` trước mỗi chunk**; mất phiên → `401`, mất quyền → `403`, dừng truyền ngay.
- Client ghi vào `<local>.part`, kiểm tra thứ tự + độ dài + CRC32 từng chunk, chỉ `rename(.part → local)` khi đủ byte.

##### 1.3. Ma trận Tác động Chéo & Hiệu ứng Dây chuyền
- **Upstream:** Gọi từ ngăn Remote; được **include** bởi `UC12` (tải từ kết quả tìm kiếm); tái sử dụng cho từng file trong `UC11` (Download thư mục).
- **Phụ thuộc M1:** `SO_SNDTIMEO = 30s` quyết định cách server xử lý client đọc chậm (slow reader).

---

#### 2. Tác nhân & Ma trận Quyền

| Hành động | Đối tượng | Ai được phép | Điều kiện (`fsp_can_access`) | Ràng buộc cấm |
| :--- | :--- | :--- | :--- | :--- |
| `FILE_DOWNLOAD_REQ` | File trên server | `User`, `Admin` | `fsp_can_access(user_id, path, FSP_ACCESS_READ)` | Ngoài sandbox, đuôi `.part`, `/` hoặc thiếu `READ` (`403`); không tồn tại (`404`); không phải file thường (`400`) |
| Mỗi `FILE_CHUNK` gửi đi | Phiên tải | Chủ phiên | Phiên còn hợp lệ + `READ` còn hiệu lực | Hết phiên (`401`), bị thu hồi quyền (`403`) |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt
- **Preconditions:** Đã đăng nhập (`token` gắn với kết nối); file tồn tại và là file thường; người dùng có quyền `READ` trên file; client tạo được `<local>.part`.
- **Trigger:** Chọn file ở ngăn Remote → bấm **[ ← Download ]** (EN) / **[ ← Tải về ]** (VI); hoặc **[ Download Selected ]** / **[ Tải về mục đã chọn ]** trong hộp thoại Tìm kiếm (`UC12`); hoặc CLI `get <remote_file> <local_path>`.

---

#### 4. Điều kiện Hậu nghiệm
- **Success Guarantees:** File cục bộ khớp từng byte với bản trên server; hàng đợi truyền hiển thị `100%`.
- **Failure Guarantees:** Mọi lỗi (sai CRC32, sai thứ tự, frame lỗi từ server, đứt kết nối, lỗi ghi cục bộ) → client `unlink(<local>.part)`; với lỗi giữa luồng, client **ngắt kết nối** để không đọc lệch luồng TCP (Mode 2 có thể kết nối lại nhưng không tự tải lại — ADR-0001). Server chỉ đọc nên không có thay đổi trên đĩa server.

---

#### 5. Chuyển đổi Trạng thái & Kiểm soát Đồng thời

```mermaid
stateDiagram-v2
    [*] --> CHECKING: FILE_DOWNLOAD_REQ {token, path}
    CHECKING --> REJECTED: 401 token / 400 control char, không phải file thường / 403 READ, ".part" / 404
    CHECKING --> STREAMING: openat(O_RDONLY|O_NOFOLLOW) + 200 {transfer_id, size, total_chunks}
    STREAMING --> STREAMING: Kiểm tra lại phiên + READ -> fread <= 64 KB -> gửi FILE_CHUNK
    STREAMING --> COMPLETED: Đã gửi đủ total_chunks
    STREAMING --> ABORTED: 401 / 403 / 500 đọc thiếu / send lỗi hoặc quá SO_SNDTIMEO 30s
```

- Mở file dưới `fsp_vfs_lock()`, sau đó stream ngoài khóa; mỗi kết nối xử lý tuần tự nên trong lúc stream, kết nối đó không nhận lệnh khác.

---

#### 6. Luồng Sự kiện Chính (Happy Path)
- **Bước 1 (Client UI):** Người dùng kích hoạt Download; GUI khóa nút (`busy`) và đẩy lệnh sang luồng mạng.
- **Bước 2 (Client SDK):** `fsp_client_download_file()` mở `<local>.part` **trước** khi gửi request (lỗi tạo file cục bộ không làm lệch luồng TCP), rồi gửi `FILE_DOWNLOAD_REQ` `{token, path}`.
- **Bước 3 (Server Check):** `authenticate()` (token trùng `ctx->token`); `resolve_path(exists = true)` (chặn ký tự điều khiển, `/`, đuôi `.part`); `fsp_can_access(path, READ)`; `fsp_vfs_open_parent()` + `openat(O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC)`; `fstat` bảo đảm `S_ISREG`.
- **Bước 4 (Server Init):** Trả `200 {transfer_id, size, total_chunks}`.
- **Bước 5 (Server Stream):** Với từng chunk: kiểm tra lại phiên (`valid_session`) và `READ`, `fread` đúng `min(64 KB, còn lại)` byte, đóng `FileChunkHeader` (index, total, size, CRC32) và gửi bằng `fsp_send_frame()` → `send_exact()`. Không có ACK từ client, không có sự kiện FINISH.
- **Bước 6 (Client Receive):** `fsp_recv_frame()` từng chunk; kiểm tra `type == FILE_CHUNK`, `chunk_index` đúng thứ tự, `payload_len == 88 + chunk_size`, CRC32; `fwrite` vào `.part`; callback tiến trình → `g_idle_add()`.
- **Bước 7 (Client Commit):** Kiểm tra tổng byte nhận `== size` → `fclose` → `rename(.part → local)`; hàng đợi `100%`, làm mới ngăn Local.

```mermaid
sequenceDiagram
    actor User as Người dùng
    participant UI as GTK UI (Queue)
    participant NET as Client Net (pthread)
    participant SRV as Server fsp_transfer.c
    participant M2 as Session & Perm (M2)
    participant DISK as Server Root Disk

    User->>UI: Chọn file Remote (hoặc từ UC12) & bấm Download
    UI->>NET: Đẩy lệnh vào luồng mạng
    NET->>NET: fopen(<local>.part) trước khi gửi
    NET->>SRV: FILE_DOWNLOAD_REQ {token, path}
    SRV->>M2: fsp_session_validate + fsp_can_access(path, READ)
    alt 400 / 401 / 403 / 404
        SRV-->>NET: ERROR_RESP
        NET->>NET: unlink(.part)
    else Được phép
        SRV-->>NET: 200 {transfer_id, size, total_chunks}
        loop i = 0 .. total_chunks-1
            SRV->>M2: Kiểm tra lại phiên + READ
            SRV->>DISK: fread <= 64 KB (buffer cố định)
            SRV->>NET: FILE_CHUNK [42B][88B][data]
            NET->>NET: Kiểm tra index, size, CRC32 -> fwrite .part
            alt Sai CRC32 / sai thứ tự / nhận ERROR_RESP / đứt kết nối
                NET->>NET: Ngắt kết nối + unlink(.part)
            else Hợp lệ
                NET-->>UI: g_idle_add() cập nhật %
            end
        end
        NET->>NET: rename(.part -> local)
        NET-->>UI: 100% & làm mới Local
    end
```

---

#### 7. Các Luồng Thay thế Hợp lệ (Alternative Flows — AF)
- **`AF-UC09-01` (File được chia sẻ nằm trong thư mục cha `PRIVATE`):** Vì `fsp_can_access` chỉ xét chính file (FR-6), người dùng tải thành công file `SHARED`/`PUBLIC` qua đường dẫn từ `UC12`.
- **`AF-UC09-02` (File rỗng 0 byte):** Server trả `200 {size: 0, total_chunks: 0}`, không gửi chunk; client đổi tên `.part` thành file 0 byte.

---

#### 8. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (Adversarial / Error Flows — EF)
- **`EF-UC09-01` (Token thiếu/giả/hết hạn/không khớp kết nối — 401):** "Missing or invalid session token".
- **`EF-UC09-02` (Thiếu `READ`, path traversal, `/`, đuôi `.part`, symlink — 403):** Symlink bị chặn bởi `O_NOFOLLOW` (`ELOOP` → `403`); không gửi byte dữ liệu nào.
- **`EF-UC09-03` (File không tồn tại — 404; là thư mục/không phải file thường — 400).**
- **`EF-UC09-04` (Phiên hết hạn/đăng xuất giữa luồng — 401):** "Download session expired", dừng gửi chunk.
- **`EF-UC09-05` (Bị thu hồi `READ` giữa luồng — 403):** "Download permission was revoked", dừng gửi chunk.
- **`EF-UC09-06` (File bị cắt ngắn trong lúc tải — 500):** "File read failed or file changed during download".
- **`EF-UC09-07` (Sai CRC32 / sai thứ tự / frame không phải `FILE_CHUNK` tại client):** Client ghi `last_error` (ví dụ "CRC32 mismatch at chunk N"), ngắt kết nối, `unlink(.part)`. Với `EF-UC09-04..06`, client nhận `ERROR_RESP` thay cho `FILE_CHUNK` nên cũng đi vào nhánh này.
- **`EF-UC09-08` (Client đọc chậm / ngừng đọc — Slow Reader):** `send()` của server bị chặn quá `SO_SNDTIMEO = 30s` → lỗi gửi → server đóng kết nối và chạy cleanup (`NFR-D3b`).
- **`EF-UC09-09` (Không tạo được `<local>.part`):** "Cannot create temporary .part file" — lỗi trước khi gửi request nên luồng TCP không bị lệch.

---

#### 9. Quy tắc Nghiệp vụ & Ranh giới Cấu hình (Business Rules — BR)

| Mã Quy tắc | Nội dung Quy tắc Chi tiết | Ranh giới Kỹ thuật |
| :--- | :--- | :--- |
| `BR-UC09-01` | Khối tối đa `64 KB`, buffer cố định ở cả server và client (FR-3.1, FR-3.2). | **Hardcoded** |
| `BR-UC09-02` | Chỉ kiểm tra quyền trên chính file, không kiểm tra dây chuyền thư mục cha (FR-6). | **Hardcoded** |
| `BR-UC09-03` | Phiên + `READ` được kiểm tra lại trước mỗi chunk. | **Hardcoded** (`download_file`) |
| `BR-UC09-04` | Client chỉ đổi tên `.part` khi đủ byte; dùng `rename()` nên ghi đè file cục bộ cùng tên. | **Hardcoded** (`fsp_client_download_file`) |
| `BR-UC09-05` | Server đóng kết nối nếu một lần gửi bị chặn quá 30s. | **Config** (`FSP_SOCKET_TIMEOUT_S = 30`) |

##### 9.2. Ràng buộc Phi chức năng áp dụng (NFR Integration)
| Mã NFR | Mức | Hiện thực & Mục tiêu cụ thể trong UC09 | Cách kiểm chứng |
|:---|:-:|:---|:---|
| `NFR-A1`, `NFR-A2`, `NFR-A3`, `NFR-A4` | 🟢 MUST | File 0 B–500 MB khớp `sha256sum`; CRC32 từng khối 64 KB; `.part` cục bộ rồi `rename()`; tách/ghép frame 42B chuẩn. | `test_roundtrips`, `test_adversarial_multichunk_and_download_edges` |
| `NFR-B1`, `NFR-B2` | 🟢 MUST | Buffer cố định; roundtrip 500 MB đo RSS `2628 KiB → 2628 KiB`; chặn gói `> 128 KB`. | `FSP_M3_Transfer_Large` |
| `NFR-C1`, `NFR-C2` | 🟢 MUST | ≥ 5 client tải đồng thời, không race/deadlock. | `test_concurrent_transfers` |
| `NFR-D1`, `NFR-D2` | 🟢 MUST | Client tắt giữa chừng → server đóng `FILE*`, vẫn phục vụ client khác (`SIGPIPE` bị bỏ qua). | Kill client khi tải 500 MB |
| `NFR-E1`, `NFR-E2` | 🟢 MUST | `vfs_resolve` chống `../../etc/passwd`; `READ` trên chính file; kiểm tra lại mỗi chunk. | `test_auth_permissions_and_paths` |
| `NFR-F1`, `NFR-F2` | 🟢 MUST | `pthread` nhận chunk, `g_idle_add()` cập nhật UI; lỗi rõ nghĩa EN/VI. | GTK khi tải 500 MB |
| `NFR-G1`, `NFR-G2`, `NFR-G3`, `NFR-H1` | 🟢 MUST | C11 POSIX thuần, sạch ASan + UBSan. | `ctest` Debug ASan+UBSan |
| `NFR-C3`, `NFR-D3`, `NFR-D4`, `NFR-F4`, `NFR-H2` | 🟡 SHOULD | TSan sạch; `SO_RCVTIMEO` + `SO_SNDTIMEO = 30s` (slow reader); Standby đọc dữ liệu đã commit, Mode 2 không tự tải lại (ADR-0001); thanh `%`; CLI `get`. | `test_send_timeout_closes_slow_reader`, `fsp_test_client_net`, CLI `get` |

---

#### 10. Đặc tả Dữ liệu & Wire Schema
- **`FILE_DOWNLOAD_REQ` (JSON):** `{ "token": "<64 hex>", "path": "/home/an/BaoCao/baocao_v1.pdf" }`
- **Phản hồi `200`:** `{ "status": 200, "transfer_id": "<32 hex>", "size": 1258291, "total_chunks": 20 }`
- **`FSP_MSG_FILE_CHUNK` (server → client):** `FSPHeader` (42B) + `FileChunkHeader` (88B: `transfer_id[64]`, `chunk_index`, `total_chunks`, `chunk_size`, `chunk_crc`) + `data[chunk_size]`.
- **Lỗi giữa luồng:** `ERROR_RESP` `{ "status": 401|403|500, "error": "..." }` thay cho chunk kế tiếp.

```mermaid
flowchart LR
    UI["GTK UI Thread\nNgăn Local vẫn cuộn/bấm được"] <-->|"g_idle_add()"| NET["Client Net Thread (pthread)\nGhi <local>.part"]
    NET <-->|"TCP :8088 (FILE_CHUNK 64 KB + CRC32)"| SRV["Server client_thread\nbuffer cố định 88B + 64 KB\nSO_SNDTIMEO 30s"]
    PERM["fsp_can_access(user, file, READ)\nkiểm tra lại mỗi chunk"] --> SRV
```

---

#### 11. Yêu cầu Hành vi Giao diện GTK & CLI
- **GTK:** Trong lúc tải 500 MB, ngăn Local vẫn cuộn/bấm được (`NFR-F1`); nút Download khóa (`busy`), bấm thêm hiện `FSP_MSG_DLG_BUSY_TRANSFER`; chưa chọn file hiện `FSP_MSG_DLG_SELECT_DOWNLOAD`.
- **Đa ngôn ngữ (`fsp_i18n`, EN mặc định / VI tùy chọn):** Nút "← Download" / "← Tải về"; lỗi CRC32 "CRC32 checksum verification failed during file transfer." / "Kiểm tra CRC32 thất bại khi truyền tệp."; `404` "File or folder was not found (404)." / "Không tìm thấy tệp hoặc thư mục (404)."
- **CLI:** `get <remote_file> <local_path>` (bắt buộc đủ 2 tham số).

---

#### 12. Sự kiện Nhật ký, Lưu trữ & Điểm chạm Tích hợp
- Server chỉ đọc từ `storage/server_root/...`; client ghi `<local>.part` rồi đổi tên.
- Mặc định GUI tải về `storage/client_downloads/` (SDD §2.4).

---

#### 13. Tiêu chí Nghiệm thu Có thể Kiểm chứng (Acceptance Criteria — AC)
- **`AC-UC09-01` (`NFR-A1`, `NFR-B1`, `NFR-F1`):** Tải file 500 MB → khớp `sha256sum`, RSS giữ `2628 KiB` (`FSP_M3_Transfer_Large`), GUI vẫn mượt.
- **`AC-UC09-02` (`NFR-C1`):** 5 client đồng thời tải/upload → tất cả hoàn tất chính xác.
- **`AC-UC09-03` (`NFR-E2`):** Thu hồi `READ` giữa luồng → client nhận lỗi, không còn `.part` cục bộ.
- **`AC-UC09-04` (`NFR-D3`):** Client ngừng đọc > 30s → server đóng kết nối, vẫn phục vụ client khác.

---

#### 14. Thiết kế Kịch bản Kiểm thử Đối kháng (Adversarial Test Probes)
- **`PROBE-UC09-01` (Direct Traversal Download):** `FILE_DOWNLOAD_REQ` với `../../../../etc/passwd` → `403` — `test_auth_permissions_and_paths`.
- **`PROBE-UC09-02` (Shared File in Private Folder):** Tải file `SHARED` trong thư mục `PRIVATE` của user khác → `200`, khớp gốc.
- **`PROBE-UC09-03` (Download edges):** File 0 byte, thư mục, `.part`, nhiều chunk + thu hồi quyền giữa luồng — `test_adversarial_multichunk_and_download_edges`.
- **`PROBE-UC09-04` (Slow Reader):** Client ngừng đọc → server đóng kết nối sau `SO_SNDTIMEO` — `test_send_timeout_closes_slow_reader`.
- **`PROBE-UC09-05` (Concurrency):** ≥ 5 client tải song song — `test_concurrent_transfers`.
