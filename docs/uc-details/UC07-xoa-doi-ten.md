### [UC07] Xóa (`rm`), Đổi tên (`mv`), Sao chép (`cp`) & Di chuyển (`mv`)

> **Trạng thái:** `v1.5 As-Built — 28 NFR` (đồng bộ theo `src/server/fsp_vfs.c`, `src/server/fsp_perm.c`, `src/client_gui/gui_dialogs.c`)  
> **Phân hệ trực thuộc:** `M3 — Hệ thống tệp ảo & Truyền dữ liệu (VFS & Transfer)` + `M4 — Client GUI / CLI`  
> **Yêu cầu gốc:** `R2 (File Management Commands — similar to FTP DELE/RMD, RNFR+RNTO + server-side Copy/Move)` · **Ưu tiên:** `SHOULD`  
> **Tài liệu căn cứ:** [SRS.md](../pdf-document/SRS.md) (`FR-2.5`–`FR-2.8`, `FR-6.1`, `NFR-E1`, `NFR-E2`), [FSPProtocol.h](../../include/common/FSPProtocol.h), [AGENTS.md](../../AGENTS.md)

---

#### 1. Định danh, Truy vết & Mục đích Nghiệp vụ Cốt lõi

| Thuộc tính | Giá trị |
| :--- | :--- |
| **Mã UC & Tên chuẩn** | `UC07`: **Xóa (`rm`), Đổi tên (`mv`), Sao chép (`cp`) & Di chuyển (`mv`)** |
| **Sự kiện FSP** | `FS_DELETE`, `FS_RENAME`, `FS_COPY`, `FS_MOVE` (`FSPProtocol.h`) |
| **Mức ưu tiên** | `SHOULD` |
| **Module / File C thực tế** | `fsp_vfs.c` (`handle_vfs`, `handle_fs_move`, `handle_fs_copy`), `fsp_perm.c` (`fsp_perm_remove`, `fsp_perm_remove_subtree`, `fsp_perm_rename`, `fsp_perm_register_inherit`), `gui_dialogs.c` (Folder Picker + Conflict Dialog), `cli_cmd.c` |
| **Tác nhân chính** | Người dùng (`User`) |

##### 1.1. Mục đích Thực chất
- Cung cấp trọn bộ thao tác tổ chức tệp/thư mục trực tiếp trên máy chủ (xóa, đổi tên, sao chép tệp/thư mục và di chuyển xuyên thư mục) với cơ chế bảo vệ dữ liệu nguyên tử, tuân thủ tuyệt đối phân quyền và trải nghiệm chọn đích trực quan kiểu Google Drive / WinRAR.

##### 1.2. Tính năng Cốt lõi
- **`FS_DELETE`**: Xóa tệp hoặc **thư mục rỗng**, đồng thời xóa bản ghi quyền tương ứng (`fsp_perm_remove`). Chặn xóa gốc hệ thống (`/`, `/home`, `/groups`, `/home/<user>`).
- **`FS_RENAME`**: Đổi tên tệp/thư mục **trong cùng thư mục**, giữ nguyên bản ghi quyền và cập nhật toàn bộ cây con trong `storage/permissions.json` (`fsp_perm_rename` + rollback nguyên tử).
- **`FS_MOVE`**: Di chuyển tệp/thư mục xuyên thư mục bằng `renameat()` + `fsp_perm_rename()`; chặn di chuyển vào chính cây con của nó (`400`) và gốc bảo vệ (`403`).
- **`FS_COPY`**: Sao chép tệp bằng bộ đệm cố định **64 KB** (ghi qua `.part` + `linkat`/`renameat`) và sao chép thư mục đệ quy theo nguyên tắc **Zero-Leak** (bỏ qua mục con không có quyền `READ`, trả về `copied`/`skipped`, giới hạn độ sâu 64 cấp, đăng ký quyền kế thừa thư mục cha qua `fsp_perm_register_inherit`).
- **Xử lý trùng tên đích (`conflict`)**: Hỗ trợ `"fail"` (mặc định trả `409`), `"rename"` (tự động gán hậu tố ` (1)`, ` (2)` giữ nguyên đuôi mở rộng tệp dưới `vfs_lock`) và `"overwrite"` (ghi đè an toàn có kiểm tra `WRITE` toàn bộ cây đích + backup tạm `.fsp_bak.part` để rollback toàn vẹn khi lỗi).

