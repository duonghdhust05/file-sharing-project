# 🔐 M2 — DOMAIN CORE KNOWLEDGE: AUTH, SESSION & PERMISSIONS
## Lộ trình Làm chủ Kiến thức Bảo mật, Phiên & Phân quyền Từng Tầng (Low → High)
### Phụ trách: Bùi Đức Hiếu (`20235931`) · Nhánh: `feat/m2-auth-permissions`

> **Mục tiêu tài liệu:** Trang bị cho thành viên M2 (và cả nhóm) sự thấu hiểu sâu sắc về **mật mã băm, sinh ngẫu nhiên an toàn, chống tấn công timing/brute-force, vòng đời phiên (session), mô hình phân quyền lai Linux DAC + Google Drive Sharing Level + ACL, và lưu trữ bền vững nguyên tử** trong C11. Sau khi đọc xong, bạn hiểu rõ từng dòng code trong 5 tệp của M2 và biết chính xác cách cấu hình hoặc bảo vệ trước các câu hỏi vặn về bảo mật.
>
> **Đọc trước:** [SRS.md](../../pdf-document/SRS.md) (`FR-1`, `FR-6`) và [Onboarding & Setup Guide](../common/onboarding-setup-guide.md).

---

## 1. BỨC TRANH VAI TRÒ CỦA M2 TRONG HỆ THỐNG FSP

Nếu M1 là "đường ống vận chuyển" thì **M2 là "cổng an ninh & sổ hộ khẩu tài nguyên"** của toàn bộ server:

* **M2 đứng ở đâu trong dòng chảy yêu cầu?**
  * M1 nhận frame và đẩy vào `fsp_dispatcher`.
  * M2 trực tiếp xử lý 5 sự kiện: `AUTH_REGISTER`, `AUTH_LOGIN`, `AUTH_LOGOUT`, `PERM_GET`, `PERM_SET`.
  * M3 (`fsp_vfs`, `fsp_transfer`, `fsp_search`) **bắt buộc phải hỏi M2 trước mọi thao tác**: hỏi `fsp_session_validate()` xem *ai đang gọi* (`401`), hỏi `fsp_can_access()` xem *có được phép không* (`403`), và gọi `fsp_perm_register*` / `remove*` / `rename` để đồng bộ metadata quyền với đĩa!
* **Bản đồ tệp tin thuộc sở hữu của M2 trên `HEAD`:**

| Thành phần trong M2 | Header | Triển khai C11 | Bộ Test Kiểm chứng |
| :--- | :--- | :--- | :--- |
| **Mật mã & CSPRNG** | [fsp_sha256.h](../../../include/common/fsp_sha256.h) | [fsp_sha256.c](../../../src/common/fsp_sha256.c) *(trong `libfsp_common`)* | [test_auth_permissions.c](../../../tests/test_auth_permissions.c) |
| **Quản lý Tài khoản** | [fsp_user.h](../../../include/server/fsp_user.h) | [fsp_user.c](../../../src/server/fsp_user.c) | `test_auth_permissions.c` |
| **Quản lý Phiên (RAM)** | [fsp_session.h](../../../include/server/fsp_session.h) | [fsp_session.c](../../../src/server/fsp_session.c) | `test_auth_permissions.c` |
| **Bộ máy Phân quyền** | [fsp_perm.h](../../../include/server/fsp_perm.h) | [fsp_perm.c](../../../src/server/fsp_perm.c) | `test_auth_permissions.c` |
| **Event Handlers** | [fsp_auth_handler.h](../../../include/server/fsp_auth_handler.h) | [fsp_auth_handler.c](../../../src/server/fsp_auth_handler.c) | `test_auth_permissions.c` + `test_client_api.c` |

