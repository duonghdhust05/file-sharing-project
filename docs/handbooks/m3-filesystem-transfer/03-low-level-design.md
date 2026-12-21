# ⚙️ M3 — LOW-LEVEL DESIGN (LLD): VFS, TRANSFER & SEARCH
## Cấu trúc Dữ liệu, Luồng E2E (Happy + Error), Tối ưu C11, SOLID/Patterns/TDD, Kết quả & Lộ trình Tiến hóa
### Phụ trách: Vũ Nhật Minh Dương (`20235925`) · Nhánh: `feat/m3-filesystem-transfer`

> **Mục tiêu tài liệu:** Đi sâu vào thiết kế mức chi tiết của M3 (`fsp_vfs.c`, `fsp_transfer.c`, `fsp_search.c`): bố cục struct, quản lý file descriptor, luồng E2E (Happy Path + mọi nhánh lỗi/rollback), các tối ưu low-level POSIX, Design Patterns/SOLID/TDD, kết quả đo kiểm thực tế (kể cả roundtrip **500 MB giữ RSS `2628 KiB`**), giới hạn kỹ thuật và lộ trình tiến hóa tương lai.
>
> **Đọc trước:** [01-domain-core-knowledge.md](01-domain-core-knowledge.md) · [02-high-level-design.md](02-high-level-design.md).

---

## 1. CẤU TRÚC DỮ LIỆU, TÀI NGUYÊN & SỞ HỮU BỘ NHỚ

| Cấu trúc | Tệp định nghĩa | Cấp phát & Khóa bảo vệ | Trường cốt lõi & Bất biến sống còn (Invariants) |
| :--- | :--- | :--- | :--- |
| **`fsp_upload_t`** | [fsp_transfer.c](../../../src/server/fsp_transfer.c) | Heap (`calloc`), nối vào danh sách `static fsp_upload_t *uploads` dưới `fsp_vfs_lock` và gắn vào `ctx->upload` | `id[64]` (16B CSPRNG hex), `token[65]`, `path[512]`, `parent_path[512]`, `leaf[512]`, `part[517]`, `owner`, `size/total/index/received`, `parent_fd` (giữ fd thư mục cha để `linkat`/`unlinkat` không dính TOCTOU!), `FILE *fp`. Tối đa **1 upload hoạt động / kết nối**. |
| **`fsp_server_manifest_entry_t`** | [fsp_transfer.h](../../../include/server/fsp_transfer.h) | Mảng do caller cấp phát (tối đa `FSP_MANIFEST_MAX_ENTRIES = 1024`) | `bool is_dir`, `char path[512]` (đường dẫn tương đối chuẩn, không `.`/`..`/`.part`), `uint64_t size` (`0` với dir). Cha luôn đứng trước con. |
| **`copy_ctx_t` & `copy_created_t`** | [fsp_vfs.c](../../../src/server/fsp_vfs.c) | `buf` (64 KB `malloc`) + mảng nhật ký `created[1024]` (`calloc`) cục bộ trong `handle_fs_copy()` | Ghi lại mọi file/dir mới tạo trong lượt copy để `copy_rollback_created()` xóa ngược LIFO cả đĩa lẫn quyền nếu gặp lỗi giữa chừng. |
| **`fsp_search_result_t`** & **`search_walk_t`** | [fsp_search.h](../../../include/server/fsp_search.h) / `.c` | `results[100]` (`calloc` trong `handle_search`), `search_walk_t` trên stack | `path[512]`, `uint64_t size`, `uint32_t owner_id` (được đổi sang `username` bởi `resolve_owner_name` trước khi gửi TSV). |
| **`vfs_lock`** | [fsp_vfs.c](../../../src/server/fsp_vfs.c) | `static pthread_mutex_t` (phơi qua `fsp_vfs_lock/unlock`) | Khóa tầng ngoài cùng của hệ thống: **`fsp_vfs_lock` → `g_perm_lock` → `g_user_lock`**. Tuyệt đối không giữ trong khi đọc/ghi socket. |

---

## 2. LUỒNG E2E CHI TIẾT: HAPPY PATH + TOÀN BỘ NHÁNH ERROR / EXCEPTION

### 2.1. Truy vết E2E Luồng Upload 1 Tệp (`UC08` — từ `FILE_UPLOAD_REQ` đến `201 Created`)

