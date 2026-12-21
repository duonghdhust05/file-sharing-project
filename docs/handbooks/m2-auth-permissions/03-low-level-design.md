# ⚙️ M2 — LOW-LEVEL DESIGN (LLD): AUTH, SESSION & PERMISSIONS
## Cấu trúc Dữ liệu, Luồng E2E (Happy + Error), Tối ưu C11, SOLID/Patterns/TDD, Kết quả & Lộ trình Tiến hóa
### Phụ trách: Bùi Đức Hiếu (`20235931`) · Nhánh: `feat/m2-auth-permissions`

> **Mục tiêu tài liệu:** Mổ xẻ chi tiết tầng cài đặt C11 của M2: cấu trúc dữ liệu, sơ đồ khóa, luồng E2E trọn vẹn (Happy Path + mọi nhánh lỗi bảo mật/lưu trữ), các kỹ thuật tối ưu & phòng thủ thực tế đang có trong mã nguồn, cách áp dụng Design Patterns / SOLID / TDD trong C11, kết quả 16 bài test đã kiểm chứng, giới hạn kỹ thuật và lộ trình tiến hóa cụ thể.
>
> **Đọc trước:** [01-domain-core-knowledge.md](01-domain-core-knowledge.md) · [02-high-level-design.md](02-high-level-design.md).

---

## 1. CẤU TRÚC DỮ LIỆU, LƯU TRỮ & SỞ HỮU BỘ NHỚ

### 1.1. Các Cấu trúc Dữ liệu Cốt lõi trên `HEAD`

| Cấu trúc | Tệp định nghĩa | Bộ nhớ & Cơ chế tăng trưởng | Trường quan trọng & Bất biến (Invariants) |
| :--- | :--- | :--- | :--- |
| **`fsp_user_t`** | [fsp_user.h](../../../include/server/fsp_user.h) | Mảng động `g_users` (`realloc` ×2, khởi điểm 16) dưới `g_user_lock` | `id >= 1`, `username[64]` (`[A-Za-z0-9_]{3,32}`, duy nhất theo ASCII case-insensitive), `salt_hex[33]` (16B CSPRNG), `password_hash[65]` (64 hex lowercase), `group_id` (mặc định `= id`), `created_at`. |
| **`failure_entry_t`** | [fsp_user.c](../../../src/server/fsp_user.c) | Mảng tĩnh cố định `g_failures[1000]` dưới `g_user_lock` | `username[64]`, `count` (`1..4`), `last_fail_ms`, `locked_until_ms` (đều theo `CLOCK_MONOTONIC`). Không bao giờ cấp phát heap; tự xả mục hết hạn/cũ nhất khi đầy. |
| **`session_slot_t`** | [fsp_session.c](../../../src/server/fsp_session.c) | Mảng động `g_sessions` (`realloc` ×2, khởi điểm 32) dưới `g_session_lock` | Bọc `fsp_session_t` (`token[65]` UUID v4, `user_id`, `username[64]`, `cwd[512]`, `is_valid`) kèm `int64_t last_active_ms` (`CLOCK_MONOTONIC`). Xóa phần tử bằng kỹ thuật **swap-with-last `O(1)`**. |
| **`fsp_path_meta_t`** | [fsp_perm.h](../../../include/server/fsp_perm.h) | Mảng động `g_metas` (`realloc` ×2, khởi điểm 32) dưới `g_perm_lock` | `path[512]` (ảo chuẩn hóa), `owner_id` (`0` = system), `group_id`, `perm_bits` (`0..0777`), `sharing_level` (`0..2`), `acl[32]` (`{user_id, mask 1..7}`), `acl_count <= 32`. |
| **`fsp_perm_update_req_t`** | [fsp_perm.h](../../../include/server/fsp_perm.h) | Struct trên stack trong `handle_perm_set()` | Command object đóng gói trọn vẹn 1 yêu cầu `PERM_SET`: cờ `set_perm_bits`, `set_level`, `has_grant`, `has_revoke`, `recursive`. |

