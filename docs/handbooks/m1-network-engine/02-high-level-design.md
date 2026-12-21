# 🏗️ M1 — HIGH-LEVEL DESIGN (HLD): NETWORK ENGINE
## Sơ đồ Kiến trúc, Máy Trạng thái & Tư duy Lựa chọn Kiến trúc từ Thực tiễn
### Phụ trách: Trần Sỹ Nguyên (`20235985`) · Nhánh: `feat/m1-network-engine`

> **Triết lý tài liệu này:** Không học vẹt câu "dự án chọn X". Với **mọi quyết định kiến trúc của M1**, chúng ta đi qua đúng 4 bước tư duy của một kỹ sư hệ thống:
> 1. **Ý tưởng đơn giản nhất (Naive)** mà người mới thường nghĩ ra — và *ví dụ cụ thể xem nó vỡ ở đâu*.
> 2. **Các hệ thống thực tế ngoài thị trường** (FTP/FileZilla, HTTP/2, gRPC, Redis, Nginx, PostgreSQL...) giải quyết bài toán tương tự như thế nào.
> 3. **Quyết định của FSP M1** và lý do nó là điểm cân bằng tối ưu cho phạm vi C11/POSIX của dự án.
> 4. **Đánh đổi (Trade-offs)** ta chủ động chấp nhận.
>
> **Đọc trước:** [01-domain-core-knowledge.md](01-domain-core-knowledge.md) · **Đối chiếu chuẩn:** [SDD.md §2–§4](../../pdf-document/SDD.md).

---

## 1. KIẾN TRÚC THÀNH PHẦN & RANH GIỚI GIAO TIẾP CỦA M1

M1 được thiết kế thành **2 tầng rạch ròi** theo nguyên tắc chia sẻ mã nguồn giữa Server và Client nhưng tách biệt hoàn toàn vai trò nghiệp vụ:

```mermaid
flowchart TB
    subgraph CLIENTS["Phía Client (M4 sử dụng libfsp_common)"]
        M4_API["fsp_client_api & client_net"]
    end

    subgraph LIB_COMMON["Tầng 1: libfsp_common.a (M1 sở hữu — Dùng chung Client & Server)"]
        direction LR
        PROTO["FSPProtocol.h + Config.h\n(42B Header · 88B Chunk · 128KB Cap)"]
        SOCK["fsp_socket.c\n(fsp_listen/connect · send_exact/recv_exact)"]
        CRC["fsp_crc32.c\n(Const 256-entry Table IEEE 802.3)"]
        PKT["fsp_packet.c\n(sendmsg iov[2] · recv_frame · parse_frames)"]
        JSON["fsp_json.c\n(Flat JSON Scanner + Overflow Writer)"]
        PKT --> SOCK
        PKT --> CRC
        PKT --> JSON
    end

    subgraph SRV_ENGINE["Tầng 2: Server Engine trong libfsp_server_core.a (M1 sở hữu)"]
        MAIN["server_main.c\n(SIGPIPE ignore · Storage Lock · SIGINT/SIGTERM)"]
        SRV["fsp_server.c\n(poll 200ms + accept · Cap 64 · 1 thread/client\nSO_RCVTIMEO/SO_SNDTIMEO 30s · Graceful Shutdown)"]
        DISP["fsp_dispatcher.c\n(Static Event Table 32 · Chunk Slot · Cleanup Stack 8)"]
        MAIN --> SRV
        SRV --> DISP
        SRV --> PKT
    end

    subgraph PLUGINS["Các Phân hệ Nghiệp vụ (Tiêm vào M1 lúc khởi động)"]
        M2["M2: Auth, Session & Perm\n(AUTH_*, PERM_*, cleanup)"]
        M3["M3: VFS, Transfer & Search\n(DIR_*, FS_*, FILE_*, FOLDER_*, SEARCH_*, chunk, cleanup)"]
    end

    M4_API --> PKT
    M4_API <==>|"Raw TCP :8088 (Single Connection)"| SRV
    M2 -.->|"dispatcher_register + cleanup"| DISP
    M3 -.->|"dispatcher_register + chunk + cleanup"| DISP
    DISP -->|"gọi handler ngoài lock"| M2 & M3
```