---

#### 2. Tác nhân & Ma trận Quyền

| Hành động | Đối tượng | Quyền bắt buộc (`fsp_can_access`) | Ràng buộc cấm |
| :--- | :--- | :--- | :--- |
| `FS_DELETE` | Tệp / Thư mục rỗng | `WRITE` trên mục bị xóa | Cấm xóa thư mục không rỗng (`409`), gốc bảo vệ (`403`), đường dẫn đang truyền (`409`) |
| `FS_RENAME` | Tệp / Thư mục | `WRITE` trên mục bị đổi tên | Chỉ đổi tên trong cùng thư mục; cấm `/` (`400`), trùng tên (`409`), `.part` (`403`) |
| `FS_MOVE` | Tệp / Thư mục | `WRITE` nguồn + `WRITE` cha đích (+ `WRITE` toàn cây đích nếu `overwrite`) | Cấm tự lồng vào con (`400`), gốc bảo vệ (`403`), ghi đè khác kiểu File↔Dir (`409`), đang truyền (`409`) |
| `FS_COPY` | Tệp / Thư mục | `READ` nguồn + `WRITE` cha đích (+ `WRITE` toàn cây đích nếu `overwrite`) | Cấm tự lồng vào con (`400`), tự ghi đè chính mình (`409`), ghi đè khác kiểu File↔Dir (`409`), `.part` (`403`); mục con thiếu `READ` bị bỏ qua (Zero-Leak) |

---

#### 3. Điều kiện Tiên quyết & Sự kiện Kích hoạt
- **Preconditions:** Đã đăng nhập (`token` hợp lệ khớp `ctx->token`); đối tượng tồn tại trong `./storage/server_root`; có đủ quyền tương ứng.
- **Trigger:** Chọn mục ở ngăn Remote → bấm nút **[Đổi tên]**, **[Sao chép]**, **[Di chuyển]**, hoặc **[Xóa]** (hoặc chạy lệnh CLI `rm`, `mv`, `cp`).

---

#### 4. Điều kiện Hậu nghiệm
- **`FS_DELETE`:** Tệp/thư mục rỗng bị xóa khỏi đĩa và khỏi `storage/permissions.json`.
- **`FS_RENAME` / `FS_MOVE`:** Đối tượng chuyển sang tên/vị trí mới; quyền & ACL được bảo toàn (và trả về `"path"` thực tế nếu `conflict = "rename"`).
- **`FS_COPY`:** Bản sao tồn tại tại `"path"` đích với dữ liệu khớp từng byte, quyền kế thừa thư mục cha (`fsp_perm_register_inherit`), trả kèm `copied` và `skipped`.
- **Failure Guarantees:** Mọi lỗi đĩa/metadata giữa chừng đều rollback sạch (không để lại `.part` hoặc bản ghi mồ côi trong `permissions.json`).

---

#### 5. Luồng Sự kiện Chính (Happy Path)
- **Xóa (`FS_DELETE`):** GUI hiện hộp thoại xác nhận → gửi `FS_DELETE` → server kiểm tra `WRITE`, không đang transfer, xóa đĩa + `fsp_perm_remove` (rollback metadata nếu xóa đĩa lỗi) → trả `200 OK`.
- **Đổi tên (`FS_RENAME`):** GUI hỏi tên mới → gửi `FS_RENAME` (`path`, `new_name`) → server kiểm tra tên hợp lệ & chưa tồn tại → `fsp_perm_rename` + `renameat` → trả `200 OK`.
- **Sao chép / Di chuyển (`FS_COPY` / `FS_MOVE`):**
  1. Trên GUI, mở **Hộp thoại Cây thư mục Đích (`Folder Picker`)** nạp lazy-load qua `DIR_LIST` (chỉ hiện các thư mục người dùng có quyền `READ`, có 2 gốc nhanh **Home** và **Server Root `/`** cùng nút **`+ New Folder`** để tạo thư mục đích trực tiếp trên cây).
  2. Người dùng chọn thư mục đích (và chỉnh tên nếu muốn) → bấm **Copy Here / Move Here** → client gửi `FS_COPY` hoặc `FS_MOVE` với `conflict = "fail"`.
  3. Nếu server trả **`200`/`201`**: đóng hộp thoại, ghi đường dẫn đích thực tế lên Command Log, làm mới ngăn Remote.
  4. Nếu server trả **`409 Conflict`** (trùng tên): GUI hiện hộp thoại **Duplicate Name** cho chọn **Keep Both (`conflict = "rename"`)**, **Overwrite (`conflict = "overwrite"`, tự ẩn khi `src == dst`)**, hoặc **Cancel**.