```mermaid
flowchart TD
    U1["1. FILE_UPLOAD_REQ: authenticate() (ctx->token) & kiểm !ctx->upload (409) & size >= 0 (400)"]
    U1 --> U2["2. fsp_vfs_lock() -> vfs_resolve(exists=false) -> chặn '/' & '.part' (403)"]
    U2 --> U3["3. Kiểm fsp_can_access(parent, WRITE) (403) & !fsp_transfer_path_busy(path) (409)"]
    U3 --> U4["4. fsp_vfs_open_parent() -> fstatat(NOFOLLOW) & fsp_perm_get_meta() -> có rồi thì 409"]
    U4 --> U5["5. openat(parent_fd, '<leaf>.part', O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC)"]
    U5 --> U6["6. Móc u vào uploads list, gán ctx->upload = u -> fsp_vfs_unlock() -> trả 200 {transfer_id}"]
    U6 --> U7["7. Lặp FILE_CHUNK (0..total-1): re-check session (401) & WRITE (403), kiểm id/index/size/CRC32 (400), fwrite()"]
    U7 --> U8["8. FILE_UPLOAD_FINISH: kiểm đủ total & received == size -> fsp_vfs_lock() -> re-check WRITE"]
    U8 --> U9["9. fclose(fp) -> fsp_perm_register_inherit(0644) -> linkat(parent_fd, .part, leaf)"]
    U9 --> U10["10. abort_locked(ctx) xóa .part, đóng parent_fd, gỡ uploads -> fsp_vfs_unlock() -> trả 201 {path}"]
```

### 2.2. Ma trận Toàn bộ Nhánh Lỗi & Ngoại lệ của M3 (Fail-Closed & Rollback)

| Nhóm lệnh | Tình huống lỗi / Đối kháng | Cơ chế xử lý thực tế trong M3 | Kết quả / Rollback | NFR / Probe |
| :--- | :--- | :--- | :--- | :---: |
| **Path & Sandbox** | `../../../../etc/passwd`, `cd ../../..`, symlink thoát gốc, dangling symlink, tên có ký tự điều khiển `<32`/`127` | `fsp_vfs_normalize_virtual()` + `vfs_resolve()` + `fsp_vfs_open_parent(O_NOFOLLOW)` | **`403`** (escape/symlink) hoặc **`400`** (control char); `cwd` giữ nguyên. | **Probe 5**, `NFR-E1` |
| **Đường dẫn bảo vệ** | Xóa/đổi tên/move/ghi đè `/`, `/home`, `/groups`, `/home/<user>`, `/groups/group_<gid>`, hoặc file `.part` | `is_protected_vfs_path()` & `temporary_name()` | **`403 Forbidden`**. | `NFR-E1`, `NFR-E2` |
| **Xung đột đang upload** | `mkdir`, `rm`, `mv`, `cp`, hoặc upload thứ 2 đụng tệp/thư mục cha của upload đang chạy | `fsp_transfer_path_busy()` dưới `fsp_vfs_lock` | **`409 Conflict`** — bảo vệ toàn vẹn tệp đang nhận. | `NFR-C2`, `NFR-G5` |
| **Xóa & Đổi tên** | Xóa thư mục không rỗng; lỗi `unlinkat()` sau khi xóa perm; lỗi `renameat()` sau khi đổi perm | Kiểm tra thư mục rỗng trước; lỗi `unlinkat` → gọi `restore_meta(&backup)` khôi phục đủ ACL/group; lỗi `renameat` → gọi ngược `fsp_perm_rename(dst, src)` | Không bao giờ lệch giữa Disk và `permissions.json` (`409` / `500`). | `B3`, `NFR-A5` |
| **Copy / Move trùng đích** | Copy/Move thư mục vào chính con của nó (`400`); file đè dir (`409`); overwrite cây chứa tệp không có `WRITE` (`403`); lỗi giữa lúc copy | `is_same_or_descendant_vpath`, `check_overwrite_dir_tree`, staged backup `.fsp_bak.part`, `copy_rollback_created()` | Khôi phục sạch đích cũ từ `.fsp_bak.part`, xóa rác mới tạo. | `FR-2.7`, `FR-2.8` |
| **Upload Chunk hỏng** | Lật 1 bit payload chunk, sai `transfer_id`, lệch `chunk_index`, gửi thừa/thiếu byte, sai `total_chunks` | `upload_chunk()` kiểm toàn bộ 9 điều kiện trước `fwrite()` | Gọi `error_reply(..., cancel=true)` → `fsp_transfer_abort()` xóa `.part`, trả **`400`**. | **Probe 4**, `NFR-A2/A3` |
| **Upload mất quyền / đứt mạng** | Quyền `WRITE` bị thu hồi giữa chunk, token hết hạn, logout, re-login, hoặc đứt TCP | Kiểm lại mỗi chunk + `on_disconnect()` cleanup hook | Hủy phiên upload, xóa sạch `.part` (`CHECK_NO_PART_FILES`). | `NFR-D1`, `NFR-A3` |
| **Race lúc commit Upload** | Đích bất ngờ xuất hiện trước `linkat()` | `linkat()` trả `EEXIST` → `fsp_perm_remove(u->path)` → `abort_locked()` xóa `.part` | Không ghi đè tệp có sẵn, trả **`409`**. | `FR-3.5`, `NFR-A3` |
| **Download tệp đặc biệt / mất quyền** | Mở FIFO/symlink; quyền `READ` bị thu hồi hoặc file bị cắt ngắn giữa chừng | `O_NOFOLLOW | O_NONBLOCK` + kiểm `S_ISREG`; mỗi chunk kiểm lại `valid_session` & `fsp_can_access(READ)` & `fread == wanted` | Trả `400`/`401`/`403`/`500`, đóng `fp` sạch sẽ. | `NFR-E2`, `NFR-D1` |
| **Folder Manifest dị dạng** | Đường dẫn tuyệt đối, `..`, `.part`, con đứng trước cha, trùng path, `> 1024` mục, vượt 128 KB | `manifest_parse()` & `manifest_apply()` preflight + rollback LIFO mảng `created[]` | Từ chối `400`/`403`/`409`/`413`; rollback sạch không để lại thư mục nửa vời. | `UC10`, `UC11` |
| **Tìm kiếm Zero-Leak** | Keyword rỗng/control char; tệp `PRIVATE` khớp từ khóa; vượt 100 kết quả | `search_by_name()` kiểm `fsp_can_access(READ)`, cắt cứng tại `limit = 100` | Tệp không có `READ` không bao giờ xuất hiện (`[]`). | `UC12`, `NFR-E2` |