**Điểm mạnh của ranh giới này:**
* `libfsp_common` **không biết** đến khái niệm User, File, hay GTK — nó chỉ biết **đóng/mở Frame 42 byte, kiểm CRC32 và đọc/ghi JSON phẳng**. Nhờ vậy cả Server, CLI và GTK GUI dùng đúng **1 bản cài đặt giao thức duy nhất** (triệt tiêu 100% lỗi lệch định dạng giữa hai đầu dây!).
* `fsp_server` và `fsp_dispatcher` **không gọi trực tiếp** một hàm nghiệp vụ nào của M2/M3 — M2 và M3 tự đăng ký callback tại `server_main.c`.

---

## 2. SƠ ĐỒ MÁY TRẠNG THÁI (STATE MACHINES)

Hiểu rõ máy trạng thái là cách nhanh nhất để nhìn ra mọi điểm chuyển trạng thái hợp lệ và mọi nhánh lỗi Fail-Closed.

### 2.1. Máy trạng thái 1 — Vòng đời Tiến trình Server (`server_main.c` + `fsp_server.c`)

```mermaid
stateDiagram-v2
    [*] --> Boot: "main(argc, argv)"
    Boot --> FailExit: "Port sai / Không tạo được storage/"
    Boot --> AcquiringLock: "SIGPIPE = SIG_IGN"
    AcquiringLock --> FailExit: "fcntl(F_SETLK) EACCES/EAGAIN\n(Split-Brain bị chặn)"
    AcquiringLock --> InitModules: "Giữ khóa storage/.fsp_server.lock"
    InitModules --> FailExit: "Lỗi init DB hoặc register_handlers"
    InitModules --> Listening: "fsp_server_create() + sigaction(SIGINT/SIGTERM)"

    state Listening {
        [*] --> PollAccept
        PollAccept --> PollAccept: "poll() timeout 200ms & stop == 0"
        PollAccept --> CheckCap: "POLLIN -> accept() thành công"
        CheckCap --> RejectClose: "active >= max_clients (64)"
        RejectClose --> PollAccept: "fsp_close(cfd)"
        CheckCap --> SpawnWorker: "active < max_clients"
        SpawnWorker --> PollAccept: "Set SO_RCV/SNDTIMEO 30s\npthread_create + pthread_detach"
    }

    Listening --> Draining: "SIGINT/SIGTERM -> atomic stop = 1\n(thoát poll <= 200ms)"
    Draining --> WaitWorkers: "shutdown(fd, SHUT_RDWR) mọi client dưới s->lock"
    WaitWorkers --> CleanupAll: "pthread_cond_wait(all_gone) tới khi active == 0"
    CleanupAll --> CleanExit: "close(listen_fd) -> destroy session/user/perm DB -> nhả storage lock"
    FailExit --> [*]
    CleanExit --> [*]
```

### 2.2. Máy trạng thái 2 — Vòng đời Một Kết nối Client (`client_thread` trong `fsp_server.c`)

```mermaid
stateDiagram-v2
    [*] --> Connected: "accept() + timeout 30s + thêm vào s->clients"
    Connected --> RecvHeader: "while (!atomic_load(&s->stop))"

    RecvHeader --> Disconnecting: "EOF (0) / EINTR-free Error / SO_RCVTIMEO (30s)"
    RecvHeader --> ValidateHdr: "Nhận đủ 42 byte (recv_exact)"

    ValidateHdr --> Disconnecting: "Sai magic (0xAA) / type (1..7) / thiếu NUL\n/ payload_len > 128KB / len==0 && crc!=0"
    ValidateHdr --> RecvPayload: "Header hợp lệ"

    RecvPayload --> Disconnecting: "malloc lỗi / EOF / SO_RCVTIMEO"
    RecvPayload --> VerifyCRC: "Nhận đủ payload_len byte"

    VerifyCRC --> Disconnecting: "fsp_crc32 != ntohl(hdr.checksum)"
    VerifyCRC --> RouteFrame: "CRC32 khớp 100%"

    state RouteFrame {
        [*] --> CheckType
        CheckType --> SendPong: "type == PING (6)"
        CheckType --> Dispatch: "type == EVENT_REQ (1) hoặc FILE_CHUNK (3)"
        CheckType --> BadType400: "type khác (EVENT_RESP/ACK/PONG...)"
        Dispatch --> Unknown400: "Không có handler -> ERROR_RESP 400 (rc=0)"
        Dispatch --> RunHandler: "Gọi fn(ctx, req) NGOÀI g_lock"
    }

    RouteFrame --> RecvHeader: "rc == 0 & fsp_frame_free(&req)"
    RouteFrame --> Disconnecting: "rc != 0 (lỗi send / SO_SNDTIMEO / handler yêu cầu đóng)"

    Disconnecting --> RunCleanups: "dispatcher_run_cleanups(ctx) (thứ tự LIFO)"
    RunCleanups --> CloseUnderLock: "lock(s->lock) -> unlink_node -> fsp_close(fd) -> active--"
    CloseUnderLock --> [*]: "nếu active==0: broadcast(all_gone) -> unlock -> free(node)"
```

