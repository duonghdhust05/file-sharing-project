# 💾 M3 — DOMAIN CORE KNOWLEDGE: VFS, TRANSFER & SEARCH
## Lộ trình Làm chủ Hệ thống Tệp POSIX, Chống TOCTOU, Streaming 64 KB & Tìm kiếm Zero-Leak (Low → High)
### Phụ trách: Vũ Nhật Minh Dương (`20235925`) · Nhánh: `feat/m3-filesystem-transfer`

> **Mục tiêu tài liệu:** Trang bị cho thành viên M3 nền tảng kiến thức hệ thống file POSIX chuyên sâu — từ cách ngăn chặn Path Traversal & Symlink TOCTOU bằng `*at()` + `O_NOFOLLOW`, đến kỹ thuật truyền file 500 MB chỉ tốn RAM `O(1)` với `.part` + `linkat()` no-clobber, truyền cây thư mục 2 pha (Manifest-First), sao chép/di chuyển có rollback nguyên tử, và tìm kiếm Zero-Leak.
>
> **Đọc trước:** [SRS.md](../../pdf-document/SRS.md) (`FR-2`..`FR-5`) và [Onboarding & Setup Guide](../common/onboarding-setup-guide.md).

---

## 1. BỨC TRANH VAI TRÒ CỦA M3 TRONG HỆ THỐNG FSP

**M3 là "động cơ lưu trữ và vận chuyển dữ liệu"** của server — nơi biến các yêu cầu mạng (từ M1) đã qua xác thực & kiểm quyền (từ M2) thành thao tác thật trên hệ thống tệp Linux an toàn 100%:

* **Bản đồ tệp tin thuộc sở hữu của M3 trên `HEAD`:**

| Thành phần trong M3 | Header | Triển khai C11 | Bộ Test Kiểm chứng |
| :--- | :--- | :--- | :--- |
| **VFS Sandbox & Lệnh FTP/Copy/Move** | [fsp_vfs.h](../../../include/server/fsp_vfs.h) | [fsp_vfs.c](../../../src/server/fsp_vfs.c) | [test_vfs.c](../../../tests/test_vfs.c), [test_vfs_commands.c](../../../tests/test_vfs_commands.c) |
| **Truyền File 64 KB & Thư mục Manifest** | [fsp_transfer.h](../../../include/server/fsp_transfer.h) | [fsp_transfer.c](../../../src/server/fsp_transfer.c) | [test_transfer.c](../../../tests/test_transfer.c), [test_folder_transfer.c](../../../tests/test_folder_transfer.c) |
| **Tìm kiếm Lọc theo Quyền (Zero-Leak)** | [fsp_search.h](../../../include/server/fsp_search.h) | [fsp_search.c](../../../src/server/fsp_search.c) | [test_search.c](../../../tests/test_search.c) |

* **Các yêu cầu sống còn M3 đảm nhận:** `UC04`–`UC12`, `FR-2.1`–`FR-2.8`, `FR-3.1`–`FR-3.5`, `FR-4.1`–`FR-4.4`, `FR-5.1`–`FR-5.4`, `NFR-A1`–`A3` (toàn vẹn 500 MB, CRC32 64 KB — Probe 4, `.part` atomic), `NFR-B1`/`B3` (RAM `O(1)`, phản hồi ≤ 1s), `NFR-C2` (`fsp_vfs_lock`), `NFR-D1` (cleanup `.part` khi đứt TCP), `NFR-E1` (Probe 5 — Sandbox 100%), `NFR-E2` (Zero-Leak `DIR_LIST`/`SEARCH_QUERY`/`FOLDER_DOWNLOAD_REQ`).

---

## 2. LỘ TRÌNH LÀM CHỦ KIẾN THỨC THEO 6 TẦNG (LOW → HIGH)