### 1.2. Schema Lưu trữ JSON-Lines Bền vững (Disk Format)

```json
// storage/users.json (1 dòng = 1 tài khoản, buffer đọc line[2048], escape u_esc[384] / fn_esc[768])
{"id":1,"username":"an_user","salt":"9f4c...32hex","password_hash":"a8b1...64hex","full_name":"An","group_id":1,"created_at":1766000000}

// storage/permissions.json (1 dòng = 1 đường dẫn ảo, buffer đọc line[4096], p_esc[3072], acl_str[512])
{"path":"/home/an_user/BaoCao","owner_id":1,"group_id":1,"perm_bits":493,"sharing_level":1,"acl":"2:1,3:3"}
```
* **Vì sao kích thước buffer escape là `p_esc[3072]` và `acl_str[512]` (`NFR-A5c`)?**
  * Một `path` dài tối đa 511 byte nếu toàn ký tự cần escape `\u00xx` (6 byte/ký tự) chiếm tối đa `511 × 6 = 3066 < 3072` byte!
  * `32` mục ACL với `uint32_t` tối đa 10 chữ số dạng `"4294967295:7,"` chiếm tối đa `32 × 13 = 416 < 512` byte!
  * Kết quả: **không bao giờ cắt cụt dữ liệu ngầm** khi tuần tự hóa xuống đĩa (được kiểm chứng bởi `test_perm_serialization_headroom_and_bounds`).

---

## 2. LUỒNG E2E CHI TIẾT: HAPPY PATH + TOÀN BỘ NHÁNH ERROR / EXCEPTION

### 2.1. Luồng E2E Trọng tâm: `AUTH_LOGIN` → `PERM_SET` (Đệ quy) → `fsp_can_access`

```mermaid
flowchart TD
    L1["1. AUTH_LOGIN: auth_payload_is_valid_json()"] --> L2["2. fsp_user_is_locked_out() (CLOCK_MONOTONIC)"]
    L2 --> L3["3. fsp_user_verify_login(): SHA256(salt+pass) + constant_time_memcmp"]
    L3 --> L4["4. fsp_vfs_prepare_home() + fsp_vfs_prepare_group_workspace()"]
    L4 --> L5["5. fsp_session_create() (reap expired -> kiểm trần PA1 <= 8 -> UUID v4)"]
    L5 --> L6["6. fsp_session_set_cwd(token, home) + build JSON (kiểm jf.overflow)"]
    L6 --> L7["7. fsp_transfer_abort(ctx) + hủy ctx->token cũ + gán ctx->{token,user_id,cwd}"]
    L7 --> P1["8. PERM_SET: auth_validate_session(khớp ctx->token) + fsp_vfs_normalize_virtual()"]
    P1 --> P2["9. Kiểm fsp_perm_get_meta() (404) & fsp_can_access(SHARE) (403)"]
    P2 --> P3["10. Parse perm_bits/perm(octal), level, grant_user/mask, revoke_user, recursive"]
    P3 --> P4["11. fsp_perm_update(): lock g_perm_lock -> snapshot backup -> áp dụng root & hậu duệ"]
    P4 --> P5["12. save_db_locked(): .tmp -> fprintf -> ferror/fflush -> fsync -> fclose -> rename"]
    P5 --> P6["13. Trả 200 OK; các truy cập sau gọi fsp_can_access() thấy ngay trạng thái mới"]
```

### 2.2. Ma trận Toàn bộ Nhánh Lỗi & Ngoại lệ của M2 (Fail-Closed Matrix)