---

## 3. ĐƠN GIẢN HÓA & TỐI ƯU HÓA LOW-LEVEL TRONG C11

### 3.1. Bảy Tối ưu Low-Level Thực tế trong Mã nguồn M3

1. **Giữ `parent_fd` Mở Trong Suốt Phiên Upload (`fsp_upload_t.parent_fd`):**
   * Thay vì phân giải lại đường dẫn chuỗi trên mỗi chunk hay khi `upload_finish` / `abort_locked` (tốn syscall và hở khe TOCTOU), `upload_begin()` giữ đúng 1 file descriptor thư mục cha (`O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC`). Mọi thao tác `linkat()` và `unlinkat(.part)` thao tác trực tiếp trên `parent_fd` với chi phí tối thiểu và an toàn tuyệt đối.
2. **Đệm Cố định 64 KB Trên Stack cho Download & Tái sử dụng 1 Buffer 64 KB cho Copy:**
   * `download_file()` dùng `uint8_t payload[88 + 65536]` cố định (0 `malloc`, 0 phân mảnh heap); `handle_fs_copy()` cấp phát đúng 1 buffer `c.buf = malloc(65536)` dùng chung cho toàn bộ hàng trăm tệp trong cây thư mục copy!
3. **Hàm Chuyển 64-bit Big-Endian Độc lập Nền tảng (`read_u64`/`write_u64` trong `fsp_transfer.c`):**
   * Chuẩn POSIX chỉ có `htonl`/`ntohl` (32-bit), còn `htobe64` là tiện ích phi chuẩn Linux/BSD bị ẩn dưới `-std=c11 -Wpedantic`. M3 viết 2 hàm 6 dòng dịch bit tường minh trên `unsigned char*` → vừa chuẩn C11 100%, vừa an toàn alignment (không UB)!
4. **Mở Tệp Download với `O_NONBLOCK` (`download_file`):**
   * Một chi tiết cực kỳ tinh vi của POSIX: nếu trên đĩa lỡ có một named pipe (FIFO), gọi `openat(..., O_RDONLY)` bình thường sẽ **treo vĩnh viễn** chờ bên ghi! Thêm `O_NONBLOCK` giúp `openat()` trả về ngay lập tức, sau đó `fstat()` phát hiện `!S_ISREG(st.st_mode)` và từ chối sạch với `400`!