### 2.3. Máy trạng thái 3 — Bộ tách Frame Không Trạng thái I/O (`fsp_parse_frames` — Sans-IO)

```mermaid
stateDiagram-v2
    [*] --> CheckHeaderBytes
    CheckHeaderBytes --> WaitMoreData: "remaining < 42B (trả số frame đã tách)"
    CheckHeaderBytes --> ValidateHeader: "remaining >= 42B (memcpy hdr)"
    ValidateHeader --> MalformedRollback: "Header sai"
    ValidateHeader --> CheckPayloadBytes: "Header hợp lệ (plen <= 128KB)"
    CheckPayloadBytes --> WaitMoreData: "remaining - 42 < plen (chờ thêm byte)"
    CheckPayloadBytes --> CheckCRC: "Đủ 42 + plen byte"
    CheckCRC --> MalformedRollback: "CRC32 lệch"
    CheckCRC --> EmitFrame: "CRC32 khớp -> tăng count & offset"
    EmitFrame --> CheckHeaderBytes: "count < max_out"
    EmitFrame --> Done: "count == max_out (trả count, consumed=off)"
    MalformedRollback --> [*]: "Giải phóng toàn bộ frame đã tách, consumed=0, return -1"
    WaitMoreData --> [*]
    Done --> [*]
```

---

## 3. SƠ ĐỒ TUẦN TỰ CÁC LUỒNG KIẾN TRÚC TRỌNG TÂM

### 3.1. Luồng Khởi động, Chống Split-Brain & Active-Standby Failover (`ADR-0001`, `ADR-0002`)

```mermaid
sequenceDiagram
    participant P as Primary Server (:8088)
    participant OS as Linux Kernel (fcntl Lock)
    participant Dup as Duplicate Server (:8089 - Bật nhầm)
    participant Stb as Cold-Standby (:8089 - Lên thay)

    P->>OS: open("storage/.fsp_server.lock") + fcntl(F_SETLK, F_WRLCK)
    OS-->>P: OK (fd hợp lệ — Primary giữ khóa)

    Dup->>OS: fcntl(F_SETLK, F_WRLCK) trên cùng file
    OS-->>Dup: -1 (errno = EACCES / EAGAIN)
    Dup->>Dup: In cảnh báo split-brain & thoát mã 1 (Không đụng users.json!)

    Note over P,OS: Primary dừng (Ctrl+C hoặc thậm chí SIGKILL!)
    P->>OS: Tiến trình thoát → OS tự động nhả khóa F_WRLCK tức thì

    Stb->>OS: fcntl(F_SETLK, F_WRLCK)
    OS-->>Stb: OK — Nạp users.json & permissions.json nguyên vẹn (RPO = 0)
```

### 3.2. Luồng Request/Response, Heartbeat `PING`/`PONG` & Graceful Shutdown