| Tình huống lỗi / Tấn công | Hàm phát hiện | Mã trả về & Hành vi khôi phục | NFR / Probe |
| :--- | :--- | :--- | :---: |
| JSON có `\0` ẩn, chứa `\n`, hoặc sai cú pháp | `auth_payload_is_valid_json()` | `400 Bad Request` — từ chối ngay trước khi chạm bất kỳ bảng dữ liệu nào. | `NFR-E4` |
| Username ngoài `[A-Za-z0-9_]{3,32}`, pass `< 6` hoặc `> 128B`, `full_name > 100B` | `fsp_user_register()` | `400 Bad Request`. | `FR-1.1`, `NFR-E3b` |
| Đăng ký trùng tên khác hoa/thường (`"an"` vs `"An"`) | `ascii_streq_ci()` trong `fsp_user_register()` | `409 Conflict` — chống va chạm `/home/` trên NTFS/WSL2. | `ADR-0002` |
| Tạo thư mục `/home/<user>` thất bại sau khi lưu user | `handle_auth_register()` | Gọi ngay `fsp_user_remove(user_id)` xóa khỏi cả RAM lẫn `users.json` (không để lại user ma). | `NFR-A5d` |
| Sai mật khẩu 1–4 lần / user không tồn tại | `fsp_user_verify_login()` | Chạy SHA-256 giả nếu không thấy user, tăng đếm `g_failures`, trả `401 Unauthorized` chung chung. | `NFR-E3`, `NFR-E4` |
| Sai mật khẩu lần thứ 5 liên tiếp | `record_failure_internal()` | Đặt `locked_until_ms = now + 300000`, trả `401` kèm thông báo tạm khóa 5 phút. | `NFR-E4`, `NFR-D3b` |
| Đăng nhập vượt trần 8 phiên đồng thời | `fsp_session_create()` | Reap phiên hết hạn trước; nếu vẫn `>= 8` và khác socket → trả **`409 Conflict`** (`FSP_SESSION_ERR_LIMIT`). | `ADR-0002` |
| Không gửi token, token giả, token đã logout, hết TTL 30 phút, hoặc đánh tráo token giữa 2 socket | `auth_validate_session()` + `fsp_session_validate()` | Trả ngay **`401 Unauthorized`** (so khớp `token_equals_ct` thời gian hằng + khớp `ctx->token`). | **Probe 2**, `NFR-E2` |
| Gửi `PERM_GET`/`PERM_SET` với path traversal (`../../etc/passwd`) | `auth_extract_norm_path()` → `fsp_vfs_normalize_virtual()` | Trả **`403 Forbidden`** trước khi tra `permissions.json`. | `NFR-E1`, `ADR-0002` |
| Người ngoài đọc file `PRIVATE` (kể cả `perm = 0666`), hoặc thiếu `SHARE` | `allowed_locked()` Bước 2 & 6 | Trả **`403 Forbidden`**. | **Probe 3**, `NFR-E2` |
| Người có `SHARE` nhưng không phải Chủ sở hữu cố sửa `perm_bits` hay `level` | `fsp_perm_update()` kiểm `!is_owner()` | Trả **`403 Forbidden`** (*Strict Owner Authority*). | `NFR-E2` |
| `PERM_SET` tự `grant` cho chính chủ sở hữu hoặc `perm` octal sai (`"0888"`, `"-1"`) | `handle_perm_set()` / `fsp_perm_update()` | Trả **`400 Bad Request`** (không ghi đĩa). | `FR-6.3` |
| `grant_user` / `revoke_user` hoặc `path` không tồn tại | `fsp_user_find_by_name()` / `find_meta_locked()` | Trả **`404 Not Found`** (kiểm tra trước khi thay đổi bất kỳ trường nào). | `FR-6.3` |
| Thêm user thứ 33 vào `share_list` (ở root hoặc bất kỳ con nào khi `recursive=true`) | `apply_acl_grant_locked()` | Rollback toàn bộ `g_metas` từ `backup`, trả **`413 Payload Too Large`**. | `ADR-0002` |
| Lỗi ghi đĩa (`.tmp` bị chặn, đầy ổ đĩa, lỗi `fsync`/`rename`) | `save_db_locked()` | `unlink(.tmp)`, rollback nguyên vẹn mảng RAM (`g_users` / `g_metas`), trả **`500`** (hoặc `-1`). | `NFR-A5b`, `NFR-C2c` |

