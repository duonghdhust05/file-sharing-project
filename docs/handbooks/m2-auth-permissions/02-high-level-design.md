# 🏗️ M2 — HIGH-LEVEL DESIGN (HLD): AUTH, SESSION & PERMISSIONS
## Kiến trúc Bảo mật, Máy Trạng thái & Tư duy Lựa chọn Thiết kế từ Thực tiễn
### Phụ trách: Bùi Đức Hiếu (`20235931`) · Nhánh: `feat/m2-auth-permissions`

> **Mục tiêu tài liệu:** Trình bày trực quan bức tranh kiến trúc của phân hệ M2 (sơ đồ thành phần, thứ tự khóa, máy trạng thái, sơ đồ tuần tự) và giải thích **tại sao** M2 chọn mô hình phân quyền lai 7 bước, phiên RAM có trần PA1, và lưu trữ JSON-lines nguyên tử — đối chiếu với các hệ thống thực tế ngoài thị trường (Linux POSIX ACL, Google Drive, GitHub, OAuth/Session Stores).
>
> **Đọc trước:** [01-domain-core-knowledge.md](01-domain-core-knowledge.md) · **Đối chiếu chuẩn:** [SDD.md §5](../../pdf-document/SDD.md#5-m2--người-dùng-phiên--phân-quyền-bùi-đức-hiếu) · [ADR-0002](../../adrs/0002-multi-user-session-cap-and-storage-lock.md).

---

## 1. SƠ ĐỒ KIẾN TRÚC THÀNH PHẦN & HỆ THỐNG KHÓA CỦA M2

```mermaid
flowchart TB
    subgraph M1_CALLER["Tầng M1: Dispatcher (client_thread)"]
        DISP["fsp_dispatcher\nAUTH_* · PERM_*"]
    end

    subgraph M2_CORE["Phân hệ M2: Auth, Session & Permissions"]
        AH["fsp_auth_handler.c\nauth_validate_session (ctx->token binding)\nAUTH_REGISTER / LOGIN / LOGOUT\nPERM_GET / PERM_SET"]
        SESS["fsp_session.c\n[g_session_lock]\nUUID v4 · TTL 30m · PA1 Cap 8\nConstant-Time Token Compare"]
        PERM["fsp_perm.c\n[g_perm_lock]\n7-Step fsp_can_access (0..6)\nStrict Owner Authority\nAtomic fsp_perm_update + Recursive"]
        USER["fsp_user.c\n[g_user_lock]\nSalted SHA-256 · Case-Insensitive Reg\nMonotonic 5-Fail Lockout"]
        CRYPTO["fsp_sha256.c (libfsp_common)\nFIPS 180-4 · CSPRNG · Constant-Time"]

        AH --> SESS & PERM & USER
        PERM -->|"Chiều khóa cứng:\ng_perm_lock -> g_user_lock"| USER
        USER --> CRYPTO
        SESS --> CRYPTO
    end

    subgraph M3_CROSS["Tương tác hai chiều với M3"]
        VFS["fsp_vfs.c / fsp_transfer.c / fsp_search.c\n[fsp_vfs_lock]"]
    end

    subgraph DISK["Kho Lưu trữ Bền vững (Atomic .tmp + fsync + rename)"]
        UDB[("storage/users.json")]
        PDB[("storage/permissions.json")]
    end

    DISP --> AH
    AH -.->|"prepare_home / prepare_group\nnormalize_virtual / transfer_abort"| VFS
    VFS -.->|"session_validate\nfsp_can_access / register / remove / rename"| SESS & PERM & USER
    USER <--> UDB
    PERM <--> PDB
```

> **Kiến trúc thứ tự khóa toàn cục:** `fsp_vfs_lock` → `g_perm_lock` → `g_user_lock` (mũi tên một chiều, không bao giờ có chu trình → **không thể deadlock**). `g_session_lock` hoàn toàn tách biệt (khóa lá).

---

## 2. SƠ ĐỒ MÁY TRẠNG THÁI (STATE MACHINES)

### 2.1. Máy trạng thái 1 — Tài khoản & Chống Brute-Force (`fsp_user.c`)

```mermaid
stateDiagram-v2
    [*] --> Unregistered
    Unregistered --> Active: "AUTH_REGISTER hợp lệ + prepare_home OK\n(409 nếu trùng ASCII case-insensitive)"
    Unregistered --> Unregistered: "prepare_home lỗi -> rollback fsp_user_remove()"

    state Active {
        [*] --> Normal
        Normal --> CountingFails: "Sai mật khẩu (count = 1..4)"
        CountingFails --> CountingFails: "Sai tiếp (count < 5)"
        CountingFails --> Normal: "Đăng nhập đúng -> clear_failure()\nhoặc hết cửa sổ 5 phút -> evict"
        CountingFails --> LockedOut: "Sai lần thứ 5 -> locked_until = now + 5m"
        LockedOut --> LockedOut: "Thử đăng nhập khi now < locked_until -> 401 ngay"
        LockedOut --> Normal: "CLOCK_MONOTONIC vượt locked_until -> evict"
    }
```

### 2.2. Máy trạng thái 2 — Vòng đời Phiên & Ràng buộc Socket (`fsp_session.c` + `client_ctx_t`)

```mermaid
stateDiagram-v2
    [*] --> Unauthenticated: "Kết nối TCP mới (ctx->token = empty)"
    Unauthenticated --> Rejected401: "Gọi lệnh bảo vệ -> 401"
    Unauthenticated --> CapReached409: "AUTH_LOGIN đúng nhưng user đã có 8 phiên -> 409"
    Unauthenticated --> Authenticated: "AUTH_LOGIN OK -> cấp UUID v4, gán ctx->token & cwd=/home/<user>"

    state Authenticated {
        [*] --> ActiveSession
        ActiveSession --> ActiveSession: "Request có token == ctx->token & chưa quá TTL 30m\n-> trượt last_active_ms = now"
        ActiveSession --> ReplacedSameSocket: "AUTH_LOGIN lại trên cùng socket\n-> abort upload, hủy token cũ, tạo token mới"
        ReplacedSameSocket --> ActiveSession
    }

    Authenticated --> Invalidated: "AUTH_LOGOUT (hủy token, xóa ctx->token)\nhoặc đứt TCP (cleanup hook)\nhoặc quá TTL 30m (reap_expired)"
    Invalidated --> Unauthenticated: "Mọi request dùng token cũ -> 401 (Probe 2)"
```

### 2.3. Cây Quyết định 7 Bước `fsp_can_access(user_id, path, access)` (`fsp_perm.c`)

```mermaid
flowchart TD
    S0{"Bước 0:\nCó bản ghi path &\nuser_id != 0?"}
    S0 -->|"Không"| D0["DENY (403)"]
    S0 -->|"Có"| S1{"Bước 1:\nuser_id == owner_id?"}
    S1 -->|"Có"| S1A{"action == WRITE?"}
    S1A -->|"Không (READ/SHARE)"| A1["ALLOW"]
    S1A -->|"Có"| S1B{"bit 0200\nOWNER_WRITE bật?"}
    S1B -->|"Có"| A1
    S1B -->|"Không"| D1["DENY (403 - Read-only)"]

    S1 -->|"Không"| S2{"Bước 2:\nlevel == PRIVATE?"}
    S2 -->|"Có"| D2["DENY (403)\n(Probe 3: Bỏ qua 0666!)"]
    S2 -->|"Không"| S0B{"user tồn tại\ntrong users.json?"}
    S0B -->|"Không"| D0
    S0B -->|"Có"| S3{"Bước 3:\nmeta.group != 0 &&\nuser.group == meta.group &&\nbit GROUP_<action> bật?"}
    S3 -->|"Có"| A3["ALLOW"]
    S3 -->|"Không"| S4{"Bước 4:\nlevel == PUBLIC &&\naction == READ?"}
    S4 -->|"Có"| A4["ALLOW"]
    S4 -->|"Không"| S5{"Bước 5:\nlevel == SHARED &&\nacl[user_id] & action?"}
    S5 -->|"Có"| A5["ALLOW"]
    S5 -->|"Không"| D6["Bước 6: DENY (403)\n(Không dùng bit Others)"]
```

---

## 3. SƠ ĐỒ TUẦN TỰ LUỒNG TRỌNG TÂM (`PERM_SET` NGUYÊN TỬ & `AUTH_REGISTER` ROLLBACK)

```mermaid
sequenceDiagram
    participant C as Client (M4)
    participant AH as fsp_auth_handler (M2)
    participant VFS as fsp_vfs (M3)
    participant U as fsp_user (M2)
    participant P as fsp_perm (M2)

    Note over C,P: Luồng A — AUTH_REGISTER có bảo vệ Rollback Disk <-> User DB
    C->>AH: AUTH_REGISTER {username, password}
    AH->>U: fsp_user_register() -> kiểm trùng CI -> sinh salt 16B -> lưu users.json (.tmp+fsync+rename)
    U-->>AH: 201 Created (user_id)
    AH->>VFS: fsp_vfs_prepare_home(user_id, home_path)
    alt Tạo thư mục /home/<user> thất bại
        VFS-->>AH: Error (403/500)
        AH->>U: fsp_user_remove(user_id) (Rollback RAM + users.json!)
        AH-->>C: ERROR_RESP (không để lại tài khoản ma)
    else Thành công
        VFS-->>AH: 200 OK (/home/<user>, 0755, PRIVATE)
        AH-->>C: 201 Created {user_id}
    end

    Note over C,P: Luồng B — PERM_SET nguyên tử (chmod + level + grant + recursive)
    C->>AH: PERM_SET {token, path, perm, level, grant_user, grant_mask, recursive:true}
    AH->>AH: auth_validate_session(khớp ctx->token) + fsp_vfs_normalize_virtual(cwd, path)
    AH->>U: fsp_user_find_by_name(grant_user) -> kiểm 404 trước khi sửa!
    AH->>P: fsp_perm_update(actor_id, path, &upd)
    P->>P: lock(g_perm_lock) -> kiểm SHARE & Strict Owner Authority
    P->>P: snapshot backup g_metas -> áp dụng root + từng con (kiểm SHARE/is_owner mỗi con)
    P->>P: save_db_locked() (.tmp + fsync + rename) — lỗi thì memcpy rollback toàn bộ!
    P-->>AH: 200 OK (hoặc 400 / 403 / 404 / 413 / 500)
    AH-->>C: EVENT_RESP 200 hoặc ERROR_RESP
```

---

## 4. SÁU QUYẾT ĐỊNH KIẾN TRÚC CỐT LÕI CỦA M2 (TƯ DUY TĂNG TIẾN + HỆ THỐNG THẬT)

### AD-M2-01: Mô hình Phân quyền Lai (Linux DAC 9-bit + Sharing Level + ACL) vs Thuần Linux `chmod`

* **Ý tưởng ban đầu (Naive):** Chỉ dùng đúng 9 bit `rwx` kiểu Linux (`0644`, `0755`) cho Owner/Group/Others.
* **Vấn đề thực tế khi chia sẻ file nhóm:** Với thuần 9 bit Linux, nếu An muốn chia sẻ 1 tệp **chỉ riêng cho Bình** (mà không cho Chi xem), An không làm được trừ khi nhờ quản trị viên tạo hẳn một OS group mới chỉ gồm `{An, Bình}`! Ngược lại, nếu chỉ dùng ACL kiểu Google Drive thì lại không đáp ứng yêu cầu đề bài R6 (*"Permission Management similar to Linux"*).
* **Hệ thống thực tế làm gì?** Linux hiện đại bổ sung **POSIX ACL (`setfacl`/`getfacl`)** chồng lên 9 bit DAC cơ bản; còn **Google Drive / Dropbox / Nextcloud** đưa ra 3 mức trực quan `Private / Shared (Restricted) / Public (Anyone with link)`.
* **Quyết định của FSP M2:** Kết hợp cả 2 với **ưu tiên phân tầng 7 bước 0–6**:
  * `PRIVATE` đóng vai trò **cầu dao ngắt tổng (Kill Switch)** ở Bước 2 — chặn mọi người ngoài kể cả khi bit là `0666` (Probe 3).
  * `perm_bits` giữ nguyên triết lý Linux `r/w/s` (nhóm Owner `0200` tạo tính năng *Read-only protection*, nhóm Group `0070` điều khiển không gian nhóm `/groups/group_<gid>`).
  * `share_list` ACL (`FSP_MAX_ACL_ENTRIES = 32`) cho phép chia sẻ đích danh từng cá nhân với quyền `Viewer (r)` / `Editor (rw)` / `Share (s)`.
* **Đánh đổi chấp nhận:** Khác Linux thật ở 1 điểm có chủ đích (`SRS FR-6`): không kiểm tra bit duyệt dây chuyền của tất cả thư mục cha (chỉ kiểm tra trên chính tài nguyên đích) để người dùng chia sẻ trực tiếp 1 file sâu `/home/an/BaoCao/file.pdf` cho Bình mà không phải mở quyền thư mục `/home/an`!

---

### AD-M2-02: Mọi Tài khoản Bình đẳng + Strict Owner Authority vs Super-Admin Override

* **Ý tưởng ban đầu (Naive):** Người đăng ký đầu tiên (`id = 1`) là `Admin` có toàn quyền đọc/sửa/xóa file `PRIVATE` của tất cả mọi người.
* **Tại sao nó gây rủi ro UX & bảo mật trong ứng dụng chia sẻ file nhóm?** Trong môi trường chia sẻ tài liệu (giống Google Drive cá nhân), người dùng kỳ vọng tệp `PRIVATE` của mình thực sự riêng tư. Hơn nữa, nếu một thành viên được cấp quyền `SHARE` trên thư mục của chủ sở hữu mà lại đổi được `level` thành `PUBLIC` hoặc đổi `perm_bits` khóa quyền ghi của chủ sở hữu → xảy ra **leo thang quyền (Privilege Escalation)**.
* **Quyết định của FSP M2 (v3.3/v3.4):**
  * **Bỏ nhánh Admin bypass** trong `fsp_can_access()` — mọi user `id >= 1` bình đẳng.
  * **Strict Owner Authority:** Chỉ chủ sở hữu (`owner_id == actor_id`) mới được gọi `chmod` (`perm_bits`) và `set_level` (`PRIVATE`/`SHARED`/`PUBLIC`). Người có quyền `SHARE` nhưng không phải chủ chỉ được quản lý danh sách `share_list` (`grant`/`revoke`).

---

### AD-M2-03: Stateful Session Token trong RAM (UUID v4) vs Stateless JWT

* **Ý tưởng ban đầu (Naive) / So sánh JWT:** Dùng JWT (JSON Web Token ký HMAC) để không cần lưu bảng phiên trên server.
* **Tại sao Stateful RAM Session thắng tuyệt đối trong FSP?**
  1. Yêu cầu `FR-1.5` & `NFR-D1` đòi hỏi **đăng xuất (`AUTH_LOGOUT`) hoặc ngắt kết nối TCP phải hủy token NGAY LẬP TỨC** (Probe 2). Với JWT stateless, token vẫn sống cho đến khi hết hạn trừ khi bạn lại phải dựng thêm 1 bảng blacklist trong RAM!
  2. Mỗi phiên FSP vốn đã phải giữ trạng thái **`cwd`** (thư mục hiện tại) và **trần 8 phiên/user PA1** — nên lưu tập trung trong bảng `g_sessions` trên RAM là đơn giản nhất, hủy tức thì `O(1)` (swap-with-last), và không tốn thêm mật mã ký JWT.
* **Đánh đổi:** Khi server restart hoặc failover sang Cold-Standby (`ADR-0001`), bảng phiên RAM bị xóa sạch → client phải tự Re-Auth lại (đã giải quyết trọn vẹn bằng Mode 2 Auto-Reconnect của M4!).

---

### AD-M2-04: Trần Phiên PA1 (Tối đa 8 Phiên/User — `409`) vs Single-Session Kick (PA2/PA3) (`ADR-0002`)

* **3 phương án đã cân nhắc trong [ADR-0002](../../adrs/0002-multi-user-session-cap-and-storage-lock.md):**
  * *PA2 (Chỉ cho 1 phiên, đăng nhập mới đá phiên cũ):* Phá vỡ kịch bản người dùng mở đồng thời 1 cửa sổ GUI + 1 CLI hoặc 2 cửa sổ thao tác song song, và phá vỡ bài test đa luồng.
  * *PA3 (Chỉ cho 1 phiên, từ chối đăng nhập mới):* Nếu máy client rớt mạng (kết nối half-open chưa kịp chạm 30s `SO_RCVTIMEO`), người dùng bị khóa ngoài không tự reconnect được!
  * ***PA1 (Đã chọn):*** Giới hạn `FSP_MAX_SESSIONS_PER_USER = 8` (thu hồi phiên hết hạn trước khi đếm; vượt trần trả `409`; cùng socket đăng nhập lại cùng user thì tự thay slot của mình). Vừa chống chiếm dụng tài nguyên, vừa giữ trọn UX đa cửa sổ kiểu FileZilla.

---

### AD-M2-05: Cập nhật Nguyên tử `fsp_perm_update()` (1 Lock + 1 Disk Write + Full Rollback) vs Gọi Rời Rạc

* **Ý tưởng ban đầu (Naive):** Trong `handle_perm_set()`, lần lượt gọi `fsp_perm_chmod()` (ghi đĩa lần 1) → `fsp_perm_set_level()` (ghi đĩa lần 2) → `fsp_perm_grant()` (ghi đĩa lần 3).
* **Tại sao nó gãy dưới tải đa luồng?**
  * Giữa lần khóa 1 và lần khóa 2, một thread khác có thể xen vào sửa cùng đường dẫn (**TOCTOU Lost Update**).
  * Nếu bước 3 (`grant` người thứ 33 → `413`) thất bại, bước 1 và bước 2 đã kịp ghi xuống đĩa mất rồi (**Partial Update — dữ liệu nửa vời**)!
* **Quyết định của FSP M2 (`ADR-0002`):** Gom toàn bộ vào một giao dịch nguyên tử `fsp_perm_update()`: giữ `g_perm_lock` 1 lần → tạo bản sao `backup` toàn mảng `g_metas` → áp dụng mọi thay đổi (kể cả đệ quy) → ghi đĩa 1 lần duy nhất → lỗi ở bất kỳ nút nào thì `memcpy(g_metas, backup, ...)` khôi phục 100%!

---

### AD-M2-06: Lưu trữ JSON-Lines Nguyên tử (`.tmp + fsync + rename`) vs SQLite

* **Hệ thống thực tế làm gì?** Các hệ thống lớn dùng SQLite (WAL mode) hoặc PostgreSQL để có ACID, chỉ mục B-Tree và truy vấn phức tạp.
* **Tại sao FSP M2 chọn JSON-Lines (`.tmp + fsync + rename`)?**
  * Quy mô bài toán là nhóm 5–30 người và `< 1.000` tệp → toàn bộ bảng nạp gọn trong RAM (vài trăm KB), không cần thêm thư viện ngoài `libsqlite3-dev`, file `users.json` và `permissions.json` đọc trực tiếp được bằng mắt khi chấm bài & debug.
  * Vẫn đạt tính **Atomicity & Durability** thực thụ (chống file bị cắt nửa chừng khi crash) nhờ mẫu kinh điển của POSIX: ghi tệp tạm `.tmp` → `fflush()` → `fsync()` → `fclose()` → `rename()` nguyên tử.

---

> **Bước tiếp theo:** Mở [03-low-level-design.md](03-low-level-design.md) để đi sâu vào bố cục struct, luồng E2E Happy + Error, tối ưu C11, SOLID/Patterns/TDD, kết quả kiểm chứng 16 test của M2, giới hạn hiện tại và lộ trình nâng cấp lên Argon2id / SQLite / Redis trong tương lai.