* **Các yêu cầu sống còn M2 bảo vệ:** `UC01`–`UC03`, `UC13`, `FR-1.1`–`FR-1.7`, `FR-6.1`–`FR-6.7`, `NFR-A5` (ghi nguyên tử JSON), `NFR-C2`/`C3` (mutex & thứ tự khóa), `NFR-E2` (Probe 2 & Probe 3 Fail-Closed), `NFR-E3`/`E4` (Salted SHA-256, constant-time, lockout 5 phút, TTL 30 phút), [ADR-0002](../../adrs/0002-multi-user-session-cap-and-storage-lock.md) (PA1 8 phiên/user, `ctx->token` binding, username không phân biệt hoa/thường, `fsp_perm_update` nguyên tử).

---

## 2. LỘ TRÌNH LÀM CHỦ KIẾN THỨC THEO 6 TẦNG (LOW → HIGH)

```mermaid
flowchart BT
    L1["Tầng 1: Hàm băm SHA-256, Salt, CSPRNG & Constant-Time<br/>(fsp_sha256.c)"] --> L2["Tầng 2: Quản lý Tài khoản, Lockout CLOCK_MONOTONIC & NTFS Collision<br/>(fsp_user.c)"]
    L2 --> L3["Tầng 3: Vòng đời Phiên, UUID v4, PA1 Cap & Token Binding<br/>(fsp_session.c, fsp_auth_handler.c)"]
    L3 --> L4["Tầng 4: Linux Bitmask 9-bit vs ACL Mask & Bảng 7 Bước can_access<br/>(fsp_perm.c)"]
    L4 --> L5["Tầng 5: Lưu trữ Bền vững Nguyên tử (.tmp + fsync + rename) & Thứ tự Khóa<br/>(fsp_user.c, fsp_perm.c)"]
    L5 --> L6["Tầng 6: Sổ tay Đọc hiểu, Config & Tự kiểm tra Bảo vệ M2<br/>(Cookbook & Defense Q&A)"]
```

---

### TẦNG 1 — HÀM BĂM SHA-256, SALT, CSPRNG & CONSTANT-TIME (`fsp_sha256.c`)

#### 1.1. Tại sao tuyệt đối không lưu mật khẩu gốc và vì sao cần Salt ngẫu nhiên?
1. **Hàm băm mật mã một chiều (SHA-256 — FIPS 180-4):** Chuyển đầu vào độ dài bất kỳ thành chuỗi cố định **256 bit (32 byte = 64 ký tự hex)**. Có tính *hiệu ứng tuyết lở* (đổi 1 bit mật khẩu → ~50% bit đầu ra đổi) và không thể giải mã ngược.
2. **Tại sao băm trần `SHA256(password)` vẫn chưa đủ?**
   * Nếu An và Bình đều đặt mật khẩu `"123456"`, cả 2 có cùng chuỗi hash → kẻ lộ được `users.json` biết ngay 2 người dùng chung mật khẩu, và tra **Rainbow Table** (bảng băm tính sẵn hàng tỷ mật khẩu phổ biến) ra kết quả trong 1 mili-giây!
   * **Giải pháp — Per-User Random Salt:** Mỗi khi đăng ký, M2 gọi `fsp_random_hex(16, u.salt_hex, ...)` sinh **16 byte (128 bit = 32 ký tự hex)** ngẫu nhiên riêng cho tài khoản đó rồi lưu `SHA256(salt_hex || password)`. Cùng mật khẩu `"123456"` nhưng An và Bình có 2 chuỗi hash hoàn toàn khác nhau.

#### 1.2. Tại sao dùng `getrandom()` / `/dev/urandom` mà CẤM dùng `rand()`?
* `rand()` của thư viện chuẩn C là bộ sinh giả ngẫu nhiên tuyến tính (PRNG), chỉ cần biết seed (`time(NULL)`) là kẻ tấn công đoán trúng 100% salt và session token!
* `fsp_random_bytes()` trong [fsp_sha256.c](../../../src/common/fsp_sha256.c) lấy entropy mật mã trực tiếp từ nhân Linux qua syscall `getrandom()` (với fallback `/dev/urandom`, tự retry `EINTR`) — không thể đoán trước (**CSPRNG**).