---

## 3. ĐƠN GIẢN HÓA & TỐI ƯU HÓA LOW-LEVEL TRONG C11

### 3.1. Bảy Điểm Tối ưu & Phòng thủ Sâu trong Mã nguồn M2

1. **Snapshot-and-Rollback Toàn bộ Mảng cho Thao tác Phức tạp (`fsp_perm_update`, `fsp_perm_rename`, `fsp_perm_remove_subtree`):**
   * *Thay vì* viết logic "hoàn tác từng bước" cực kỳ phức tạp và dễ sót bug khi đệ quy cập nhật 50 nút con rồi nút thứ 48 bị đầy ACL (`413`) hay lỗi đĩa: M2 chỉ cần `malloc` 1 bản snapshot `backup` của `g_metas` trước vòng lặp; nếu có bất kỳ lỗi nào → `goto rollback` chép lại `memcpy(g_metas, backup, ...)` trong 1 dòng! Code **vừa ngắn gấp 3 lần, vừa đảm bảo tính nguyên tử 100%**.
2. **Xóa Phần tử $O(1)$ Bằng Swap-With-Last (`fsp_session.c`, `fsp_perm.c`, `fsp_user.c`):**
   * Các bảng không cần giữ thứ tự tuyệt đối (`g_sessions`, `g_failures`, `m->acl`, `fsp_perm_remove`) dùng kỹ thuật `arr[i] = arr[--count]` — không cần dịch chuyển toàn bộ phần tử sau bằng `memmove` (`O(1)` thay vì `O(N)`). Riêng `fsp_user_remove()` giữ `memmove` để bảo toàn thứ tự ID tăng dần cho công thức sinh ID mới `g_users[count - 1].id + 1`.
3. **Reentrant `strtok_r()` thay cho `strtok()` (`NFR-C2b`):**
   * `decode_acl()` dùng `strtok_r(buf, ",", &saveptr)` thay vì `strtok()` (vốn dùng biến static toàn cục, gây hỏng dữ liệu nếu đa luồng cùng parse) — đã kiểm chứng trực tiếp ở `test_decode_acl_reentrant_and_lock_safe_destroy`.
4. **Hàm Nội bộ `*_locked()` cho Khởi tạo / Hủy an toàn Đa luồng (`NFR-C2c`):**
   * `user_db_destroy_locked()`, `perm_db_destroy_locked()`, `session_destroy_all_locked()`, `find_meta_locked()`, `allowed_locked()` đều tuân quy ước hậu tố `_locked` (chỉ gọi khi đã giữ mutex). Điều này vừa tránh deadlock do tự khóa 2 lần (*self-deadlock*), vừa bảo vệ sạch hàm `*_destroy()` khỏi data race dưới TSan.
5. **Chống Biến mất Thông tin Do Tấn công Kênh phụ (Constant-Time Token & Dummy Hash):**
   * `token_equals_ct()` đệm candidate vào mảng `cand_padded[65]` đã `memset(0)` rồi luôn so sánh đủ 64 byte cố định bằng `fsp_constant_time_memcmp()` — không lộ độ dài token hay vị trí byte lệch đầu tiên!
6. **Kiểm tra `jf.overflow` Trước Khi Đột biến Trạng thái `ctx` (`NFR-A5d`):**
   * Trong `handle_auth_login()`, server dựng xong JSON phản hồi (`fields`) và kiểm tra `if (jf.overflow)` **trước** khi hủy phiên cũ và cập nhật `ctx->token`/`ctx->user_id`/`ctx->cwd` → nếu lỗi đóng gói JSON, trạng thái kết nối cũ không bị phá hỏng.