```mermaid
sequenceDiagram
    participant C as Client (M4)
    participant Main as Main Thread (fsp_server_run)
    participant W as Worker (client_thread)
    participant D as Dispatcher (g_lock)
    participant H as Handler (M2/M3)

    C->>Main: TCP Connect (:8088)
    Main->>Main: poll() trả POLLIN -> accept() -> kiểm active < 64
    Main->>Main: Đặt SO_RCVTIMEO=30s, SO_SNDTIMEO=30s
    Main->>W: pthread_create(client_thread) + pthread_detach

    Note over C,W: Khi rỗi mỗi 10s (NFR-D4 giữ phiên sống < 30s timeout)
    C->>W: Frame [type=PING, len=0, crc=0]
    W-->>C: Frame [type=PONG, len=0, crc=0]

    Note over C,H: Lệnh nghiệp vụ chuẩn (ví dụ DIR_LIST)
    C->>W: Frame [type=EVENT_REQ, event="DIR_LIST", payload JSON]
    W->>W: fsp_recv_frame(): đọc 42B -> kiểm magic/len -> đọc payload -> kiểm CRC32
    W->>D: dispatcher_handle(ctx, req)
    D->>D: lock(g_lock) -> tìm fn -> unlock(g_lock)
    D->>H: gọi fn(ctx, req) NGOÀI lock
    H-->>C: fsp_send_response() -> sendmsg(iov[2]: hdr + JSON/TSV)

    Note over Main,W: Admin bấm Ctrl+C (SIGINT)
    Main->>Main: on_stop_signal -> atomic_store(stop, 1)
    Main->>Main: poll() thoát <= 200ms -> fsp_server_destroy()
    Main->>W: shutdown(ctx->fd, SHUT_RDWR) dưới s->lock
    W->>W: recv_exact() trả -1 -> dispatcher_run_cleanups() (LIFO)
    W->>Main: lock(s->lock) -> unlink & close(fd) -> active-- -> broadcast(all_gone)
    Main->>Main: Giải phóng server, DB, nhả storage lock -> Exit 0
```

---

## 4. BẢY QUYẾT ĐỊNH KIẾN TRÚC CỐT LÕI (TƯ DUY TỪ ĐƠN GIẢN ĐẾN THỰC TẾ)

Đây là phần quan trọng nhất để bạn **hiểu sâu thực sự** và tự tin phản biện trước giảng viên.

---

### AD-M1-01: Một kết nối TCP duy nhất vs Hai kết nối như FTP cổ điển

* **Ý tưởng ban đầu (Naive — bắt chước FTP RFC 959):** Mở 1 kết nối Control (gửi lệnh chữ `LIST`, `RETR`) và mỗi khi tải file thì mở thêm 1 kết nối Data riêng biệt.
* **Vấn đề thực tế của FTP:**
  * Chế độ *Active FTP* bắt server phải kết nối ngược về máy client → bị **NAT / Firewall** chặn chết ngay lập tức.
  * Chế độ *Passive FTP* bắt server mở cả một dải cổng ephemeral (ví dụ `50000–51000`) và phải đồng bộ xác thực cho kênh Data để tránh bị đánh cắp phiên truyền.
* **Hệ thống thực tế hiện đại làm gì?** **SFTP (SSH)**, **HTTP/2**, và **gRPC** đều đi theo hướng **một kết nối TCP duy nhất** mang các frame có đánh nhãn kiểu (`type`) — chỉ cần mở duy nhất 1 cổng trên Firewall!
* **Quyết định của FSP M1:** Dùng **1 kết nối TCP duy nhất (`:8088`)** cho cả `EVENT_REQ`/`EVENT_RESP`, `PING`/`PONG` và `FILE_CHUNK`.
* **Đánh đổi (Trade-off) chấp nhận rõ ràng:** Vì 1 kết nối xử lý tuần tự, khi một client đang truyền file lớn, lệnh `DIR_LIST` tiếp theo của *chính client đó* phải chờ truyền xong (**Head-of-Line Blocking**). *(Nhưng GUI GTK vẫn không bị đơ nhờ luồng mạng tách riêng, và các client khác vẫn chạy song song bình thường.)*

---

### AD-M1-02: Frame Nhị phân 42-byte (Length-Prefixed + CRC32) vs Văn bản `\r\n`

* **Ý tưởng ban đầu (Naive):** Gửi dòng văn bản kết thúc bằng `\n` như `LOGIN an 123456\n`, bên nhận đọc cho đến khi gặp `\n`.
* **Tại sao nó gãy khi mở rộng?**
  1. Tên file có khoảng trắng, dấu tiếng Việt hoặc ký tự đặc biệt sẽ làm vỡ phép tách chuỗi.
  2. Khi truyền **dữ liệu nhị phân** (file `.zip`, `.pdf`, `.jpg`), trong nội dung file chứa đầy byte `\n` (`0x0A`) → bên nhận sẽ cắt nhầm gói tin giữa chừng!
  3. Không biết trước kích thước bản tin nên phải quét từng byte và liên tục `realloc()` buffer → dễ bị DoS bộ nhớ.