#### 1.3. Tấn công Thời gian (Timing Attack) & `fsp_constant_time_memcmp()`
* Hàm chuẩn `strcmp()` / `memcmp()` **dừng ngay ở byte đầu tiên khác nhau**. Kẻ tấn công đo thời gian phản hồi cực chính xác có thể dò từng ký tự của token hoặc hash!
* `fsp_constant_time_memcmp()` luôn duyệt đủ cả `n` byte bằng phép toán bit không rẽ nhánh:
  ```c
  uint8_t diff = 0;
  for (size_t i = 0; i < n; ++i)
      diff |= (p1[i] ^ p2[i]);
  return diff == 0 ? 0 : -1;
  ```
* Thêm một lớp phòng thủ tinh tế trong `fsp_user_verify_login()`: ngay cả khi **`username` không tồn tại**, server vẫn chạy một lần **`fsp_sha256_hex()` giả (dummy)** để thời gian trả `401` của user không tồn tại tương đương user sai mật khẩu (chống dò danh sách username hợp lệ — *User Enumeration*).

---

### TẦNG 2 — QUẢN LÝ TÀI KHOẢN, BRUTE-FORCE LOCKOUT & VA CHẠM NTFS (`fsp_user.c`)

1. **Quy tắc đầu vào (`FR-1.1`):**
   * `username`: 3–32 ký tự `[A-Za-z0-9_]` (chặn dấu `/`, `..`, khoảng trắng, tab, newline — an toàn cho tên thư mục `/home/<username>`).
   * `password`: **6–128 byte** (kiểm tra `strlen`, khớp buffer `password[129]` ở cả server và client `NFR-E3b`).
   * `full_name`: tùy chọn, tối đa 100 byte.
2. **Tại sao đăng ký kiểm tra trùng không phân biệt hoa/thường, còn đăng nhập thì phân biệt (`ADR-0002`)?**
   * Trên **WSL2 / NTFS** (Windows host), thư mục `storage/server_root/home/an` và `home/An` là **CÙNG MỘT THƯ MỤC VẬT LÝ**! Nếu cho phép cả `"an"` và `"An"` đăng ký, hai người sẽ dùng chung thư mục cá nhân trên đĩa.
   * Vì thế `fsp_user_register()` dùng `ascii_streq_ci()` chặn đăng ký trùng hoa/thường (`409 Conflict`), trong khi `fsp_user_verify_login()` vẫn so khớp chính xác `strcmp()` theo tên đăng ký gốc.
3. **Bình đẳng người dùng & Nhóm cá nhân:**
   * Mọi tài khoản đăng ký đều nhận `id >= 1` tăng dần và mặc định `group_id = id` (mỗi người một nhóm riêng). **Không có vai trò Admin đặc quyền vượt quyền** (`SRS §2`).
   * `FSP_SYSTEM_OWNER_ID = 0` chỉ dành cho các thư mục khung hệ thống (`/`, `/home`, `/groups`, `/groups/group_<gid>`) và không bao giờ đăng nhập được.
4. **Chống Brute-Force bằng `CLOCK_MONOTONIC` (`NFR-E4`, `NFR-D3b`):**
   * Tại sao dùng `clock_gettime(CLOCK_MONOTONIC)` thay vì `time(NULL)` (`CLOCK_REALTIME`)? Vì đồng hồ hệ thống (`time()`) có thể bị NTP hoặc người dùng chỉnh lùi giờ làm sai lệch thời hạn khóa 5 phút hoặc TTL phiên 30 phút! `CLOCK_MONOTONIC` chỉ tăng đều đặn, bất biến trước việc chỉnh giờ hệ thống.
   * Bảng `g_failures[1000]` có cơ chế `evict_expired_failures_locked()` tự xả mục hết hạn và chọn nạn nhân xả (ưu tiên mục chưa khóa cũ nhất) khi đạt 1000 mục — **không bao giờ bị tràn bảng bởi tấn công dictionary nhiều username giả (`NFR-E4b`)**.

---