---

#### 6. Luồng Ngoại lệ & Kịch bản Đối kháng Cốt lõi (EF)
- **`EF-UC07-01` (Xóa thư mục không rỗng — `409`):** `unlinkat(..., AT_REMOVEDIR)` trả `ENOTEMPTY` → hoàn tác metadata, trả `409`.
- **`EF-UC07-02` (Trùng tên ở chế độ `fail` — `409`):** Không ghi đè, trả `409 Conflict`.
- **`EF-UC07-03` (Tự lồng thư mục vào chính nó / con của nó — `400`):** Từ chối trước khi chạm đĩa.
- **`EF-UC07-04` (Ghi đè khác kiểu File↔Folder hoặc Copy tự ghi đè chính mình — `409`):** Từ chối fail-closed, giữ nguyên dữ liệu cũ.
- **`EF-UC07-05` (Ghi đè thư mục có tệp con thuộc user khác / thiếu `WRITE` — `403`):** Kiểm tra toàn bộ cây con trước khi đụng đĩa; từ chối `403`, giữ nguyên toàn bộ cây đích.
- **`EF-UC07-06` (Giá trị `conflict` không hợp lệ — `400` / Path traversal hoặc `.part` — `403` / Đang truyền tải — `409`):** Từ chối fail-closed.

---

#### 7. Đặc tả Dữ liệu & Wire Schema
- **`FS_DELETE`:** `{"token":"...","path":"/home/an/old.txt"}` → `200 OK`
- **`FS_RENAME`:** `{"token":"...","path":"/home/an/old.txt","new_name":"new.txt"}` → `200 OK`
- **`FS_MOVE`:** `{"token":"...","path":"/home/an/a.txt","dest_path":"/home/an/sub/a.txt","conflict":"fail|rename|overwrite"}` → `200 {"status":200,"path":"/home/an/sub/a (1).txt"}`
- **`FS_COPY`:** `{"token":"...","path":"/home/an/docs","dest_path":"/home/an/backup/docs","conflict":"fail|rename|overwrite"}` → `201 {"status":201,"path":"/home/an/backup/docs","copied":3,"skipped":1}`

---

#### 8. Hành vi Giao diện GTK & CLI
- **GTK (`gui_main.c`, `gui_dialogs.c`):** Nút **Rename / Copy / Move / Delete** trên thanh công cụ Remote (tự bật/tắt theo trạng thái chọn; click vùng trống hoặc `Esc` để hủy chọn); Copy/Move mở **Folder Picker** kèm **`+ New Folder`** và hộp thoại **Duplicate Name** đầy đủ song ngữ EN/VI.
- **CLI (`cli_cmd.c`):**
  - `rm <path>`
  - `mv [-f|-r] <src> <new_name|dest_path>` (`-f`/`--overwrite`, `-r`/`--rename`)
  - `cp [-f|-r] <src> <dest_path>` (`-f`/`--overwrite`, `-r`/`--rename`)

---

#### 9. Kiểm chứng & Probes (`@covers`)
- `tests/test_vfs_commands.c`: `test_rename_delete_and_persistence`, `test_disk_failures_restore_metadata`, `test_fs_move_cross_directory`, `test_fs_copy_file_and_directory_zero_leak`, `test_fs_copy_move_conflict_modes` (phủ đủ Zero-Leak, `.part` hygiene, rollback, type-mismatch `409`, unwritable descendant `403`, auto-suffix ` (1)`).
- `tests/test_client_api.c`, `tests/test_client_cli.c`, `tests/test_gui_main.c`: kiểm chứng SDK `_ex`, CLI `cp`/`mv`, và `gui_picker_validate_dest()`.