7. **Test Hook Tiêm Thời gian (`fsp_user_set_lockout_ms`, `fsp_session_set_timeout_ms`, `fsp_session_set_max_per_user`):**
   * Cho phép bộ test CTest kiểm chứng hết hạn khóa 5 phút và hết hạn TTL 30 phút trong chỉ **50–150 mili-giây** (thật 100% theo `CLOCK_MONOTONIC`, không cần mock thời gian và không làm CI chờ 30 phút!).

### 3.2. Design Patterns & SOLID Hiện thực trong M2

* **Design Patterns:**
  * *Repository / Data Store Pattern:* `fsp_user.c`, `fsp_session.c`, `fsp_perm.c` che giấu toàn bộ mảng tĩnh `g_users`/`g_sessions`/`g_metas` (biến `static` chỉ nhìn thấy trong `.c`) và chỉ phơi API an toàn luồng qua `.h`.
  * *Command Object Pattern:* `fsp_perm_update_req_t` gom toàn bộ tham số tùy chọn của `PERM_SET` vào một struct duy nhất để giao dịch hóa `fsp_perm_update()`.
  * *Chain of Responsibility (7-Step Policy Evaluator):* `allowed_locked()` đánh giá tuần tự Bước 0 → 6 theo thứ tự ưu tiên giảm dần, dừng ngay ở luật đầu tiên quyết định.
  * *Compensating Transaction (Saga Rollback):* Khi `fsp_vfs_prepare_home()` lỗi trong `handle_auth_register()`, M2 chạy giao dịch bù `fsp_user_remove()` để giữ đồng bộ User DB ↔ VFS.
* **Áp dụng SOLID trong C11:**
  * **S (SRP):** Tách rõ 5 tệp: `fsp_sha256` (mật mã thuần) · `fsp_user` (danh tính & lockout) · `fsp_session` (phiên RAM) · `fsp_perm` (chính sách quyền & ACL) · `fsp_auth_handler` (biên dịch wire JSON ↔ lời gọi nghiệp vụ).
  * **O (OCP):** Thuật toán `fsp_can_access()` hỗ trợ mở rộng hành động qua bitmask `fsp_access_t` mà không sửa lưu trữ; `fsp_perm_update_req_t` thêm cờ mới không phá vỡ chữ ký hàm.
  * **I (ISP):** `libfsp_common` chỉ kéo `fsp_sha256.h` (không dính `fsp_user.h` hay `fsp_perm.h`), nên M3/M4 dùng lại được `fsp_sha256` và `fsp_random_hex` độc lập.
  * **D (DIP):** `fsp_auth_handler.c` đăng ký 5 hàm vào `fsp_dispatcher` của M1 thông qua `fsp_auth_register_handlers()`, giữ M1 hoàn toàn độc lập với M2.

---

## 4. KẾT QUẢ ĐÃ KIỂM CHỨNG THỰC TẾ (`FSP_M2_Auth_Permissions`)

Bộ test [tests/test_auth_permissions.c](../../../tests/test_auth_permissions.c) gồm **16 hàm test** chạy sạch 100% trên cả **Release**, **ASan+UBSan (`NFR-G1`)** và **TSan (`NFR-C3`)**:

| Nhóm kiểm thử | Các hàm test tiêu biểu trong `test_auth_permissions.c` | Kiểm chứng thực tế |
| :--- | :--- | :--- |
| **Mật mã & Tài khoản** | `test_sha256`, `test_users`, `test_password_128_and_monotonic_lockout_eviction`, `test_case_insensitive_username_and_perm_virtual_paths` | Khớp 3 vector NIST FIPS 180-4 (`""`, `"abc"`, `"123456789"`), constant-time, mật khẩu đúng 128B (`400` ở 5B & 129B), khóa 5 lần theo `CLOCK_MONOTONIC` & xả bảng `g_failures[1000]`, chặn trùng username hoa/thường (`409`). |
| **Phiên & Probe 2** | `test_sessions`, `test_session_monotonic_ttl_and_const_time_token`, `test_session_proactive_reaping`, `test_session_cap_pa1_and_ctx_token_binding` | Token giả/đã logout/hết TTL → `401`; đánh tráo token giữa 2 socket → `401`; PA1 phiên thứ 9 → `409`; cùng socket login lại thay slot thành công; proactive reaping thu hồi sạch phiên quá hạn. |
| **Phân quyền & Probe 3** | `test_permissions`, `test_recursive_perms`, `test_perm_atomic_update_recursive_share_guard_and_acl_limit`, `test_group_member_count_and_parent_inheritance` | Đủ 7 bước `0–6` `fsp_can_access`; `PRIVATE` + `0666` trả `403`; Strict Owner Authority; đệ quy không chạm `/folder-other.txt`, không leo thang tệp user khác, giữ nguyên ACL riêng của con, chặn self-grant (`400`), ACL thứ 33 trả `413`; thừa hưởng quyền cha (`FR-6.7`). |
| **Lưu trữ, Rollback & TSan** | `test_perm_serialization_headroom_and_bounds`, `test_perm_and_user_persistence_rollback`, `test_decode_acl_reentrant_and_lock_safe_destroy`, `test_register_rollback_on_home_failure` | 32 ACL với user ID 10 chữ số + path nhiều escape sống sót qua reload; cản trở `.tmp` bằng `mkdir` → rollback RAM + xóa `.tmp` + trả `500`; `prepare_home` lỗi → rollback user khỏi đĩa; `strtok_r` giữ nguyên state caller; đa luồng gọi `*_destroy` song song reader đạt 0 race dưới TSan + 0 FD leak. |

---

## 5. GIỚI HẠN KỸ THUẬT HIỆN TẠI (KNOWN LIMITS)

1. **Hàm băm nhanh SHA-256 thay vì Slow KDF (Argon2id / bcrypt / PBKDF2):** SHA-256 + 16B salt chống được Rainbow Table, nhưng vì SHA-256 tính rất nhanh trên GPU nên nếu kẻ tấn công đánh cắp được `users.json`, tốc độ thử brute-force offline cao hơn rất nhiều so với Argon2id/bcrypt.
2. **Tìm kiếm tuyến tính $O(N)$ & Ghi lại toàn bộ tệp mỗi lần cập nhật:**
   * `find_meta_locked()` duyệt tuyến tính mảng `g_metas` (`O(M)` với `M` là số đường dẫn).
   * Mỗi lần `mkdir`, `upload`, `chmod`, `grant`, `save_db_locked()` ghi lại **toàn bộ** `permissions.json` sang `.tmp` rồi `rename()` (`O(M)` disk I/O). Nhanh trên `< 1.000` tệp (`NFR-B3` ≤ 1s), nhưng sẽ chậm khi kho đạt hàng chục nghìn tệp.
3. **Phiên lưu hoàn toàn trong RAM (Volatile Session Store):** Khởi động lại server hoặc failover sang Standby làm mất toàn bộ phiên RAM (dù đã có client Mode 2 Re-Auth che chắn cho GUI).
4. **Cấu trúc ACL tĩnh 32 người/đường dẫn & 1 Group/User:** Mỗi đường dẫn chia sẻ tối đa 32 người trực tiếp (`413`), mỗi user thuộc 1 `group_id` duy nhất (chưa có bảng nhiều-nhiều User ↔ Groups hay RBAC nhiều vai trò + Audit Log).
5. **Chưa hỗ trợ đổi mật khẩu / xóa tài khoản qua giao thức mạng:** `fsp_user_remove()` và `fsp_user_set_group()` mới là API nội bộ phía server.

---

## 6. LỘ TRÌNH TỐI ƯU & TIẾN HÓA TƯƠNG LAI (LLD → HLD → PRODUCTION)