5. **Bàn giao Quyền Sở hữu `fd` Nhất quán Cho `fdopendir()`:**
   * Các hàm đệ quy `list_directory()`, `walk_manifest()`, `walk_files()` đều tuân 1 luật duy nhất: **hàm được gọi nhận quyền sở hữu `fd` và chịu trách nhiệm đóng trên MỌI nhánh** (nếu `fdopendir(fd)` lỗi thì gọi `close(fd)`, ngược lại gọi `closedir(dir)` tự đóng `fd`). Nhờ vậy tuyệt đối không có lỗi *double-close* hay rò rỉ FD (`CHECK_NO_FD_LEAK`).
6. **Bỏ Qua Toàn Bộ Cây Con Không Có Quyền `READ` Trong `manifest_build()`:**
   * Khi gặp thư mục con mà user không có quyền `READ`, `walk_manifest()` tăng `writer->skipped++` và `continue` ngay — không mở `openat()` đi sâu vào trong, vừa đảm bảo Zero-Leak vừa tránh tốn I/O thừa.
7. **Tính Nhẩm `chunk_count(size)` Không Tràn Số Nguyên:**
   * Thay vì `(size + 65535) / 65536` (bị tràn số nếu `size` gần `UINT64_MAX`), M3 viết `size / FSP_DEFAULT_CHUNK_SIZE + (size % FSP_DEFAULT_CHUNK_SIZE != 0)` — không bao giờ wraparound và trả đúng `0` chunk cho tệp rỗng `0 byte`!

### 3.2. Design Patterns & SOLID Hiện thực trong M3

* **Design Patterns:**
  * *Sans-IO Core Pattern:* `fsp_vfs_normalize_virtual()` và `manifest_parse()` tách sạch khỏi hệ thống tệp để test tốc độ cao và tái sử dụng (M2 gọi trực tiếp `fsp_vfs_normalize_virtual`).
  * *Unit of Work / Compensation Log:* Mảng `created[]` trong `manifest_apply()` & `copy_ctx_t` ghi vết mọi đối tượng đã tạo để rollback ngược LIFO khi lỗi; `.fsp_bak.part` đóng vai trò shadow copy cho overwrite an toàn.
  * *Context Object Pattern:* `copy_ctx_t`, `manifest_writer_t`, `search_walk_t` gom toàn bộ trạng thái đệ quy vào 1 con trỏ struct gọn gàng thay vì truyền 8–10 tham số qua mỗi tầng gọi đệ quy.
  * *Single-Exit Cleanup:* Mọi hàm nặng tài nguyên (`handle_vfs`, `handle_fs_copy`, `upload_begin`, `manifest_apply`, `fsp_vfs_prepare_home`) dùng nhãn `unlock:` / `cleanup:` / `done:` đóng sạch `fd`, nhả `vfs_lock`, và `free()`.
* **SOLID trong C11:**
  * **S (SRP):** Tách 3 tệp rõ nhiệm vụ: `fsp_vfs` (sandbox & namespace ops) · `fsp_transfer` (chunked I/O & folder manifest) · `fsp_search` (truy vấn tên tệp).
  * **O (OCP):** Khi mở rộng `FS_COPY`/`FS_MOVE` và `conflict` modes (`fail`/`rename`/`overwrite`), không cần đụng tới `fsp_transfer.c` hay `fsp_search.c`.
  * **D (DIP):** M3 giao tiếp với M2 qua các hàm giao diện trong `fsp_perm.h`, `fsp_session.h`, `fsp_user.h` và tự đăng ký handler vào M1 qua `fsp_vfs_register_handlers()`, `fsp_transfer_register_handlers()`, `fsp_search_register_handlers()`.

---

## 4. KẾT QUẢ ĐÃ KIỂM CHỨNG THỰC TẾ (6 SUITE CTEST CỦA M3)