* **Hệ thống thực tế làm gì?**
  * *Redis (RESP)* và *FTP* dùng text/delimiter cho lệnh đơn giản, nhưng phải chuyển sang độ dài tiền tố (`$length\r\n<binary>`) cho bulk strings.
  * *HTTP/2* (9-byte frame header), *MySQL Wire Protocol*, *Apache Kafka*, *SFTP* đều dùng **Fixed Binary Header có trường Length ở đầu**.
* **Quyết định của FSP M1:** `FSPHeader` cố định **42 byte**:
  * `magic = 0xAA` (1B): phát hiện tức thì nếu 2 đầu dây bị mất đồng bộ byte (*desync*) hoặc bị client lạ (như trình duyệt gửi `GET / HTTP/1.1`) kết nối nhầm vào cổng `8088`!
  * `type` (1B): phân loại nhanh ngay ở tầng M1 (`PING`, `EVENT_REQ`, `FILE_CHUNK`...) mà không cần parse payload.
  * `payload_len` (4B BE): kiểm tra `<= 128 KB` **trước** khi cấp phát `malloc` (`NFR-B2`).
  * `event[32]`: định tuyến nhanh trong `fsp_dispatcher` mà không cần giải mã JSON trước.
  * `checksum` (4B BE): CRC32 IEEE 802.3 phát hiện hỏng byte ngay tại cửa ngõ.

---

### AD-M1-03: Payload Lai "Dòng 1 JSON phẳng + Dòng sau TSV" vs Full JSON Library

* **Ý tưởng ban đầu (Naive):**
  * *Cực đoan A:* Nhúng thư viện JSON đầy đủ (cJSON/jansson) để bọc mọi danh sách file thành mảng JSON lồng nhau `{"files":[{"name":"...","size":...}, ...]}`. → Tăng độ phức tạp bộ nhớ (hàng trăm nút `malloc`/node dễ leak trong C11), nặng payload.
  * *Cực đoan B:* Dùng `struct` nhị phân cho từng lệnh (20 lệnh = 20 `struct` packed khác nhau). → Rất dễ lệch phiên bản giữa 4 thành viên, khó debug khi nhìn log.