```mermaid
flowchart BT
    L1["Tầng 1: Đường dẫn Ảo, realpath() & Phòng thủ Symlink TOCTOU (*at + O_NOFOLLOW)<br/>(fsp_vfs.c)"] --> L2["Tầng 2: Lệnh FTP, Hệ thống Tệp POSIX & Đồng bộ Rollback Disk <-> Metadata<br/>(fsp_vfs.c)"]
    L2 --> L3["Tầng 3: Streaming 64 KB O(1) RAM, .part Staging & linkat() No-Clobber<br/>(fsp_transfer.c)"]
    L3 --> L4["Tầng 4: Truyền Cây Thư mục 2 Pha (Manifest-First) & Lọc Quyền skipped<br/>(fsp_transfer.c)"]
    L4 --> L5["Tầng 5: Duyệt Cây Tìm kiếm Zero-Leak & So khớp Đuôi Tệp Chuẩn<br/>(fsp_search.c)"]
    L5 --> L6["Tầng 6: Sổ tay Đọc hiểu, Config & Tự kiểm tra Bảo vệ M3<br/>(Cookbook & Defense Q&A)"]
```

---

### TẦNG 1 — ĐƯỜNG DẪN ẢO, `realpath()` & PHÒNG THỦ SYMLINK TOCTOU (`fsp_vfs.c`)

#### 1.1. Hai tuyến phòng thủ chống Path Traversal (Probe 5 — `NFR-E1`)
Nếu server chỉ ghép chuỗi `snprintf(real, "./storage/server_root%s", input)` thì client gửi `../../../../etc/passwd` sẽ đọc sạch mật khẩu hệ thống! M3 dựng **3 lớp phòng thủ liên hoàn**:

1. **Lớp 1 — Chuẩn hóa Từ vựng Thuần (`fsp_vfs_normalize_virtual` — Sans-IO):**
   * Chặn ký tự điều khiển `< 32` và `127`, ghép `input` tương đối với `cwd`, thu gọn `//` và `.`, xử lý `..` bằng cách cắt thành phần trước.
   * **Cố tình thoát quá `/` ảo** (ví dụ `cd ../../..` từ `/home/an`): thay vì im lặng dừng ở `/`, M3 trả ngay **`403 Forbidden`** và giữ nguyên `cwd`!
   * Dùng chung trực tiếp cho cả M3 lẫn `PERM_*` của M2 ([ADR-0002](../../adrs/0002-multi-user-session-cap-and-storage-lock.md)).
2. **Lớp 2 — Xác thực Biên Thực tế trên Đĩa (`vfs_resolve` + `realpath` + `inside_root`):**
   * Gọi `realpath(FSP_DEFAULT_SERVER_STORAGE, root)` lấy đường dẫn vật lý chuẩn của sandbox.
   * **Cạm bẫy kinh điển của `realpath()`:** `realpath()` trả lỗi `ENOENT` nếu tệp cuối **chưa tồn tại** (ví dụ khi `mkdir` hoặc `upload` file mới!). Vì thế với `must_exist == false`, M3 tách riêng phần **thư mục cha**, gọi `realpath(parent)` để chắc chắn thư mục cha nằm gọn trong sandbox, kiểm tra bằng `lstat()` để **chặn đứng dangling symlink** (symlink trỏ ra ngoài đến tệp chưa tồn tại!), rồi mới nối tên leaf.
   * **Cạm bẫy tiền tố chuỗi (`inside_root`):** Không bao giờ chỉ viết `strncmp(root, path, len) == 0`! Nếu `root` là `/tmp/box` mà `path` là `/tmp/box_evil/secret`, `strncmp` vẫn trả 0! Phải kiểm tra thêm **`path[len] == '\0' || path[len] == '/'`** (ranh giới thành phần đường dẫn).
3. **Lớp 3 — Chặn Tấn công TOCTOU bằng `*at()` + `O_NOFOLLOW` (`fsp_vfs_open_parent`):**
   * *TOCTOU (Time-Of-Check to Time-Of-Use):* Giữa thời điểm gọi `realpath()` và thời điểm gọi `open()`, kẻ tấn công (hoặc tiến trình cục bộ) có thể tráo một thư mục trung gian thành symlink trỏ ra `/etc`!
   * M3 giải quyết theo chuẩn hệ thống Linux chuyên nghiệp: `fsp_vfs_open_parent()` mở `root_fd = open(STORAGE, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)` rồi **đi từng đoạn thư mục một** bằng **`openat(fd, component, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)`**. Mọi thao tác sau đó (`mkdirat`, `unlinkat`, `renameat`, `linkat`, `fstatat(..., AT_SYMLINK_NOFOLLOW)`) đều bám chặt vào file descriptor thư mục cha đó! Không bao giờ gọi `chdir()` (vốn ảnh hưởng toàn bộ mọi thread trong tiến trình!).