| CTest Target | Tệp test | Số hàm test | Điểm kiểm chứng nổi bật trên `HEAD` | Trạng thái CI |
| :--- | :--- | :---: | :--- | :---: |
| **`FSP_Probe5_VFS`** | [test_vfs.c](../../../tests/test_vfs.c) | **6** | Đường dẫn hợp lệ, **Probe 5** (`../../etc/passwd`, `cd ../../..`, symlink thoát gốc, dangling symlink → `403`), biên bộ đệm `511/512/1024B`, control chars, tự tạo storage khi thiếu. | ✅ Release / ASan / TSan |
| **`FSP_M3_VFS_Commands`** | [test_vfs_commands.c](../../../tests/test_vfs_commands.c) | **14** | `pwd/cd/ls/mkdir/rm/mv`, rollback khi DB hoặc đĩa lỗi (`restore_meta`), 5 client đồng thời, Group Workspace & thừa hưởng quyền cha, `FS_MOVE` xuyên thư mục, `FS_COPY` file/dir Zero-Leak, cả 3 chế độ `fail`/`rename`/`overwrite` + rollback, `DIR_LIST` lớn chạm biên `413`. | ✅ Release / ASan / TSan |
| **`FSP_Probe4_Transfer`** | [test_transfer.c](../../../tests/test_transfer.c) | **12** | Roundtrip 0B/nhỏ/nhiều chunk; **Probe 4** (lật 1 bit chunk → `400` + sạch `.part`); no-clobber `linkat` (`409`); chunk trùng/sai thứ tự/thu hồi quyền giữa luồng; đụng `rm`/`mv` đang upload (`409` busy); đứt kết nối/logout xóa `.part`; truyền đồng thời nhiều client; boundary fuzz chunk header. | ✅ Release / ASan / TSan |
| **`FSP_M3_Transfer_Large`** | `fsp_test_transfer --large` | **1** | **Roundtrip thực tế tệp 500 MB** kiểm chứng khớp byte và **RSS RAM phẳng (`2628 KiB`, ngưỡng tăng < 16 MiB — `NFR-B1`)**. | ✅ Release |
| **`FSP_M3_Folder_Transfer`** | [test_folder_transfer.c](../../../tests/test_folder_transfer.c) | **9** | Sans-IO `manifest_parse`, roundtrip cây thư mục nhiều cấp (gồm thư mục rỗng), lọc `READ` + báo `skipped` Zero-Leak, rollback Pha 1 khi đụng lỗi, lỗi file giữa Pha 2, biên 1024 mục / 128 KB, 5 client đồng thời, dính/tách frame TCP. | ✅ Release / ASan / TSan |
| **`FSP_M3_Search`** | [test_search.c](../../../tests/test_search.c) | **7** | Tìm chuỗi con CI + lọc đuôi `.pdf`/`pdf` (không khớp `notpdf`), Zero-Leak tệp `PRIVATE`, tải ngay từ đường dẫn kết quả, 5 client đồng thời, trần cứng `100` kết quả. | ✅ Release / ASan / TSan |

---

## 5. GIỚI HẠN KỸ THUẬT HIỆN TẠI (KNOWN LIMITS)

1. **Một khóa toàn cục `fsp_vfs_lock` cho mọi thao tác metadata/namespace & `FS_COPY` cục bộ:**
   * Dù truyền mạng (`FILE_CHUNK` upload/download) **không giữ `fsp_vfs_lock`** nên nhiều client upload/download song song mượt mà, thao tác `FS_COPY` tệp lớn cục bộ hiện vẫn giữ `vfs_lock` trong lúc chép 64 KB trên đĩa → nếu copy 1 tệp 500 MB cục bộ trên server sẽ tạm chặn `mkdir`/`ls` của client khác cho đến khi copy xong.
2. **Không hỗ trợ Truyền tiếp (Resume Upload/Download — SRS §5.3):** Ngắt kết nối là xóa sạch `.part`, phải truyền lại từ đầu.
3. **Chưa kiểm SHA-256 toàn tệp trên wire (`FR-3.6` = `COULD`):** Mới kiểm CRC32 cho từng chunk 64 KB và từng frame 42B.
4. **Trần tĩnh cho `DIR_LIST` (128 KB), Folder Manifest (`1024` mục), và `SEARCH_QUERY` (`100` kết quả):** Phù hợp kho đồ án `< 1.000` tệp, chưa hỗ trợ phân trang (pagination).
5. **Duyệt cây tìm kiếm $O(\text{tổng số tệp})$ mỗi lần gọi `SEARCH_QUERY`:** Sẽ chậm nếu kho phình lên hàng trăm nghìn tệp.

---

## 6. LỘ TRÌNH TỐI ƯU & TIẾN HÓA TƯƠNG LAI (LLD → HLD → PRODUCTION)