### TẦNG 3 — VÒNG ĐỜI PHIÊN, UUID v4, TRẦN PA1 & RÀNG BUỘC `ctx->token` (`fsp_session.c`)

1. **Token UUID v4 (RFC 4122):** Sinh từ 16 byte CSPRNG, gắn bit phiên bản `4` và biến thể `[89ab]` tạo chuỗi 36 ký tự (buffer `token[65]` chừa headroom). Được so khớp qua `token_equals_ct()` (đệm 0 đủ 64 byte + `fsp_constant_time_memcmp`).
2. **Sliding TTL 30 phút (`FSP_SESSION_TIMEOUT_S = 1800`):** Mỗi lần `fsp_session_validate()` hoặc `fsp_session_set_cwd()` thành công, `last_active_ms` được làm mới. Phiên quá hạn bị thu hồi lười khi truy cập và thu hồi chủ động bởi `reap_expired_locked()` mỗi khi tạo phiên mới.
3. **Trần PA1 — Tối đa 8 phiên đồng thời mỗi User (`FSP_MAX_SESSIONS_PER_USER = 8`, `ADR-0002`):**
   * Ngăn 1 user mở hàng chục kết nối chiếm cạn bảng phiên hoặc trần `FSP_MAX_CLIENTS = 64`.
   * Vượt trần → `fsp_session_create()` trả `FSP_SESSION_ERR_LIMIT (-2)` → `handle_auth_login()` trả **`409 Conflict`**.
   * *Ngoại lệ thông minh:* Nếu **chính socket đó** (`ctx->token[0] != '\0' && ctx->user_id == user.id`) đăng nhập lại đúng tài khoản đó khi đang ở mức 8/8, server tự hủy phiên cũ trên socket đó để cấp slot mới thay vì tự khóa chính mình!
4. **Ràng buộc `ctx->token` (Per-Socket Token Binding — Probe 2):**
   * Mọi lệnh bảo vệ (`AUTH_LOGOUT`, `PERM_GET`, `PERM_SET`, và toàn bộ lệnh M3) đều kiểm tra: client gửi `"token"` tường minh **VÀ** nếu socket đã gắn `ctx->token` thì bắt buộc `strcmp(ctx->token, token) == 0`. Nếu một kết nối đã đăng nhập là An lại lén nhét token của Bình vào JSON → trả ngay **`401 Unauthorized`**!

---

### TẦNG 4 — LINUX BITMASK 9-BIT VS ACL MASK & BẢNG QUYẾT ĐỊNH 7 BƯỚC (`fsp_perm.c`)

#### 4.1. Cạm bẫy số 1 của M2: Hai bảng mã bit KHÁC NHAU!
Hãy khắc cốt ghi tâm sự khác biệt này để không bao giờ trộn nhầm (Chuẩn `A3`):

| Bảng mã | Dùng ở đâu? | Giá trị bit | Ví dụ |
| :--- | :--- | :--- | :--- |
| **Linux Octal `perm_bits`** | Trường `perm_bits` của `fsp_path_meta_t` & lệnh `chmod` | **r = 4, w = 2, s = 1** (3 nhóm Owner `0700` / Group `0070` / Others `0007`) | `0644` = Owner `rw-` (6), Group `r--` (4), Others `r--` (4). Bit `s` (Share) thay cho `x` của Linux. |
| **Access / ACL `mask` (`fsp_access_t`)** | Tham số `fsp_can_access()`, `fsp_acl_entry_t.mask`, `grant_mask` (`1..7`) | **`FSP_ACCESS_READ = 1`, `FSP_ACCESS_WRITE = 2`, `FSP_ACCESS_SHARE = 4`** | `mask = 3` (`1 \| 2`) = `READ + WRITE` (Editor); `mask = 1` = `READ` (Viewer). |

#### 4.2. Thuật toán 7 Bước `fsp_can_access(user_id, path, access)` (SRS FR-6)
Đọc từng dòng từ trên xuống — **bước nào khớp trước thì quyết định ngay (short-circuit)**:

```text
Bước 0: path chưa đăng ký trong permissions.json, hoặc user_id == 0 (system),
        hoặc user không tồn tại trong users.json                   ──► DENY (false / 403)
Bước 1: user_id == meta.owner_id (Chủ sở hữu):
        • access == READ hoặc SHARE                                ──► ALLOW (luôn cho phép!)
        • access == WRITE                                          ──► ALLOW nếu (perm_bits & 0200) != 0
                                                                       (chính là cơ chế Read-only protection!)
Bước 2: meta.sharing_level == PRIVATE                              ──► DENY ngay lập tức!
        (BỎ QUA hoàn toàn bit Group/Others — kể cả perm = 0666!)       [PROBE 3]
Bước 3: meta.group_id != 0 && user.group_id == meta.group_id
        && bit GROUP_<access> bật (0040 / 0020 / 0010)             ──► ALLOW
Bước 4: meta.sharing_level == PUBLIC && access == READ             ──► ALLOW
Bước 5: meta.sharing_level == SHARED && acl[user_id] có bit access ──► ALLOW
Bước 6: Mọi trường hợp còn lại (kể cả bit Others 0007!)            ──► DENY (false / 403)
```

> **Tại sao Chủ sở hữu luôn có `READ` và `SHARE` ở Bước 1?** Để tránh tình huống tự khóa mình vĩnh viễn (*lockout*): ngay cả khi chủ sở hữu bật `Read-only protection` (`0400`/`0500`, tắt bit `0200` chống xóa/ghi đè nhầm), họ vẫn luôn xem được file và tự mở lại quyền ghi cho mình!

#### 4.3. Hai nguyên tắc bảo vệ nâng cao: Strict Owner Authority & Thừa hưởng Quyền Cha
* **Strict Owner Authority (`fsp_perm.c`):** Chỉ chính chủ (`is_owner(actor_id, m)`) mới được sửa `perm_bits` (`chmod`) và `sharing_level` (`PRIVATE`/`SHARED`/`PUBLIC`). Người được ủy quyền `SHARE` (qua Group hoặc ACL) chỉ được phép `grant`/`revoke` người khác trong `share_list` — không được tự ý biến file `SHARED` của chủ thành `PUBLIC` hay tắt quyền ghi của chủ!
* **Đệ quy an toàn (`recursive = true`):** `is_descendant_path("/home/a", "/home/a-b")` trả về `false` (phải khớp đúng dấu `/` ngay sau tiền tố). Hơn nữa, với từng mục con, server kiểm tra lại `allowed_locked(..., SHARE)` và `is_owner(...)` riêng lẻ → nếu thư mục của A chứa 1 tệp do B tạo ra, A đổi đệ quy không bao giờ leo thang chiếm quyền tệp của B!
* **Thừa hưởng quyền thư mục cha (`fsp_perm_register_inherit`, `FR-6.7`):** Khi tạo tệp/thư mục mới bên trong một thư mục đã được chia sẻ (`SHARED`/`PUBLIC`, trừ các container hệ thống `/`, `/home`, `/groups`), mục mới tự thừa hưởng `group_id`, `sharing_level`, bộ bit Nhóm (`0070`) và `acl` của thư mục cha — giúp làm việc nhóm tự nhiên như Google Drive!

---

### TẦNG 5 — LƯU TRỮ BỀN VỮNG NGUYÊN TỬ & THỨ TỰ KHÓA MUTEX

1. **Ghi nguyên tử chống mất dữ liệu khi mất điện (`NFR-A5`, `NFR-A5b`):**
   Cả `users.json` và `permissions.json` đều dùng đúng 6 bước trong `save_db_locked()`:
   `fopen("<db>.tmp", "w")` → ghi từng dòng JSON-lines (kiểm trả về `fprintf` & buffer escape không tràn) → kiểm `ferror()` + `fflush()` → **`fsync(fileno(f))`** (retry `EINTR`, ép kernel đẩy từ page cache xuống đĩa thật) → kiểm `fclose() == 0` → **`rename("<db>.tmp", "<db>")`** (thao tác nguyên tử ở mức POSIX filesystem). Nếu bất kỳ bước nào lỗi: `unlink("<db>.tmp")` và **rollback nguyên trạng mảng RAM**!
