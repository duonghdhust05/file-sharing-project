# 🏗️ M3 — HIGH-LEVEL DESIGN (HLD): VFS, TRANSFER & SEARCH
## Kiến trúc Sandbox, Máy Trạng thái Truyền tải & Tư duy Thiết kế từ Thực tiễn
### Phụ trách: Vũ Nhật Minh Dương (`20235925`) · Nhánh: `feat/m3-filesystem-transfer`

> **Mục tiêu tài liệu:** Trình bày bức tranh kiến trúc tổng thể của phân hệ M3 thông qua sơ đồ thành phần, máy trạng thái, sơ đồ tuần tự E2E (Upload/Download/Folder Manifest/Copy-Move) và giải thích **tại sao** M3 lựa chọn từng kiến trúc thông qua so sánh với hệ thống thực tế (OpenSSH `sftp-server`, `rsync`, Git, `vsftpd`, Google Drive).
>
> **Đọc trước:** [01-domain-core-knowledge.md](01-domain-core-knowledge.md) · **Đối chiếu chuẩn:** [SDD.md §3.5 & §6](../../pdf-document/SDD.md#6-m3--hệ-thống-file-ảo-truyền-dữ-liệu--tìm-kiếm-vũ-nhật-minh-dương).

---

## 1. SƠ ĐỒ KIẾN TRÚC THÀNH PHẦN & ĐỒNG BỘ HÓA CỦA M3

```mermaid
flowchart TB
    DISP["M1: fsp_dispatcher\nDIR_* · FS_* · FILE_* · FOLDER_* · SEARCH_*"]

    subgraph M3_ENGINE["Phân hệ M3 — Đồng bộ tập trung qua fsp_vfs_lock()"]
        VFS["fsp_vfs.c\n• fsp_vfs_normalize_virtual (Sans-IO)\n• vfs_resolve (realpath + inside_root)\n• fsp_vfs_open_parent (openat + O_NOFOLLOW)\n• DIR_PWD/CHANGE/LIST/MKDIR\n• FS_DELETE/RENAME/COPY/MOVE"]
        XFER["fsp_transfer.c\n• Active Upload Registry (uploads list)\n• fsp_transfer_path_busy (409 guard)\n• Upload 64KB (.part + CRC32 + linkat)\n• Download 64KB (re-check READ/chunk)\n• Folder 2-Phase Manifest (parse/apply/build)"]
        SRCH["fsp_search.c\n• search_by_name (ASCII CI + ext)\n• Zero-Leak walk_files (<= 100)"]

        XFER -->|"fsp_vfs_lock / resolve / open_parent"| VFS
        VFS -.->|"fsp_transfer_path_busy (409)"| XFER
        SRCH -->|"fsp_vfs_lock / resolve / open_parent"| VFS
    end

    M2["M2: Session · Perm · User\n(g_perm_lock -> g_user_lock)"]
    DISK[("POSIX Filesystem\n./storage/server_root/")]

    DISP --> VFS & XFER & SRCH
    VFS & XFER & SRCH -->|"Kiểm phiên & quyền + đồng bộ metadata"| M2
    VFS & XFER & SRCH <-->|"openat/mkdirat/unlinkat/renameat/linkat\n(O_NOFOLLOW | O_CLOEXEC)"| DISK
```

> **Nguyên tắc vàng tách biệt khóa & I/O mạng (`NFR-C2`):** M3 **chỉ giữ `fsp_vfs_lock()` trong lúc chạm đĩa và đồng bộ metadata M2**, và **luôn mở khóa trước khi gọi `fsp_send_response()` / `fsp_send_error()` hoặc chờ nhận `FILE_CHUNK` tiếp theo**. Nhờ đó, 1 client mạng chậm đang download 500 MB không bao giờ chặn `DIR_LIST` hay `mkdir` của các client khác!

---

## 2. SƠ ĐỒ MÁY TRẠNG THÁI (STATE MACHINES)

### 2.1. Máy trạng thái 1 — Vòng đời Phiên Upload 1 Tệp (`fsp_upload_t` trong `fsp_transfer.c`)

```mermaid
stateDiagram-v2
    [*] --> Idle: "ctx->upload == NULL"
    Idle --> Rejected: "Thiếu WRITE (403) / Trùng đích hoặc busy (409)\n/ Đuôi .part (403) / size < 0 (400)"
    Rejected --> Idle
    Idle --> Staging: "FILE_UPLOAD_REQ OK:\nopenat(.part, O_EXCL|O_NOFOLLOW)\nThêm vào uploads list, cấp transfer_id"

    state Staging {
        [*] --> ExpectingChunk
        ExpectingChunk --> ExpectingChunk: "FILE_CHUNK hợp lệ:\nsession+WRITE OK, id/index/total/size/CRC32 khớp\n-> fwrite(), received += size, index++"
        ExpectingChunk --> ReadyToCommit: "index == total && received == size"
    }

    Staging --> Aborted: "Sai CRC32 / sai thứ tự / mất WRITE (403) /\nhết phiên (401) / lỗi fwrite (500) /\nlogout / re-login / đứt TCP (on_disconnect)"
    Aborted --> Idle: "abort_locked(): fclose + unlinkat(.part)\n+ gỡ khỏi uploads + free(u)"

    Staging --> Committing: "FILE_UPLOAD_FINISH (khớp id, đủ chunk)"
    Committing --> Aborted: "Mất WRITE / lỗi fclose / lỗi perm_register\n/ linkat EEXIST (409) -> rollback perm"
    Committing --> Committed: "fsp_perm_register_inherit() OK\n-> linkat(.part -> leaf) OK\n-> abort_locked() xóa .part"
    Committed --> Idle: "Trả 201 {path}"
```

### 2.2. Máy trạng thái 2 — Cơ chế Xử lý Trùng tên & Rollback Backup (`FS_COPY` / `FS_MOVE`)

```mermaid
stateDiagram-v2
    [*] --> ValidatePaths: "Resolve src & dst + chặn tự lồng (400) + chặn gốc (403) + kiểm busy (409)"
    ValidatePaths --> CheckDestExist: "Kiểm quyền src & dst_parent OK"
    CheckDestExist --> ExecuteDirect: "Đích chưa tồn tại"
    CheckDestExist --> ConflictDecision: "Đích đã tồn tại (disk hoặc perm)"

    ConflictDecision --> Fail409: "conflict == fail -> 409"
    ConflictDecision --> PickUnique: "conflict == rename -> pick_unique_dest() ' (1)..(999)'"
    PickUnique --> ExecuteDirect
    ConflictDecision --> StageBackup: "conflict == overwrite:\nkiểm cùng kiểu + WRITE toàn cây đích"

    StageBackup --> ExecuteOver: "Đổi tên đích cũ -> .fsp_bak.part (đĩa + perm)"
    ExecuteDirect --> Success20x: "Thực hiện copy/move + đăng ký/đổi tên perm"
    ExecuteOver --> CommitClean: "Copy/Move mới thành công -> xóa hẳn .fsp_bak.part"
    ExecuteOver --> RollbackBak: "Lỗi giữa chừng -> xóa rác mới + khôi phục .fsp_bak.part -> đích cũ"
    CommitClean --> Success20x
    RollbackBak --> ErrorReply
    Fail409 --> ErrorReply
    Success20x --> [*]
    ErrorReply --> [*]
```

---

## 3. SƠ ĐỒ TUẦN TỰ CÁC LUỒNG CHÍNH (DOWNLOAD FILE & FOLDER TRANSFER 2 PHA)

### 3.1. Download File 64 KB có Kiểm tra Quyền Động Từng Chunk (`UC09`)

```mermaid
sequenceDiagram
    participant C as Client (M4)
    participant T as fsp_transfer (M3)
    participant M2 as Session & Perm (M2)
    participant D as Disk (server_root)

    C->>T: FILE_DOWNLOAD_REQ {token, path}
    T->>T: fsp_vfs_lock() -> vfs_resolve(exists) -> fsp_can_access(READ)
    T->>D: openat(parent, leaf, O_RDONLY|O_NOFOLLOW|O_NONBLOCK) -> fstat(S_ISREG)
    T->>T: fsp_vfs_unlock() (NHẢ KHÓA trước khi gửi mạng!)
    T-->>C: 200 {transfer_id, size, total_chunks}

    loop i = 0 .. total_chunks - 1 (bộ đệm cố định 88 + 64KB)
        T->>M2: valid_session() && fsp_can_access(READ)
        alt Hết phiên (401) hoặc bị thu hồi READ giữa chừng (403)
            T-->>C: ERROR_RESP 401 / 403 (dừng truyền ngay!)
        else Vẫn hợp lệ
            T->>D: fread(64KB) -> tính CRC32 -> đóng FileChunkHeader 88B
            T-->>C: Frame FILE_CHUNK [hdr 88B][dữ liệu <= 64KB]
        end
    end
    T->>D: fclose(fp)
```

### 3.2. Truyền Thư mục 2 Pha (`FOLDER_UPLOAD_REQ` & `FOLDER_DOWNLOAD_REQ` — `UC10`, `UC11`)

```mermaid
sequenceDiagram
    participant C as Client (M4)
    participant T as fsp_transfer (M3)
    participant M2 as Perm (M2)
    participant D as Disk

    Note over C,D: UC10 — Upload Thư mục (Pha 1: Khung thư mục -> Pha 2: Từng file)
    C->>T: FOLDER_UPLOAD_REQ\n{"token":...,"path":"/home/an/BaoCao"}\nd\tsub\nf\tsub/a.txt\t100
    T->>T: manifest_parse() (Sans-IO: cha trước con, không .., <= 1024)
    T->>T: manifest_apply(): preflight tất cả path -> mkdirat + perm_register_inherit\n(lỗi giữa chừng -> rollback LIFO xóa sạch dir & perm vừa tạo)
    T-->>C: 201 {"dirs":2}
    loop Từng file trong manifest
        C->>T: UC08 (FILE_UPLOAD_REQ -> FILE_CHUNK* -> FILE_UPLOAD_FINISH)
    end

    Note over C,D: UC11 — Download Thư mục Zero-Leak (Pha 1: Manifest lọc READ -> Pha 2: Từng file)
    C->>T: FOLDER_DOWNLOAD_REQ {token, path}
    T->>D: manifest_build(): walk_manifest() bỏ symlink & .part
    T->>M2: Kiểm fsp_can_access(READ) từng nút (từ chối -> skipped++, không duyệt con!)
    T-->>C: 200 {"count":N,"skipped":K}\nd\tsub\nf\tsub/a.txt\t100
    loop Từng file trả về
        C->>T: UC09 (FILE_DOWNLOAD_REQ -> nhận FILE_CHUNK*)
    end
```

---

## 4. SÁU QUYẾT ĐỊNH KIẾN TRÚC CỐT LÕI CỦA M3 (TƯ DUY TĂNG TIẾN + HỆ THỐNG THẬT)

### AD-M3-01: Phối hợp `realpath()` + Descriptor Walk `openat(..., O_NOFOLLOW)` vs `chroot()`

* **Ý tưởng ban đầu (Naive):** Chỉ kiểm tra chuỗi `strstr(path, "..") == NULL`, hoặc gọi `chroot("./storage/server_root")`.
* **Tại sao cả hai cách ngây thơ đều gãy?**
  * `strstr("..")` bỏ lọt symlink trỏ ra ngoài và chặn nhầm cả tên tệp hợp lệ kiểu `report..v2.pdf`!
  * `chroot()` đòi hỏi quyền `root` (`CAP_SYS_CHROOT`) — không chạy được dưới user thường trên Linux/WSL2 và khóa luôn khả năng mở `storage/users.json` nằm ngoài `server_root`!
* **Hệ thống thực tế làm gì?** **OpenSSH `sftp-server`**, **Apache/Nginx**, và **container runtimes (`runc`)** dùng kỹ thuật *capability-based path traversal*: mở thư mục gốc lấy `root_fd`, rồi đi từng bước bằng `openat(..., O_NOFOLLOW)` và `*at()`.
* **Quyết định của FSP M3:** Kết hợp `fsp_vfs_normalize_virtual()` (chuẩn hóa ảo) → `vfs_resolve()` (`realpath()` + `inside_root()` kiểm ranh giới) → `fsp_vfs_open_parent()` (`openat` từng thành phần với `O_NOFOLLOW | O_CLOEXEC`). Vừa chạy mượt dưới user thường, vừa chặn cả Path Traversal lẫn TOCTOU symlink replacement!

---

### AD-M3-02: Streaming 64 KB + Không ACK Từng Chunk vs Stop-and-Wait ACK Mỗi Chunk

* **Ý tưởng ban đầu (Naive):** Client gửi 1 chunk 64 KB → đứng chờ server gửi lại `ACK` → mới gửi chunk tiếp theo (*Stop-and-Wait*).
* **Tại sao nó cực chậm trên mạng thật?** Trên đường truyền có độ trễ RTT = 20 ms, gửi file 500 MB (8.000 chunk) theo kiểu chờ ACK từng chunk sẽ tốn ít nhất `8.000 × 20 ms = 160 giây` chỉ để ngồi chờ mạng rỗng!
* **Hệ thống thực tế làm gì?** Bản thân **TCP đã có cửa sổ trượt (Sliding Window), ACK và kiểm soát tắc nghẽn**; HTTP/1.1 upload body và SFTP pipelined write gửi liên tục dòng dữ liệu mà không chờ ACK tầng ứng dụng ở từng block nhỏ.
* **Quyết định của FSP M3 ([SDD §3.4](../../pdf-document/SDD.md#34-bảng-sự-kiện-hợp-đồng-giữa-4-thành-viên)):** Client gửi nối tiếp các frame `FILE_CHUNK` (64 KB) mà **không cần `ACK` từng chunk**, chỉ cần 1 lần xác nhận cuối cùng `FILE_UPLOAD_FINISH`. Nếu chunk `k` bị lỗi CRC32 hay sai thứ tự, server lập tức hủy phiên, xóa `.part`, và gửi `ERROR_RESP 400`.

---

### AD-M3-03: Commit Nguyên tử Bằng `linkat()` No-Clobber vs `rename()`

* **Ý tưởng ban đầu (Naive):** Upload xong vào `report.pdf.part` rồi gọi `rename("report.pdf.part", "report.pdf")`.
* **Lỗ hổng tinh vi dưới tải đồng thời:** Giả sử 2 client cùng kiểm tra thấy `report.pdf` chưa tồn tại ở thời điểm `t0` (hoặc có tiến trình khác tạo `report.pdf` trước lúc `upload_finish`). Lệnh `rename()` của POSIX sẽ **âm thầm xóa đè** tệp đích mà không báo lỗi — vi phạm `FR-3.5` (upload trùng tên phải trả `409`, không ghi đè)!
* **Quyết định của FSP M3 (`fsp_transfer.c`):** Dùng **`linkat(parent_fd, part, parent_fd, leaf, 0)`** rồi mới `unlinkat(parent_fd, part, 0)`. Theo chuẩn POSIX, `linkat()` **từ chối nguyên tử với `EEXIST`** nếu tên đích đã tồn tại → `upload_finish()` rollback metadata quyền vừa đăng ký và trả chuẩn **`409 Conflict`**!

---

### AD-M3-04: Truyền Thư mục 2 Pha (Manifest-First) vs Nén `.tar` On-The-Fly

* **So sánh 2 cách ngoài thị trường:**
  * *Tar streaming (`tar | ssh`):* Nhanh, ít RTT nhưng đòi hỏi tự viết/nhúng bộ phân tích định dạng POSIX tar (phức tạp, khó lọc từng tệp theo quyền `READ` kèm báo `skipped`, khó cập nhật thanh tiến trình `%` từng tệp rõ ràng trên GUI).
  * ***Manifest-First 2 Pha (`rsync`-style / FSP M3):*** Pha 1 gửi danh sách phẳng (`d\t...`, `f\t...\tsize`) để dựng toàn bộ khung thư mục (kể cả thư mục rỗng!) và kiểm tra toàn vẹn trước; Pha 2 tái sử dụng 100% luồng truyền file 64 KB đã được kiểm thử chặt chẽ.
* **Lợi ích thực tế:** Không nhân bản code truyền file, dễ rollback Pha 1 khi đụng tên trùng, dễ lọc quyền Zero-Leak và báo chính xác `skipped` cho client (`UC11`), và GUI cập nhật `%` cho từng tệp cực kỳ mượt.

---

### AD-M3-05: Sao chép & Di chuyển Phía Server (`FS_COPY`/`FS_MOVE`) + Backup `.fsp_bak.part` vs Client Download-rồi-Upload

* **Ý tưởng ban đầu (Naive):** Để copy một thư mục 200 MB trên server, client tải hết 200 MB về máy mình rồi upload ngược 200 MB lên thư mục mới! → Tốn gấp đôi băng thông mạng và chậm gấp hàng chục lần.
* **Hệ thống thực tế làm gì?** Google Drive, S3 (`CopyObject`), WebDAV (`COPY`/`MOVE`) đều thực hiện hoàn toàn ở phía server.
* **Quyết định của FSP M3:**
  * `FS_MOVE` dùng `renameat()` xuyên thư mục trong thời gian `O(1)` (chỉ đổi entry thư mục, không chép dữ liệu!) kèm cập nhật metadata cây con qua `fsp_perm_rename()`.
  * `FS_COPY` streaming 64 KB cục bộ ngay trên đĩa server (lọc Zero-Leak theo `READ` và đếm `skipped`), cộng thêm cơ chế **Backup Staging (`.fsp_bak.part`)** khi `conflict == "overwrite"` để nếu lỗi ở tệp thứ 9/10 thì thư mục đích cũ vẫn được khôi phục nguyên vẹn 100%!

---

### AD-M3-06: Duyệt Cây Trực tiếp (`walk_files`) cho `SEARCH_QUERY` vs Duy trì Search Index Riêng

* **Hệ thống thực tế làm gì?** Hệ thống triệu file dùng Elasticsearch / SQLite FTS5 / `inotify` index.
* **Tại sao FSP M3 chọn duyệt trực tiếp `walk_files()` với trần 100 kết quả?**
  * Kho đồ án `< 1.000` tệp → `readdir` + `fstatat` trong bộ đệm dentry của Linux mất chỉ vài mili-giây (dư sức đạt `NFR-B3 ≤ 1s`).
  * **Nguồn sự thật duy nhất (Zero Index Drift):** Không bao giờ xảy ra lỗi chỉ mục lệch với đĩa sau khi `mv`/`rm`/`copy` hay crash server.
  * Tôn trọng 100% mô hình phân quyền động theo thời gian thực (`fsp_can_access(READ)` ngay tại thời điểm tìm kiếm).

---

> **Bước tiếp theo:** Mở [03-low-level-design.md](03-low-level-design.md) để mổ xẻ cấu trúc dữ liệu, luồng E2E Happy + Error, tối ưu low-level trong C11, SOLID/Patterns/TDD, kết quả 6 suite CTest của M3 (gồm 500 MB O(1) RSS), giới hạn hiện tại và lộ trình tiến hóa trong tương lai.