---

### TẦNG 2 — LỆNH FTP, BẢO VỆ ĐƯỜNG DẪN HỆ THỐNG & ROLLBACK DISK ↔ METADATA

1. **Đường dẫn được bảo vệ (`is_protected_vfs_path`):** Cấm xóa, đổi tên, di chuyển hoặc ghi đè `/`, `/home`, `/groups`, `/home/<username>`, và `/groups/group_<gid>` → trả `403`.
2. **Ẩn tệp tạm `*.part` và symlink:** Mọi thao tác `DIR_LIST`, `FS_DELETE`, `FS_RENAME`, `FS_COPY`, `FS_MOVE`, `UPLOAD`/`DOWNLOAD` đều chặn đường dẫn kết thúc bằng `.part` (`403`) và bỏ qua symlink (`S_ISLNK`) cùng thiết bị đặc biệt (chỉ chấp nhận `S_ISREG` và `S_ISDIR`).
3. **Kỷ luật Đồng bộ 2 Kho (Disk ↔ `permissions.json`) dưới `fsp_vfs_lock()` (`B3`):**
   * `DIR_MKDIR`: `mkdirat()` trước → `fsp_perm_register_inherit()` → nếu đăng ký quyền lỗi thì `unlinkat(..., AT_REMOVEDIR)` ngay.
   * `FS_DELETE`: Với thư mục, kiểm tra rỗng trước → `fsp_perm_remove()` trước → `unlinkat()` → nếu `unlinkat()` lỗi thì gọi `restore_meta(&backup)` khôi phục đủ owner, group, perm_bits, level và toàn bộ ACL!
   * `FS_RENAME`: Đổi tên metadata trước (`fsp_perm_rename`) → `renameat()` → nếu `renameat()` lỗi thì đổi ngược metadata lại!
   * `FS_COPY` & `FS_MOVE`: Chặn tự lồng thư mục cha vào chính con của nó (`400`), chặn đụng đường dẫn đang upload (`fsp_transfer_path_busy` → `409`), hỗ trợ 3 chế độ trùng tên:
     * `"fail"` (mặc định): trả `409 Conflict`.
     * `"rename"`: `pick_unique_dest()` tự sinh hậu tố ` (1)`..` (999)` **giữ nguyên đuôi tệp** (`report.pdf` → `report (1).pdf`, xử lý chuẩn dotfile `.env` → `.env (1)`).
     * `"overwrite"`: Kiểm tra cùng kiểu (`file` không đè `dir` → `409`), kiểm quyền `WRITE` **toàn bộ cây thư mục đích** (`check_overwrite_dir_tree`, giới hạn độ sâu 64), di chuyển tạm đích cũ sang `<dst>.fsp_bak.part` (cả đĩa lẫn metadata) để **rollback nguyên trạng** nếu bước copy/move giữa chừng gặp lỗi!

---

### TẦNG 3 — STREAMING 64 KB $O(1)$ RAM, `.part` STAGING & `linkat()` NO-CLOBBER (`fsp_transfer.c`)

1. **Tại sao truyền file 500 MB mà RAM giữ phẳng (`NFR-B1`)?**
   * *Cách sai:* `buf = malloc(file_size)` đọc hết 500 MB vào RAM → 5 client cùng tải là sập OOM 2.5 GB!
   * *Cách M3:* Đọc/ghi tuần tự từng khối tối đa **`FSP_DEFAULT_CHUNK_SIZE = 65536` (64 KB)**. Trong `download_file()`, toàn bộ đệm nằm trên một mảng cố định `uint8_t payload[88 + 65536]` dùng đi dùng lại cho mọi chunk từ `0` đến `total - 1` (với 500 MB ≈ 8.000 chunk, RAM hoàn toàn không tăng!).