2. **Thứ tự khóa Mutex chống Deadlock (`NFR-C2`):**
   * `g_perm_lock` gọi xuống `fsp_user_find_by_id()` (lấy `g_user_lock`) → chiều khóa bắt buộc: **`fsp_vfs_lock` → `g_perm_lock` → `g_user_lock`**.
   * `g_user_lock` **tuyệt đối không bao giờ** gọi ngược sang `fsp_perm_*`!
   * `g_session_lock` là khóa lá độc lập.

---

### TẦNG 6 — SỔ TAY ĐỌC HIỂU, CONFIG CODE M2 & CÂU HỎI TỰ KIỂM TRA

| Yêu cầu cấu hình / Chỉnh sửa | Tệp đích | Hằng số / Hàm | Lưu ý |
| :--- | :--- | :--- | :--- |
| **Đổi số lần sai mật khẩu / thời gian khóa** | [fsp_user.h](../../../include/server/fsp_user.h) | `FSP_MAX_FAILED_LOGINS` (`5`), `FSP_LOCKOUT_SECONDS` (`300`), `fsp_user_set_lockout_ms()` | Không đặt `<= 0` trên production |
| **Đổi TTL phiên hoặc trần PA1/user** | [fsp_session.h](../../../include/server/fsp_session.h) | `FSP_SESSION_TIMEOUT_S` (`1800`), `FSP_MAX_SESSIONS_PER_USER` (`8u`), `fsp_session_set_max_per_user()` | Quá trần trả `409 Conflict` |
| **Đổi số người tối đa trong `share_list`** | [fsp_perm.h](../../../include/server/fsp_perm.h) · [fsp_perm.c](../../../src/server/fsp_perm.c) | `FSP_MAX_ACL_ENTRIES` (`32`), `FSP_PERM_ACL_STR_MAX` (`512u`) | Nếu tăng > 32 phải tính lại `FSP_PERM_ACL_STR_MAX` (`N × 13B`) và `lines[]` trong `handle_perm_get` |
| **Gán user vào cùng nhóm làm việc chung** | [fsp_user.h](../../../include/server/fsp_user.h) | `fsp_user_set_group(user_id, group_id)` *(hàm nội bộ)* | Khi ≥ 2 user cùng `group_id`, lần login sau tự tạo `/groups/group_<gid>` |

**6 Câu hỏi tự kiểm tra (Defense Self-Check):**
1. Tại sao phải băm `SHA256(salt + password)` và tại sao hàm đăng nhập vẫn chạy 1 vòng SHA-256 giả khi username không tồn tại?
2. Giải thích vì sao một tệp có `perm_bits = 0666` nhưng `sharing_level = PRIVATE` vẫn trả `403` với người ngoài?
3. Phân biệt bảng mã bit của `perm_bits` (`0644`) và bảng mã bit của `acl[].mask` (`1..7`)?
4. Tại sao `fsp_perm_update()` phải thực hiện toàn bộ thay đổi dưới 1 lần khóa `g_perm_lock` và 1 lần `save_db_locked()` duy nhất?
5. Tại sao M2 lại cấm đăng ký `"An"` khi đã có `"an"`, nhưng lúc đăng nhập vẫn phân biệt hoa/thường?
6. Điều gì xảy ra nếu user mở tab thứ 9 cho cùng tài khoản? Nếu chính tab đang mở đăng nhập lại tài khoản của mình khi đã có 8 tab thì sao?

> **Bước tiếp theo:** Mở [02-high-level-design.md](02-high-level-design.md) để xem sơ đồ kiến trúc, máy trạng thái xác thực/phân quyền và phân tích 6 quyết định kiến trúc cốt lõi của M2.