```mermaid
flowchart LR
    NOW["Hiện tại (As-Built v1.0)<br/>VFS Sandbox + O_NOFOLLOW<br/>64KB Streaming + linkat<br/>Global vfs_lock · Linear Search"]
    P1["Pha 1: Tối ưu LLD<br/>• Copy-on-Write / copy_file_range() (Linux)<br/>• Giảm giữ vfs_lock khi FS_COPY (dùng busy reservation)<br/>• Optional SHA-256 toàn file trong UPLOAD_FINISH<br/>• POSIX sendfile() cho Download zero-copy"]
    P2["Pha 2: Tiến hóa HLD<br/>• Khóa mịn theo cây đường dẫn (Path-Striped RWLock)<br/>• Resumable Upload (Chunk Bitmap + .part giữ TTL)<br/>• Paginated DIR_LIST & Search Index (SQLite FTS5)"]
    P3["Pha 3: Tầng Hệ thống Phân tán<br/>• Content-Addressed / Object Storage (S3/MinIO)<br/>• Deduplication theo SHA-256 chunk<br/>• Presigned Direct Transfer + Quota theo User"]

    NOW -->|"Trigger: File copy lớn chặn VFS<br/>hoặc cần tăng throughput LAN"| P1
    P1 -->|"Trigger: Mạng WAN hay rớt hoặc<br/>kho > 10.000 tệp"| P2
    P2 -->|"Trigger: Multi-node storage &<br/>hàng TB dữ liệu"| P3
```

| Pha | Điều kiện kích hoạt (Trigger) | Giải pháp nâng cấp cụ thể | Lợi ích kỹ thuật |
| :---: | :--- | :--- | :--- |
| **1 (LLD)** | `FS_COPY` tệp lớn (> 100 MB) giữ `vfs_lock` quá lâu gây trễ `DIR_LIST` của user khác | Tái sử dụng cơ chế `uploads` reservation (`busy` flag) để **nhả `vfs_lock` trong lúc chép 64 KB** sang `.part`, hoặc dùng syscall Linux **`copy_file_range()`** (chép thẳng trong kernel, thậm chí reflink tức thì `O(1)` trên Btrfs/XFS!). | Loại bỏ nghẽn `vfs_lock` khi copy tệp lớn; giảm một nửa số lần copy user↔kernel. |
| **1 (LLD)** | Muốn tăng thông lượng download & thêm toàn vẹn đầu-cuối (`FR-3.6`) | Tính nối tiếp SHA-256 song song khi ghi/đọc từng chunk (tái sử dụng `fsp_sha256`), đối soát ở `FILE_UPLOAD_FINISH`. | Phát hiện cả lỗi ghép sai thứ tự toàn tệp ngoài phạm vi CRC32 từng chunk. |
| **2 (HLD)** | Người dùng upload file lớn qua mạng Wi-Fi/WAN hay đứt giữa chừng | **Resumable Upload:** Giữ `.part` kèm file trạng thái `.part.meta` có TTL (ví dụ 24h), cho phép client hỏi `offset` đã nhận để gửi tiếp từ chunk `k` thay vì gửi lại từ chunk `0`. | Khắc phục giới hạn lớn nhất trên mạng không ổn định (cần cập nhật SRS & giao thức). |
| **2 (HLD)** | Kho vượt `> 10.000` tệp khiến `SEARCH_QUERY` vượt 1 giây (`NFR-B3`) và `DIR_LIST` vượt 128 KB | Dùng **SQLite FTS5** đồng bộ theo mọi lệnh `mkdir`/`upload`/`rm`/`mv`/`copy` (nhờ đã có điểm tập trung M3!), kèm phân trang `cursor`/`page_size`. | Tìm kiếm từ `O(N)` trên đĩa xuống `O(log N)` tức thì; mở khóa thư mục hàng chục nghìn tệp. |
| **3 (System)** | Triển khai nhiều server không dùng chung ổ đĩa cục bộ (Active-Active) | Chuyển dữ liệu blob từ `./storage/server_root` sang **Object Storage (MinIO/S3)** (lưu theo khóa nội dung SHA-256 để chống trùng dữ liệu — *deduplication*) và tách bảng cây thư mục ảo vào PostgreSQL. | Mở rộng dung lượng vô hạn và chạy nhiều server song song không cần khóa file cục bộ. |