```mermaid
flowchart LR
    NOW["Hiện tại (As-Built v1.0)<br/>Salted SHA-256 · Linear Array<br/>JSON-lines (.tmp+fsync) · RAM Sessions"]
    P1["Pha 1: Tối ưu LLD<br/>(Không đổi giao thức FSP)<br/>• Hash Table nội bộ cho path/token/user<br/>• PBKDF2-HMAC-SHA256 / Argon2id<br/>• Append-Only Journal + Compaction<br/>• RWLock (pthread_rwlock_t)"]
    P2["Pha 2: Tiến hóa HLD<br/>(Đổi Kiến trúc Lưu trữ)<br/>• Chuyển users + perms sang SQLite WAL<br/>  (B-Tree index + ACID transaction)<br/>• Bảng chuẩn hóa ACL không giới hạn 32<br/>• Audit Log bất biến cho PERM/AUTH"]
    P3["Pha 3: Tầng Hệ thống Phân tán<br/>• External IdP (OAuth2/OIDC) + MFA<br/>• Distributed Session Store (Redis)<br/>• Multi-Group RBAC + Policy Engine"]

    NOW -->|"Trigger: > 2.000 file hoặc<br/>yêu cầu bảo mật mật khẩu cao"| P1
    P1 -->|"Trigger: > 10.000 file hoặc<br/>tải ghi metadata đồng thời cao"| P2
    P2 -->|"Trigger: Multi-node Active-Active<br/>& tuân thủ kiểm toán doanh nghiệp"| P3
```

| Pha | Điều kiện kích hoạt (Trigger) | Giải pháp nâng cấp cụ thể | Lợi ích kỹ thuật |
| :---: | :--- | :--- | :--- |
| **1 (LLD)** | `DIR_LIST` / `SEARCH_QUERY` gọi `fsp_can_access()` nhiều nghìn lần/giây bị nghẽn khóa | Thay `pthread_mutex_t` của `g_perm_lock`/`g_user_lock` bằng **`pthread_rwlock_t`** (nhiều luồng đọc song song, chỉ chặn khi ghi) + **Hash Table (open addressing / chaining)** ánh xạ `path -> meta` và `token -> slot` trong `O(1)`. | Tra quyền & xác thực token giảm từ `O(N)` xuống `O(1)`; tăng thông lượng đọc đồng thời theo số lõi CPU. |
| **1 (LLD)** | Cần nâng cấp bảo mật lưu trữ mật khẩu chống brute-force GPU | Thay 1 vòng `SHA256(salt+pass)` bằng **PBKDF2-HMAC-SHA256** (tái sử dụng chính `fsp_sha256()` sẵn có, 100.000+ vòng) hoặc **Argon2id**, lưu kèm tiền tố thuật toán `$pbkdf2$...` để nâng cấp dần không phá tài khoản cũ. | Chống brute-force offline gấp hàng trăm nghìn lần mà không cần xóa dữ liệu user cũ. |
| **2 (HLD)** | Kho vượt `> 5.000–10.000` đường dẫn khiến ghi lại toàn bộ `permissions.json` gây trễ disk I/O | Thay tầng lưu trữ JSON-lines bằng **SQLite (WAL mode)** với chỉ mục `UNIQUE(path)` và bảng quan hệ `acl(path_id, user_id, mask)` — giữ nguyên 100% API `fsp_perm.h` và `fsp_user.h`! | Ghi cập nhật 1 dòng thành `O(log N)` thay vì viết lại cả file `O(N)`, bỏ giới hạn cứng 32 ACL, có giao dịch ACID thật. |
| **3 (System)** | Chạy nhiều node `fsp_server` song song (**Active-Active**) | Đẩy `fsp_session` sang **Redis** (có TTL gốc `EXPIRE`) và `users/permissions` sang **PostgreSQL**, bổ sung Audit Log ghi vết mọi `AUTH_*`/`PERM_SET`. | Phiên sống sót qua restart/failover mà không cần Re-Auth; mở rộng ngang không cần khóa tệp cục bộ. |