* **Hệ thống thực tế làm gì?** **HTTP/1.1** dùng phần đầu dạng text key-value dễ đọc + phần thân (body) định dạng riêng; **Git Pack / Redis** kết hợp header gọn với bulk stream; **NDJSON / JSON-Lines** phổ biến trong logging & streaming vì đọc được từng dòng.
* **Quyết định của FSP M1 ([SDD §3.3](../../pdf-document/SDD.md#33-quy-ước-payload)):**
  * Dòng 1 luôn là **1 object JSON phẳng** (`{"status":200,"count":2}`) — dễ đọc, dễ mở rộng thêm trường tùy chọn (`conflict`, `recursive`, `ext`) mà không phá vỡ tương thích.
  * Dữ liệu danh sách (`DIR_LIST`, `SEARCH_QUERY`, `PERM_GET`, `FOLDER_*`) đặt sau `\n` dạng **TSV** (`name\ttype\tsize...`) — cực nhẹ và tách nhanh từng dòng.
  * Tự viết `fsp_json.c` thuần C11 không phụ thuộc thư viện ngoài, **0 cấp phát heap khi parse**, và chặn cứng `\u0000` + ký tự điều khiển (`NFR-E4`).

---

### AD-M1-04: Mô hình Đồng thời `1 Thread / Client` (Cap 64) vs Event Loop (`epoll`) vs Thread Pool

Hãy tiến hóa tư duy qua 4 bậc thang kiến trúc Server phổ biến nhất lịch sử lập trình mạng:

| Bậc | Mô hình | Cách hoạt động | Hệ thống thực tế | Điểm mạnh / Điểm gãy với FSP |
| :-: | :--- | :--- | :--- | :--- |
| **1** | **Iterative (Đơn luồng tuần tự)** | `accept()` → xử lý xong client 1 mới `accept()` client 2 | Toy echo server | ❌ Gãy ngay: client 1 upload 500 MB là 4 client khác đứng hình hoàn toàn (vi phạm `NFR-C1`). |
| **2** | **`1 Thread / Client` có trần (`FSP_MAX_CLIENTS = 64`)** | Luồng chính `poll+accept`, mỗi client 1 `pthread` riêng | Apache MPM Worker cũ, PostgreSQL (1 process/conn), **FSP M1** | ✅ **Chọn cho FSP:** Code tuyến tính cực dễ hiểu/giải thích (`recv_exact` → handler → `send`), không phải viết state machine bất đồng bộ cho upload 64 KB + disk I/O; phục vụ dư sức 5–64 client LAN, sạch TSan (`NFR-C3`). |
| **3** | **Bounded Thread Pool + Queue** | Tạo sẵn N worker thread lấy socket từ hàng đợi | Tomcat, Java Jetty | ⚠️ Nếu có 10 client chỉ giữ kết nối rỗi (persistent TCP + heartbeat), pool 8 thread sẽ bị **đói (starvation)** — client thứ 9 không đăng nhập được! Muốn tránh starvation lại phải kết hợp với `epoll`. |
| **4** | **Event Loop Non-Blocking (`epoll`/`kqueue`) + Worker Pool** | 1 luồng `epoll_wait` quản lý hàng nghìn fd non-blocking; disk I/O đẩy sang thread pool | **Nginx**, **Redis**, **Node.js (libuv)** | 🔮 **Lộ trình tương lai (C10K):** Tốn nhiều công sức quản lý per-fd read/write state buffers & partial writes, vượt phạm vi đồ án 2 tuần (`NFR-C4` đã loại ở Tier 3). |

> **Tại sao thêm trần `FSP_MAX_CLIENTS = 64`?** Không có trần, một đợt bão kết nối (Connection Flood) có thể khiến OS tạo hàng nghìn thread → cạn bộ nhớ stack hoặc hết file descriptor (`EMFILE`). Với trần 64 + double-check dưới `s->lock`, server bảo toàn sức khỏe cho 64 client đang sống và từ chối êm kết nối thứ 65 (được test ở `test_max_clients_cap`).

---

### AD-M1-05: Event Dispatcher (Inversion of Control) vs `if/else` Khổng lồ trong Server

* **Ý tưởng ban đầu (Naive):** Trong `client_thread()`, viết một chuỗi dài `if (strcmp(event, "AUTH_LOGIN") == 0) ... else if (strcmp(event, "DIR_LIST") == 0) ...` rồi `#include` toàn bộ header của M2 và M3 vào `fsp_server.c`.
* **Tại sao nó gãy trong làm việc nhóm 4 người?**
  * M1 không thể biên dịch và test độc lập khi M2/M3 chưa viết xong code!
  * Mỗi lần M2 hay M3 thêm sự kiện mới (như khi Wave 3 thêm `FS_COPY`, `FS_MOVE`), cả nhóm lại xung đột merge (`git merge conflict`) vào đúng file `fsp_server.c`.
* **Hệ thống thực tế làm gì?** Express.js / Go `http.ServeMux` / Nginx modules đều dùng **Router / Handler Registry** (bảng ánh xạ tên route → hàm xử lý).
* **Quyết định của FSP M1:** [fsp_dispatcher.c](../../../src/server/fsp_dispatcher.c) cung cấp 3 điểm mở rộng duy nhất:
  1. `dispatcher_register(event, fn)` — đăng ký lệnh `EVENT_REQ` (tối đa 32, cấm ghi đè trùng tên).
  2. `dispatcher_register_chunk(fn)` — đăng ký 1 handler duy nhất cho luồng nhị phân `FILE_CHUNK`.
  3. `dispatcher_register_cleanup(fn)` — đăng ký stack hàm dọn dẹp khi đứt kết nối (chạy theo thứ tự ngược **LIFO**: M3 hủy `.part` trước khi M2 hủy session!).
  * **Lợi ích kiểm thử:** `tests/test_network_core.c` có thể chạy server TCP thật với các handler nhẹ (`ECHO`, `WHOAMI`, `BYE`, `FLOOD`) để kiểm chứng 100% lõi M1 mà không hề dính tới logic M2/M3!

---

### AD-M1-06: Timeout 2 Chiều (`SO_RCVTIMEO` + `SO_SNDTIMEO`) + `poll(200ms)` Graceful Shutdown

* **Ý tưởng ban đầu (Naive):**
  * Gọi `accept()` chặn vô hạn; khi `Ctrl+C` thì để OS giết thẳng tiến trình (rò rỉ file `.part` dở dang, có thể cắt ngang lúc M2 đang xử lý).
  * Không đặt timeout cho socket client.
* **Hai lỗi chết người ngoài đời thực (Slowloris & Slow-Reader):**
  1. **Kết nối ma (Half-open / Idle connection):** Client bị rút dây mạng hoặc ngủ quên không gửi gì → `client_thread` ngủ mãi trong `recv()`, chiếm vĩnh viễn 1 trong 64 slot!
  2. **Client đọc chậm (Slow-Reader):** Client gọi `FILE_DOWNLOAD_REQ` file 500 MB rồi cố tình **không gọi `recv()`** → TCP Send Buffer phía server đầy cứng → `client_thread` bị treo vô thời hạn trong `sendmsg()`!
* **Quyết định của FSP M1 (`NFR-D3`, `NFR-D3b`):**
  * Đặt cả **`SO_RCVTIMEO = 30s`** lẫn **`SO_SNDTIMEO = 30s`** ngay khi `accept()` (kết hợp Heartbeat `PING`/`PONG` 10s từ client `client_net.c` để phiên hoạt động hợp lệ không bao giờ bị ngắt nhầm!).
  * Dùng `poll(listen_fd, 200ms)` + `atomic_int stop` + `shutdown(fd, SHUT_RDWR)` + `pthread_cond_wait(all_gone)` để dừng server êm ái trong `< 2s`, mọi cleanup hook chạy đầy đủ, 0 leak dưới ASan/TSan.

---

### AD-M1-07: Khóa Độc quyền POSIX `fcntl(F_SETLK)` vs PID File vs `flock()` (`ADR-0002`)

* **Bối cảnh:** Khi hỗ trợ Active-Standby Failover (`ADR-0001`), cả server Primary (`:8088`) và Standby (`:8089`) đều dùng chung thư mục `./storage/`. Nếu người vận hành lỡ chạy cả 2 cùng lúc, dữ liệu `users.json` và `permissions.json` sẽ bị ghi đè chéo (**Split-Brain**).
* **So sánh 3 cách giải quyết trong các hệ thống thật:**
  * *Cách 1 — Tạo tệp `server.pid` (Naive):* Nếu server bị `kill -9` hay mất điện, tệp `.pid` vẫn nằm trơ ra trên đĩa → server Standby khởi động lên thấy tệp cũ tưởng Primary còn sống nên từ chối chạy (**Stale Lock**!).
  * *Cách 2 — `flock()` của BSD:* Tốt nhưng không thuộc chuẩn POSIX C11 nghiêm ngặt (`-std=c11 -D_POSIX_C_SOURCE=200809L -Wpedantic` không đảm bảo có `flock`).
  * *Cách 3 — POSIX `fcntl(fd, F_SETLK, F_WRLCK)` (dùng trong SQLite, PostgreSQL lock guards & **FSP M1**):*
    * Chuẩn POSIX 100%, biên dịch sạch `-Wpedantic`.
    * Không chặn (`F_SETLK` trả `EACCES`/`EAGAIN` ngay lập tức để tiến trình thứ 2 báo lỗi rõ ràng và thoát).
    * **Tự giải phóng bởi OS Kernel** ngay khi tiến trình giữ khóa kết thúc (kể cả `SIGKILL`) → Cold-Standby lên thay tức thì, đạt `RTO ≤ 5s`!

---

> **Bước tiếp theo:** Mở [03-low-level-design.md](03-low-level-design.md) để đi sâu vào từng cấu trúc dữ liệu, truy vết trọn vẹn 1 luồng E2E (Happy Path + mọi nhánh Error/Exception), phân tích Design Patterns / SOLID / TDD / tối ưu Low-Level, xem kết quả đã kiểm chứng và lộ trình tiến hóa từ LLD lên HLD trong tương lai.
