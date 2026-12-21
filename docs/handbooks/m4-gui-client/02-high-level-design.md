# 🏗️ M4 — HIGH-LEVEL DESIGN (HLD): CLIENT SDK, GTK 3 GUI & CLI
## Kiến trúc 4 Lớp, Máy Trạng thái Resilience & Tư duy Thiết kế Client từ Thực tiễn
### Phụ trách: Hà Đức Dương (`20235923`) · Nhánh: `feat/m4-gui-client`

> **Mục tiêu tài liệu:** Trình bày trực quan kiến trúc 4 lớp tách rời của phía Client (`SDK` → `Async Net & Resilience` → `Sans-IO UI Logic` → `GTK 3 / CLI`), máy trạng thái kết nối Mode 2, máy trạng thái màn hình Đăng nhập/Chính, sơ đồ tuần tự `g_idle_add()` & Failover, cùng 6 quyết định kiến trúc cốt lõi đối chiếu với **FileZilla Client**, **Google Drive**, **gRPC/AWS SDK** và các desktop app hiện đại.
>
> **Đọc trước:** [01-domain-core-knowledge.md](01-domain-core-knowledge.md) · **Đối chiếu chuẩn:** [SDD.md §7](../../pdf-document/SDD.md#7-m4--client-sdk-gui-gtk-3--cli-hà-đức-dương) · [ADR-0001](../../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md).

---

## 1. KIẾN TRÚC 4 LỚP ĐỘC LẬP PHÍA CLIENT (`CMakeLists.txt`)

```mermaid
flowchart TB
    subgraph L4["Lớp 4: Presentation & Entrypoints (Mỏng — Không chứa logic nghiệp vụ phức tạp)"]
        GUI["fsp_client_gui (GTK 3 Main Thread)\ngui_login.c · gui_main.c · gui_dialogs.c\n(FileZilla 2-Pane · Google Drive Perm · Folder Picker)"]
        CLI["fsp_client_cli (Terminal — Độc lập X11)\ncli_main.c + cli_cmd.c (23 lệnh)"]
    end

    subgraph L3["Lớp 3: Sans-IO UI State Machines (100% Headless Testable dưới ASan & TSan)"]
        GLOG["libfsp_gui_login_logic.a\nForm Validation · req_id Busy Lock · Auth FSM"]
        GMAIN["libfsp_gui_main_logic.a\nLocal Dir · Queue 64 · Picker Validation · Perm/Search Helpers"]
    end

    subgraph L2["Lớp 2: Async Network Worker & Resilience Mode 2"]
        CNET["libfsp_client_net.a (src/client_net.c)\nFIFO Queue (mu + cv CLOCK_MONOTONIC) · Worker pthread\nHeartbeat 10s · Backoff+Jitter · Active-Standby Failover · secure_zero()"]
    end

    subgraph L1["Lớp 1: Client SDK & Bilingual i18n"]
        CAPI["libfsp_client_api.a\nfsp_client_api.c (23 ops + .part + CRC32 + TSV parsers)\nfsp_i18n.c (EN mặc định / VI 100% không trộn)"]
    end

    COMMON["M1: libfsp_common.a\nfsp_socket · fsp_packet · fsp_crc32 · fsp_json"]

    GUI --> GLOG & GMAIN
    GUI -->|"client_net_post()"| CNET
    CNET -->|"dispatch_fn -> g_idle_add()"| GUI
    CNET --> CAPI
    CLI --> CAPI
    CLI -.->|"parse --backup"| CNET
    GLOG & GMAIN --> CAPI
    CAPI --> COMMON
```

---

## 2. SƠ ĐỒ MÁY TRẠNG THÁI (STATE MACHINES)

### 2.1. Máy trạng thái 1 — Động cơ Kết nối & Resilience Mode 2 (`client_net.c` — `ADR-0001`)

```mermaid
stateDiagram-v2
    [*] --> Disconnected
    Disconnected --> ConnectedNoAuth: "CMD_CONNECT thành công\n(ghi endpoint, đặt SO_RCV/SNDTIMEO)"
    ConnectedNoAuth --> LoggedIn: "CMD_LOGIN 200 OK\n-> save_session_creds(user, pass, cwd)"
    ConnectedNoAuth --> Disconnected: "CMD_DISCONNECT hoặc đứt mạng"

    state LoggedIn {
        [*] --> IdleWaiting
        IdleWaiting --> HeartbeatPing: "pthread_cond_timedwait(10s) ETIMEDOUT"
        HeartbeatPing --> IdleWaiting: "PING -> PONG OK"
        IdleWaiting --> ExecutingCmd: "Có lệnh trong FIFO queue"
        ExecutingCmd --> IdleWaiting: "Hoàn thành lệnh (cập nhật saved_cwd nếu CD)"
    }

    LoggedIn --> Disconnected: "CMD_LOGOUT / CMD_DISCONNECT / client_net_stop\n-> clear_session_creds (secure_zero!)"
    LoggedIn --> AuthFailed: "Server trả 401 rõ ràng\n-> clear_session_creds (KHÔNG silent re-auth!)"
    LoggedIn --> Reconnecting: "Mất kết nối TCP khi PING hoặc thực thi lệnh"

    state Reconnecting {
        [*] --> RotateEndpoint
        RotateEndpoint --> BackoffWait: "attempt 2..4 (0.5s->4s +/-15% jitter,\nđánh thức ngay nếu Logout/Stop)"
        RotateEndpoint --> TryConnectReAuth: "attempt 1 (xoay sang --backup trước nếu có)"
        BackoffWait --> TryConnectReAuth
        TryConnectReAuth --> RestoreCWD: "Connect + AUTH_LOGIN 200 OK"
        TryConnectReAuth --> RotateEndpoint: "Lỗi mạng / 5xx -> thử endpoint tiếp theo"
    }

    Reconnecting --> LoggedIn: "RestoreCWD (fallback home nếu 404/403)\n-> CLIENT_CONN_RECONNECTED\n(retry 1 lần nếu lệnh chỉ đọc!)"
    Reconnecting --> AuthFailed: "Re-Auth nhận 401/403/400 -> dừng ngay + secure_zero()"
    Reconnecting --> Exhausted: "Hết 4 vòng retry -> secure_zero() + CLIENT_CONN_DISCONNECTED"
    AuthFailed --> Disconnected: "UI ẩn Main Window -> quay về Login Window"
    Exhausted --> Disconnected: "UI ẩn Main Window -> quay về Login Window"
```

### 2.2. Máy trạng thái 2 — Luồng Đăng nhập / Đăng ký Chống Bấm Lặp (`gui_login_logic.c`)

```mermaid
stateDiagram-v2
    [*] --> Ready: "busy = false, pending_req_id = 0"
    Ready --> Ready: "Validate input sai -> hiện lỗi EN/VI, không gửi mạng"
    Ready --> Connecting: "Bấm Sign In / Register -> gui_login_begin_request()\nbusy = true (khóa nút NFR-F3), post CMD_CONNECT"
    Connecting --> Ready: "CONNECT lỗi -> hiện lỗi, busy = false, secure_zero(password)"
    Connecting --> Authenticating: "CONNECT OK -> GUI_LOGIN_OUTCOME_SEND_AUTH\npost CMD_LOGIN / CMD_REGISTER"
    Authenticating --> Ready: "REGISTER 201 OK -> hiện thông báo xanh, busy = false"
    Authenticating --> Ready: "Lỗi 401/409/400 -> hiện lỗi EN/VI, busy = false, secure_zero(password)"
    Authenticating --> SessionActive: "LOGIN 200 OK -> secure_zero(password)\nẨn Login Window -> Mở Main Window 2 ngăn"
    SessionActive --> Ready: "Logout / 401 / Mất kết nối -> reset_pending(), hiện lại Login"
```

---

## 3. SƠ ĐỒ TUẦN TỰ: TRUYỀN FILE KHÔNG TREO UI (`g_idle_add`) & FAILOVER ACTIVE-STANDBY

```mermaid
sequenceDiagram
    participant U as Người dùng (GTK Main Thread)
    participant Q as FIFO Queue (mu + cv)
    participant W as Worker Thread (client_net.c)
    participant P as Server Primary (:8088)
    participant S as Server Standby (:8089)

    Note over U,P: 1. Download 500 MB không treo giao diện (NFR-F1, NFR-F4)
    U->>Q: Bấm Download -> client_net_post(CMD_DOWNLOAD) (trả về ngay!)
    Note over U: Người dùng vẫn cuộn ngăn Local, mở menu mượt mà!
    Q->>W: Worker lấy CMD_DOWNLOAD -> gọi fsp_client_download_file()
    loop ~8.000 chunk 64 KB (nhưng throttle chỉ phát khi % nguyên đổi)
        P-->>W: FILE_CHUNK (64 KB + CRC32)
        W->>U: on_net_progress() -> g_idle_add(CLIENT_EV_PROGRESS, pct%)
        U->>U: Cập nhật GtkCellRendererProgress tại chỗ theo req_id
    end
    W->>U: g_idle_add(CLIENT_EV_RESULT, 200 OK) -> Refresh ngăn Local

    Note over U,S: 2. Primary (:8088) dừng nóng -> Auto-Failover sang Standby (:8089) (NFR-D4)
    W->>P: Heartbeat PING (sau 10s rỗi) hoặc CMD_LIST
    P--xW: Kết nối bị đóng / ECONNRESET
    W->>U: g_idle_add(CLIENT_CONN_RECONNECTING, 1/4, 127.0.0.1:8089)
    W->>S: TCP Connect (:8089) + AUTH_LOGIN + DIR_CHANGE(saved_cwd)
    S-->>W: 200 OK (đọc cùng storage/ -> RPO = 0, RTO <= 5s!)
    W->>U: g_idle_add(CLIENT_CONN_RECONNECTED, :8089)
    opt Nếu lệnh vừa rớt là lệnh chỉ đọc (vd CMD_LIST)
        W->>S: Tự retry CMD_LIST 1 lần -> trả kết quả 200 OK về UI
    end
```

---

## 4. SÁU QUYẾT ĐỊNH KIẾN TRÚC CỐT LÕI CỦA M4 (TƯ DUY TĂNG TIẾN + HỆ THỐNG THẬT)

### AD-M4-01: Tách 4 Lớp & Sans-IO UI Logic vs Viết Trực tiếp Toàn bộ trong Callback GTK

* **Ý tưởng ban đầu (Naive):** Đặt toàn bộ `fsp_connect`, `fsp_send_frame`, validate form, cập nhật mảng hàng đợi và định dạng lỗi trực tiếp vào trong hàm `on_btn_login_clicked(GtkButton *btn, ...)`!
* **Tại sao nó là thảm họa bảo trì & kiểm thử?**
  1. CLI Client (`fsp_client_cli`) phải viết lại toàn bộ code gọi mạng lần thứ hai (nhân đôi bug!).
  2. Không thể chạy unit test tự động trên CI headless (không có màn hình X11) và không thể chạy **ASan+UBSan** (vì `libgtk3` có leak nội bộ riêng).
* **Hệ thống thực tế làm gì?** Triết lý **Sans-IO** (phổ biến trong Rust/Python/C networking hiện đại) & **MVVM / Passive View** tách *State Machine thuần* khỏi *View Widget*.
* **Quyết định của FSP M4:** Tách sạch 4 lớp (`libfsp_client_api` → `libfsp_client_net` → `libfsp_gui_*_logic` → `GTK/CLI`). Kết quả: **64 bài test M4** (gồm toàn bộ logic Login, Main 2 ngăn, Transfer Queue, Perm Dialog, Search, Folder Picker, Failover Mode 2) chạy tự động **100% headless sạch ASan+UBSan & TSan** trong vài giây!

---

### AD-M4-02: Luồng Worker `client_net` + `dispatch_fn` Seam (`g_idle_add`) vs `gdk_threads_enter()`

* **Cách cũ (đã bị khai tử trong GTK 3.6+):** Dùng khóa toàn cục `gdk_threads_enter()` / `gdk_threads_leave()` để gọi hàm GTK từ luồng phụ → dễ deadlock và đã bị deprecated hoàn toàn trong GTK 3/4.
* **Cách hiện đại (GTK 3/4, Electron, Android `Handler.post`, iOS `DispatchQueue.main.async`):** Luồng nền đóng gói kết quả thành một bản tin độc lập trên heap rồi đẩy vào hàng đợi sự kiện của Main Thread qua `g_idle_add()`.
* **Điểm thông minh của M4:** `client_net.c` **không gọi thẳng `g_idle_add()`** mà gọi qua con trỏ hàm `client_net_dispatch_fn dispatch_fn`!
  * Ở `fsp_client_gui`: `dispatch_fn` là 10 dòng bọc `g_idle_add()`.
  * Ở `tests/test_client_net.c`: `dispatch_fn` đẩy thẳng sự kiện vào mảng kiểm tra có mutex → test toàn bộ đa luồng & failover mà **không cần link GLib/GTK**!

---

### AD-M4-03: Resilience Mode 2 (Re-Auth + CWD Restore) vs Mode 1 (Chỉ nối lại TCP) ([ADR-0001](../../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md))

* **Bối cảnh:** Server FSP lưu phiên trong RAM và hủy phiên ngay khi đứt TCP (`NFR-D1`). Nếu client chỉ nối lại TCP (Mode 1) thì lệnh tiếp theo chắc chắn ăn `401 Unauthorized` và đá người dùng ra màn hình đăng nhập — trải nghiệm failover hoàn toàn vỡ!
* **Quyết định (Mode 2 có rào chắn an toàn):** Giữ thông tin đăng nhập tạm chỉ trong RAM của worker để tự `AUTH_LOGIN` + khôi phục `cwd` khi chuyển sang Primary khởi động lại hoặc Standby `:8089`, nhưng kèm **3 rào chắn thép**:
  1. Xóa trắng `saved_pass` bằng `secure_zero()` (`volatile`) trên mọi đường thoát.
  2. Gặp `401` rõ ràng (khi kết nối còn sống hoặc lúc Re-Auth) → dừng ngay lập tức, không lặp retry gây khóa tài khoản 5 phút (`NFR-E4`).
  3. Không bao giờ retry lệnh ghi/truyền file (`NFR-A3`).

---

### AD-M4-04: Hộp thoại Phân quyền Tối giản kiểu Google Drive vs Bảng 9 Checkbox Rối mắt

* **Ý tưởng ban đầu (Naive):** Hiển thị đầy đủ ma trận 3×3 (`Owner / Group / Others` × `r / w / s`) kèm ô nhập octal `0644`.
* **Vấn đề UX phát hiện khi chạy thử thực tế:** Người dùng thường rất dễ tick nhầm bit `Group` hoặc `Others` rồi bối rối vì sao ở mức `PRIVATE` vẫn không ai vào được, hoặc vô tình lộ quyền cho nhóm khi chỉ định chia sẻ 1 người!
* **Quyết định của FSP M4 (SRS v3.4 §6.3):** Thiết kế lại theo hình mẫu **Google Drive**:
  * 3 nút chọn trực quan `Private / Shared / Public` kèm nhãn mô tả động giải thích rõ ai được xem.
  * 1 checkbox `Read-only protection` sinh bit **Owner-only** (`0600`/`0700` hoặc `0400`/`0500`, xóa sạch `0077` chống lộ quyền nhóm ngoài ý muốn).
  * Khung `Shared with` chỉ hiện khi chọn `Shared` với dropdown vai trò dễ hiểu `Viewer (Read)` / `Editor (Read & Write)` và nút `Add` gọi nguyên tử `fsp_client_grant_perm_ex()` (vừa set `level="SHARED"`, `perm_bits`, vừa thêm user trong 1 request!).

---

### AD-M4-05: Hộp thoại Folder Picker Lazy-Load + Conflict Dialog vs Ô Nhập Tay Đường dẫn

* **Ý tưởng ban đầu (Naive):** Khi bấm Copy/Move, hiện 1 ô `GtkEntry` bắt người dùng gõ tay `/home/an_user/BaoCao/sub/ten_moi.pdf` — dễ gõ sai chính tả (`404`) và không biết đích có trùng tên hay không.
* **Quyết định của FSP M4:** Xây dựng **Folder Picker Dialog** (kiểu Google Drive / WinRAR):
  * Cây `GtkTreeView` + `GtkTreeStore` nạp **lazy-load** qua `CMD_LIST` (chỉ tải thư mục con khi bấm mở mũi tên, tuân thủ 100% Zero-Leak!), hiển thị 2 gốc `Home` (mở sẵn) và `Server Root /`.
  * Tích hợp nút **`+ New Folder`** tạo thư mục đích ngay trong cây mà không cần đóng hộp thoại.
  * Khi đích trùng tên (`409 Conflict`), tự bật hộp thoại xác nhận **Keep Both (Auto-rename) / Overwrite / Cancel** (tự ẩn nút `Overwrite` nếu nguồn trùng đích khi Copy!).

---

### AD-M4-06: Song ngữ tập trung `fsp_i18n` (EN mặc định / VI tùy chọn) vs Hardcode Chuỗi Rải rác

* **Quyết định (`NFR-F2`):** Gom 100% nhãn UI, tiêu đề hộp thoại, thông báo lỗi, dòng Command Log và lệnh CLI vào 1 bảng từ điển duy nhất [fsp_i18n.c](../../../src/client_api/fsp_i18n.c), hỗ trợ đổi ngôn ngữ nóng `gui_apply_language()` (cập nhật cả các dòng đang nằm trong `TRANSFER QUEUE` qua `gui_transfer_queue_retranslate()`!).

---

> **Bước tiếp theo:** Mở [03-low-level-design.md](03-low-level-design.md) để đi sâu vào cấu trúc dữ liệu, luồng E2E Happy + Error phía Client, tối ưu low-level C11, SOLID/Patterns/TDD, kết quả 64 bài test đã kiểm chứng, giới hạn phía Client và lộ trình tiến hóa trong tương lai.