2. **Tại sao phải ghi vào `<file>.part` rồi commit bằng `linkat()` thay vì `rename()`?**
   * Ghi thẳng vào tên thật → nếu rớt mạng ở 40% hoặc sai CRC32, người khác sẽ thấy và tải nhầm tệp hỏng!
   * Dùng `openat(parent_fd, "<leaf>.part", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC)` đảm bảo độc quyền tạo `.part`.
   * **Điểm tinh tế của `linkat()` so với `rename()`:** Trên POSIX, `rename("a.part", "a")` sẽ **âm thầm ghi đè** nếu có ai vừa tạo `"a"` trước đó (vi phạm `FR-3.5`: không ghi đè, phải trả `409`)! Ngược lại, **`linkat(parent_fd, "a.part", parent_fd, "a", 0)` thất bại nguyên tử với `EEXIST`** nếu `"a"` đã tồn tại → đảm bảo 100% *no-clobber*, sau đó `abort_locked()` mới `unlinkat("a.part")`!
3. **Kiểm soát Quyền & Phiên Động Trong Lúc Truyền:**
   * Giữa lúc một tệp lớn đang upload/download, chủ sở hữu ở tab khác có thể thu hồi quyền `WRITE`/`READ` hoặc phiên có thể hết hạn!
   * Do đó, **trước MỖI chunk** (`upload_chunk` và vòng lặp `download_file`), M3 kiểm tra lại `valid_session()` và `fsp_can_access()` — mất quyền giữa chừng là cắt truyền ngay (`401`/`403`) và xóa `.part`!
4. **Hàng rào Chống Tranh chấp (`fsp_transfer_path_busy`):**
   * Mọi phiên upload đang chạy được móc vào danh sách `uploads` (bảo vệ bởi `fsp_vfs_lock`). Bất kỳ lệnh `mkdir`/`rm`/`mv`/`copy`/`upload` nào chạm vào đường dẫn đích hoặc thư mục cha của upload đang chạy đều bị chặn với **`409 Conflict`**.

---

### TẦNG 4 — TRUYỀN THƯ MỤC 2 PHA (MANIFEST-FIRST — `UC10`, `UC11`)

Thay vì phát minh một giao thức nén tar/zip phức tạp, M3 tách truyền thư mục thành **2 pha siêu sạch**:
* **Pha 1 — Trao đổi Manifest (TSV theo thứ tự Cha trước Con):**
  ```text
  d\tsub
  d\tsub/empty_dir
  f\tbaocao_v1.pdf\t25
  f\tsub/notes.txt\t17
  ```
  * *Upload thư mục (`FOLDER_UPLOAD_REQ` → `manifest_parse` + `manifest_apply`):* Kiểm tra không có `..`, không đường dẫn tuyệt đối `/...`, không `.part`, cha luôn đứng trước con, không trùng tên, tối đa `FSP_MANIFEST_MAX_ENTRIES = 1024`. **Preflight** toàn bộ đường dẫn trước khi sửa đĩa → tạo toàn bộ khung thư mục + `fsp_perm_register_inherit()` → lỗi bất kỳ thư mục nào là **rollback ngược LIFO** xóa sạch các thư mục & quyền vừa tạo!
  * *Download thư mục (`FOLDER_DOWNLOAD_REQ` → `manifest_build`):* Duyệt đệ quy với `AT_SYMLINK_NOFOLLOW`, bỏ symlink & `.part`. Mục nào không có `fsp_can_access(READ)` bị bỏ qua ngay (**nếu là thư mục bị từ chối thì đếm `skipped++` 1 lần và không bao giờ đi sâu vào bên trong** — Zero-Leak!).
* **Pha 2 — Truyền từng Tệp:** Client tái sử dụng 100% cơ chế `UC08` (`FILE_UPLOAD_REQ`) hoặc `UC09` (`FILE_DOWNLOAD_REQ`) cho từng dòng `f\t...` trong manifest (được hưởng trọn CRC32 từng chunk 64 KB và `.part` atomic!).

---

### TẦNG 5 — TÌM KIẾM ZERO-LEAK (`fsp_search.c` — `UC12`)

1. **Duyệt cây nhất quán với `SRS FR-6`:** Vì SRS quy định chỉ kiểm quyền trên **chính tệp tin** (không chặn theo dây chuyền thư mục cha), `walk_files()` duyệt qua mọi thư mục vật lý (bỏ symlink & `.part`) để một tệp `SHARED` nằm bên trong thư mục `PRIVATE` vẫn tìm thấy được; nhưng với từng tệp thường, chỉ đưa vào kết quả khi khớp `matches(name, keyword, ext)` **VÀ** `fsp_can_access(user_id, path, FSP_ACCESS_READ)` là `true`!
2. **So khớp đuôi tệp chính xác (`matches`):**
   * Tìm chuỗi con không phân biệt hoa/thường ASCII (`fold()`), giữ nguyên byte UTF-8.
   * Lọc đuôi thông minh: nhập `"pdf"` hay `".pdf"` đều khớp `baocao.pdf` nhưng **không khớp nhầm** tệp tên `notpdf` (kiểm tra đúng ký tự dấu chấm `.` phía trước!).
3. **Bảo vệ hiệu năng & băng thông:** Dừng ngay vòng duyệt khi `walk->count == limit` (`FSP_SEARCH_MAX_RESULTS = 100`), trả cột `owner` dạng `username` (đồng bộ với `DIR_LIST`), và không bao giờ mở hay đọc nội dung file khi tìm kiếm.

---

### TẦNG 6 — SỔ TAY ĐỌC HIỂU, CONFIG CODE M3 & CÂU HỎI TỰ KIỂM TRA

| Yêu cầu cấu hình / Chỉnh sửa | Tệp đích | Hằng số / Hàm | Lưu ý |
| :--- | :--- | :--- | :--- |
| **Đổi thư mục gốc lưu trữ trên đĩa** | [Config.h](../../../include/common/Config.h) | `FSP_DEFAULT_SERVER_STORAGE` (`"./storage/server_root"`) | Phải là thư mục tồn tại hoặc tự tạo bởi `ensure_storage_root()` |
| **Đổi trần số mục trong Folder Manifest / Copy** | [fsp_transfer.h](../../../include/server/fsp_transfer.h) | `FSP_MANIFEST_MAX_ENTRIES` (`1024u`) | Kiểm tra không vượt trần frame `128 KB` (`FSP_BUFFER_SIZE`) |
| **Đổi số kết quả tìm kiếm tối đa** | [fsp_search.h](../../../include/server/fsp_search.h) | `FSP_SEARCH_MAX_RESULTS` (`100u`) | Giới hạn bộ đệm `lines` của `handle_search` phải nằm trong `128 KB` |
| **Đổi độ sâu đệ quy tối đa khi Copy/Overwrite** | [fsp_vfs.c](../../../src/server/fsp_vfs.c) | Hằng `depth >= 64` trong `check_overwrite_dir_tree`, `rm_dir_recursive_at`, `copy_dir_recursive` | Ngăn tràn stack & cạn file descriptor OS khi cây quá sâu |

**6 Câu hỏi tự kiểm tra (Defense Self-Check):**
1. Tại sao `vfs_resolve()` đã gọi `realpath()` rồi mà M3 vẫn phải viết thêm `fsp_vfs_open_parent()` đi từng bước bằng `openat(..., O_NOFOLLOW)`?
2. Tại sao khi kiểm tra tiền tố sandbox không được chỉ dùng `strncmp(root, resolved, strlen(root)) == 0`?
3. Giải thích vì sao `upload_finish()` dùng `linkat()` rồi mới `unlinkat(.part)` thay vì gọi thẳng `rename()`?
4. Vì sao `download_file()` mở tệp bằng thêm cờ `O_NONBLOCK` và gọi lại `fsp_can_access(READ)` bên trong vòng lặp từng chunk?
5. Tại sao trong `handle_vfs()` M3 luôn mở khóa `fsp_vfs_unlock()` **trước** khi gọi `fsp_send_response()`?
6. Trong `search_by_name()`, nếu thư mục `/home/an/Secret` là `PRIVATE` nhưng tệp bên trong `/home/an/Secret/share.pdf` được chia sẻ cho Bình, Bình tìm `"share"` có thấy không? Vì sao?

> **Bước tiếp theo:** Mở [02-high-level-design.md](02-high-level-design.md) để xem toàn bộ sơ đồ thành phần, máy trạng thái upload/copy/manifest và các quyết định kiến trúc cốt lõi của M3.
