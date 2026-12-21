# 🧠 M1 — DOMAIN CORE KNOWLEDGE: NETWORK ENGINE
## Lộ trình Làm chủ Kiến thức Nền tảng Từng Tầng (Low → High)
### Phụ trách: Trần Sỹ Nguyên (`20235985`) · Nhánh: `feat/m1-network-engine`

> **Mục tiêu tài liệu:** Trang bị cho thành viên M1 (và bất kỳ ai cần đọc/chỉnh sửa tầng mạng FSP) nền tảng kiến thức **đúng bản chất từ thấp lên cao** — bắt đầu từ từng byte trên dây cáp cho đến máy chủ TCP đa luồng có kiểm soát tài nguyên. Sau khi học xong tài liệu này, bạn không chỉ **tự viết lại được** mà còn **giải thích rành mạch mọi dòng code** và **cấu hình/mở rộng được M1** khi được yêu cầu.
>
> **Đọc trước tài liệu này:** [SRS.md](../../pdf-document/SRS.md) (v3.4) và [Onboarding & Setup Guide](../common/onboarding-setup-guide.md).

---

## 1. BỨC TRANH VAI TRÒ CỦA M1 TRONG HỆ THỐNG FSP

Nếu coi hệ thống FSP là một tòa nhà 4 tầng, **M1 (Network Engine)** chính là **phần móng và hệ thống đường ống vận chuyển**:

* **M1 phục vụ ai?**
  * **M2 (Auth & Permissions)** và **M3 (VFS, Transfer & Search)** không bao giờ chạm trực tiếp vào `socket()`, `recv()`, `send()` hay `pthread_create()`. Họ chỉ đăng ký hàm xử lý (`dispatcher_register`) và đọc/ghi JSON qua API của M1 (`fsp_json_*`, `fsp_send_response`, `fsp_send_error`).
  * **M4 (Client SDK, CLI & GUI)** dùng trực tiếp `libfsp_common.a` của M1 (`fsp_connect`, `fsp_send_frame`, `fsp_recv_frame`, `fsp_crc32`, `fsp_json_*`) để giao tiếp với server.
* **Bản đồ tệp tin thuộc sở hữu của M1 trên `HEAD`:**

| Tầng trong M1 | Header (Hợp đồng) | Triển khai C11 | Bộ Test Kiểm chứng |
| :--- | :--- | :--- | :--- |
| **Hợp đồng & Cấu hình** | [FSPProtocol.h](../../../include/common/FSPProtocol.h), [Config.h](../../../include/common/Config.h) | *(Compile-time constants & `_Static_assert`)* | [test_protocol.c](../../../tests/test_protocol.c) |
| **Tầng Raw Socket** | [fsp_socket.h](../../../include/common/fsp_socket.h) | [fsp_socket.c](../../../src/common/fsp_socket.c) | [test_network_core.c](../../../tests/test_network_core.c) |
| **Tầng CRC32** | [fsp_crc32.h](../../../include/common/fsp_crc32.h) | [fsp_crc32.c](../../../src/common/fsp_crc32.c) | [test_protocol.c](../../../tests/test_protocol.c) |
| **Tầng Framing 42B** | [fsp_packet.h](../../../include/common/fsp_packet.h) | [fsp_packet.c](../../../src/common/fsp_packet.c) | [test_packet.c](../../../tests/test_packet.c) |
| **Tầng Payload JSON** | [fsp_json.h](../../../include/common/fsp_json.h) | [fsp_json.c](../../../src/common/fsp_json.c) | [test_json.c](../../../tests/test_json.c) |
| **Tầng Điều phối & Server** | [fsp_dispatcher.h](../../../include/server/fsp_dispatcher.h), [fsp_server.h](../../../include/server/fsp_server.h) | [fsp_dispatcher.c](../../../src/server/fsp_dispatcher.c), [fsp_server.c](../../../src/server/fsp_server.c), [server_main.c](../../../src/server/server_main.c) | [test_network_core.c](../../../tests/test_network_core.c) |

* **Các NFR sống còn mà M1 chịu trách nhiệm trực tiếp:**
  * `NFR-A4` (Probe 1 — Tách/ghép chính xác frame 42B khi dính gói hoặc phân mảnh TCP).
  * `NFR-B2` (Chặn `payload_len > 128 KB` trước khi `malloc` chống tấn công OOM).
  * `NFR-C1`, `NFR-C2d`, `NFR-C3` (Phục vụ đồng thời ≥ 5 client, trần `FSP_MAX_CLIENTS = 64`, 0 data race dưới TSan).
  * `NFR-D1`, `NFR-D2`, `NFR-D3`, `NFR-D3b`, `NFR-D4` (Cô lập lỗi fail-closed, `SIGPIPE` ignore + `SO_REUSEADDR`, `SO_RCVTIMEO` + `SO_SNDTIMEO` 30s, `PING`/`PONG`, khóa split-brain `storage/.fsp_server.lock`).
  * `NFR-E4` (Chặn `\u0000` và ký tự điều khiển thô `< 0x20` trong `fsp_json.c`).
  * `NFR-G1`, `NFR-G2`, `NFR-G3` (0 leak/UB dưới ASan+UBSan, `-std=c11 -Wall -Wextra -Wpedantic`, thuần POSIX socket + `pthread`).

---

## 2. LỘ TRÌNH LÀM CHỦ KIẾN THỨC THEO 6 TẦNG (LOW → HIGH)

Đừng nhảy ngay vào đọc `fsp_server.c`. Hãy đi đúng từ **Tầng 1 (Byte)** lên **Tầng 6 (Config & Vận hành)** — mỗi tầng mở khóa trực tiếp tầng phía trên nó:

```mermaid
flowchart BT
    L1["Tầng 1: Byte, Endianness & Struct Packing<br/>(FSPProtocol.h)"] --> L2["Tầng 2: TCP Byte Stream & POSIX Socket API<br/>(fsp_socket.c)"]
    L2 --> L3["Tầng 3: Framing 42B, Scatter-Gather & CRC32<br/>(fsp_packet.c, fsp_crc32.c)"]
    L3 --> L4["Tầng 4: Payload Lai Flat JSON + TSV & C-String Safety<br/>(fsp_json.c)"]
    L4 --> L5["Tầng 5: Concurrency pthread, Atomics, Signals & OS Lock<br/>(fsp_dispatcher.c, fsp_server.c, server_main.c)"]
    L5 --> L6["Tầng 6: Đọc hiểu Nhanh & Config Code M1 Thực tế<br/>(Cookbook & Defense Q&A)"]
```

---

### TẦNG 1 — BYTE, ENDIANNESS & STRUCT PACKING TRONG C11

#### 1.1. Tại sao không thể gửi thẳng 1 `struct` C qua mạng?
Giả sử bạn khai báo một `struct` bình thường:
```c
struct NaiveHeader {
    uint8_t  magic;        // 1 byte
    uint8_t  type;         // 1 byte
    uint32_t payload_len;  // 4 bytes
};
```
Hai thảm họa sẽ xảy ra ngay lập tức nếu đem gửi trực tiếp qua `send()`:
1. **Struct Padding (Căn lề bộ nhớ của CPU):** Để CPU đọc `uint32_t` ở địa chỉ chia hết cho 4 cho nhanh, trình biên dịch sẽ **tự chèn 2 byte rác vô hình** giữa `type` và `payload_len` → `sizeof(struct NaiveHeader)` thành **8 byte** thay vì 6 byte! Giữa 2 máy/compiler khác nhau, offset các trường sẽ lệch nhau.
2. **Endianness (Thứ tự byte):** Số `uint32_t len = 0x00000102` (= 258):
   * Trên CPU x86-64 / ARM phổ biến (**Little-Endian**): 4 byte trong RAM nằm theo thứ tự `02 01 00 00`.
   * Chuẩn mạng (**Network Byte Order = Big-Endian**): byte trọng số cao đứng trước `00 00 01 02`. Nếu máy gửi là Little-Endian và máy nhận đọc theo Big-Endian, độ dài 258 sẽ biến thành `33,619,968`!

#### 1.2. Cách FSP M1 giải quyết triệt để
Mở [include/common/FSPProtocol.h](../../../include/common/FSPProtocol.h):
* **Cấm chèn byte đệm:** Dùng `#pragma pack(push, 1)` ... `#pragma pack(pop)` bao quanh `FSPHeader` (42 byte) và `FileChunkHeader` (88 byte).
* **Khóa chặt kích thước ngay lúc biên dịch:**
  ```c
  _Static_assert(sizeof(FSPHeader) == 42, "FSPHeader must be exactly 42 bytes");
  _Static_assert(sizeof(FileChunkHeader) == 88, "FileChunkHeader must be exactly 88 bytes");
  ```
  Nếu ai đó lỡ thêm 1 trường hay xóa `#pragma pack`, trình biên dịch **báo lỗi ngay lập tức** trước cả khi chạy test.
* **Chuẩn hóa Byte Order:** Mọi số nguyên nhiều byte (`payload_len`, `checksum`) chuyển bằng `htonl()` (*Host to Network Long*) trước khi gửi và `ntohl()` (*Network to Host Long*) sau khi nhận (xem `build_header` và `fsp_validate_header` trong [fsp_packet.c](../../../src/common/fsp_packet.c)).
* **Tránh Undefined Behavior (UB) khi đọc từ buffer tùy ý:** Trong `fsp_parse_frames()`, khi đọc `FSPHeader` tại một offset bất kỳ `buf + off` (có thể không chia hết cho 4), M1 dùng **`memcpy(&hdr, buf + off, FSP_HEADER_SIZE)`** thay vì ép kiểu `(FSPHeader *)(buf + off)` — tuân thủ nghiêm ngặt C11 (tránh lỗi UBSan *misaligned pointer access*!).

---

### TẦNG 2 — BẢN CHẤT TCP BYTE STREAM & POSIX SOCKET LIFECYCLE

#### 2.1. Hiểu đúng TCP: "Ống nước dẫn byte", KHÔNG phải "Hộp thư gửi từng phong bì"
Đây là lỗi tư duy số 1 của người mới học lập trình mạng:
* **UDP** giống gửi thư bưu điện: gửi 1 gói 100 byte → nhận đúng 1 gói 100 byte (hoặc mất luôn).
* **TCP** giống một **ống nước dẫn dòng byte liên tục** đi qua 2 bộ đệm trong Kernel OS (*Send Buffer* phía gửi và *Receive Buffer* phía nhận). TCP chỉ đảm bảo 2 điều: **đủ byte** và **đúng thứ tự**. TCP **không hề biết** ranh giới thông điệp của ứng dụng bạn nằm ở đâu!

```text
Phía gửi gọi 2 lần send():         [Frame 1: 60B]  +  [Frame 2: 50B]
                                           │
                                           ▼ (Kernel TCP gom/chia tùy MTU & Nagle)
Phía nhận gọi recv() có thể gặp:
  • Trường hợp A (Dính gói - Sticky):   Lần 1 nhận 110B (cả Frame 1 + Frame 2 dính nhau!)
  • Trường hợp B (Phân mảnh - Split):   Lần 1 nhận 17B (chưa đủ cả Header 42B!),
                                        Lần 2 nhận 43B, Lần 3 nhận 50B...
```

> **Hệ quả cốt tử (NT1):** Không bao giờ viết `recv(fd, &hdr, 42, 0)` rồi giả định nó đọc đủ 42 byte! Phải bọc vòng lặp `recv_exact()` và `send_exact()` ([src/common/fsp_socket.c](../../../src/common/fsp_socket.c)).

#### 2.2. Bốn sắc thái bắt buộc phải hiểu trong `fsp_socket.c`
1. **Vòng đời Socket chuẩn POSIX:**
   * *Server (`fsp_listen`):* `socket(AF_INET, SOCK_STREAM, 0)` → `setsockopt(SO_REUSEADDR)` → `bind(0.0.0.0:port)` → `listen(fd, backlog)` → vòng lặp `accept()`.
   * *Client (`fsp_connect`):* `getaddrinfo(host, port_str, ...)` (hỗ trợ cả IP `"127.0.0.1"` lẫn hostname `"localhost"`) → thử từng `addrinfo` → `socket()` → `connect()` → `freeaddrinfo()`.
2. **Tại sao phải có `SO_REUSEADDR` (`NFR-D2`)?**
   Khi server tắt mà vẫn có kết nối vừa đóng, TCP giữ cổng ở trạng thái `TIME_WAIT` (~60 giây trên Linux) để hứng các gói tin đi lạc cũ. Nếu không bật `SO_REUSEADDR`, khởi động lại server ngay trên cổng `8088` sẽ bị lỗi `EADDRINUSE` (`Address already in use`).
3. **Tại sao phải xử lý `EINTR` và phân biệt `recv == 0` với `recv < 0`?**
   * `n > 0`: Đã đọc/ghi được `n` byte (có thể `< len`), cộng dồn và lặp tiếp.
   * `n < 0 && errno == EINTR`: Lời gọi hệ thống bị ngắt giữa chừng bởi 1 tín hiệu OS (ví dụ tín hiệu không giết tiến trình) — **không phải lỗi mạng**, phải `continue` thử lại.
   * `n == 0` (với `recv`): Đối phương đã đóng kết nối gọn gàng (nhận cờ `FIN`). Trả `-1` để đóng phía mình (**Fail-Closed**).
   * `n < 0` (errno khác như `ECONNRESET`, `EPIPE`, `EAGAIN`/`EWOULDBLOCK` do timeout): Lỗi thật hoặc hết giờ → trả `-1` ngay, **tuyệt đối không nuốt lỗi**.
4. **Cạm bẫy `SIGPIPE` giết chết cả Server (`NFR-D2`):**
   Trên Linux/POSIX, nếu client vừa đóng kết nối đột ngột mà server vẫn gọi `send()` vào socket đó, Kernel sẽ gửi tín hiệu **`SIGPIPE`** — hành động mặc định của `SIGPIPE` là **chấm dứt ngay toàn bộ tiến trình server**!
   * M1 phòng thủ 2 lớp: (1) `signal(SIGPIPE, SIG_IGN)` trong `server_main.c`, VÀ (2) truyền cờ `MSG_NOSIGNAL` vào mọi `send()`/`sendmsg()` trong `fsp_socket.c` và `fsp_packet.c` (để ngay cả thư viện `libfsp_common` khi dùng ở client/test mà quên `SIG_IGN` cũng không bị chết tiến trình!).

---

### TẦNG 3 — FRAMING 42-BYTE, SCATTER-GATHER I/O & CRC32

#### 3.1. Làm sao tách bản tin ra khỏi "ống nước" TCP?
Các giao thức thực tế trên thế giới dùng 2 cách phổ biến:
* **Cách 1 — Ký tự phân tách (Delimiter-based):** Như FTP (`\r\n`), HTTP/1.1 (`\r\n\r\n`). Dễ đọc bằng mắt nhưng **khó gửi dữ liệu nhị phân** (file ảnh/zip cũng có byte `\r\n` bên trong, phải escape hoặc chuyển kênh).
* **Cách 2 — Tiền tố độ dài (Length-Prefixed Binary Framing):** Như HTTP/2, gRPC, Apache Kafka, và **FSP**. Đầu mỗi bản tin có header cố định chứa `payload_len`. Bên nhận luôn biết chính xác phải đọc đúng `42` byte header rồi đọc đúng `payload_len` byte payload — truyền JSON hay truyền file nhị phân 64 KB đều dùng **chung đúng 1 bộ đọc frame**!

#### 3.2. Sức mạnh của `sendmsg()` + `struct iovec[2]` (Scatter-Gather I/O)
Trong [fsp_packet.c](../../../src/common/fsp_packet.c), hàm `fsp_send_frame()` không gọi `send_exact(hdr)` rồi mới gọi `send_exact(payload)`. Thay vào đó nó dùng `send_two()` gọi **`sendmsg()` với 2 `iovec`** (gồm `&hdr` 42B và `payload` N byte):
* **Vì sao?** Nếu gọi 2 lần `send()` riêng biệt, trên TCP bật thuật toán **Nagle** + phía nhận bật **Delayed ACK**, gói header 42B đi trước rồi gói payload có thể bị giữ lại chờ ACK từ phía nhận — gây **độ trễ ~40 ms trên MỖI frame** (cực chậm khi gửi hàng nghìn chunk!).
* Với `sendmsg(iov[2])`, Kernel gom 2 vùng nhớ rời rạc vào chung 1 lần ghi socket **không cần `malloc` hay `memcpy`** để ghép mảng trung gian!

#### 3.3. Bản chất CRC-32 IEEE 802.3 (`fsp_crc32.c`)
* **CRC-32 là gì?** Coi toàn bộ dãy bit dữ liệu như một đa thức nhị phân rất dài rồi lấy **số dư** khi chia (modulo-2, phép XOR) cho đa thức chuẩn IEEE 802.3 (dạng đảo bit: `0xEDB88320`, dùng chung trong Ethernet, ZIP, PNG, gzip).
* **Kiểm chứng chuẩn quốc tế:** `fsp_crc32("123456789", 9)` luôn phải ra đúng `0xCBF43926` (được assert trong [test_protocol.c](../../../tests/test_protocol.c)).
* **Tại sao dùng bảng tra hằng 256 phần tử (`static const uint32_t FSP_CRC32_TABLE[256]`)?**
  * Thay vì dịch từng 1 bit (8 phép lặp/byte), tra bảng xử lý **1 byte mỗi bước** (nhanh gấp ~8 lần).
  * Vì là mảng `static const` tính sẵn ở compile-time (nằm trong vùng nhớ chỉ đọc `.rodata`), **nhiều `client_thread` gọi `fsp_crc32()` cùng lúc hoàn toàn không cần mutex và không thể có data race (`NFR-C3`)**.
* **Cảnh giác hiểu lầm kinh điển khi bảo vệ:** *CRC-32 có chống kẻ tấn công cố tình sửa gói tin không?* **KHÔNG!** Kẻ tấn công sửa dữ liệu hoàn toàn có thể tự tính lại CRC-32 mới cho khớp. CRC-32 chỉ phát hiện **lỗi ngẫu nhiên / hỏng bộ đệm / lỗi bug đóng gói** (`NFR-A2`). Chống giả mạo có chủ đích cần HMAC/TLS (ngoài phạm vi đồ án — SRS §5.3).

---

### TẦNG 4 — PAYLOAD LAI FLAT JSON + TSV & AN TOÀN CHUỖI C

#### 4.1. Tại sao M1 tự viết `fsp_json.c` (~440 dòng) thay vì kéo thư viện ngoài?
1. Toàn bộ lệnh FSP chỉ cần **JSON phẳng** ở dòng 1 (không object lồng nhau, không mảng JSON): `{"status":200,"count":2}`.
2. Các phản hồi dạng danh sách (`DIR_LIST`, `SEARCH_QUERY`, `PERM_GET`, `FOLDER_*_REQ`) nối thêm các dòng phân tách bằng tab (`\t`) sau ký tự `\n`.
3. `fsp_json.c` chỉ quét **dòng đầu tiên** (dừng ở `\n` hoặc `\0`) nên hàm đọc JSON vẫn hoạt động nguyên vẹn khi payload có thêm hàng trăm dòng TSV phía sau!

#### 4.2. Bốn quy tắc bảo mật ẩn sâu bên trong `fsp_json.c`
1. **Khớp key theo cấu trúc ngữ pháp (không dùng `strstr`!):** Chuỗi `{"note":"\"token\":\"fake\"","token":"real"}` sẽ bị `strstr("\"token\"")` đọc nhầm thành `"fake"`. `find_key()` của M1 quét đúng từng token JSON (`{` → key string → `:` → value → `,`/`}`) và **luôn xác thực cú pháp tới tận dấu `}` đóng** dù đã tìm thấy key.
2. **Chặn ký tự điều khiển thô `< 0x20` và `\u0000` (`NFR-E4`):** Trong C, chuỗi kết thúc bằng byte `0x00` (`'\0'`). Nếu kẻ tấn công gửi `{"path":"/home/an/ok\u0000/../../etc/passwd"}` mà bộ giải mã cho phép `\u0000`, tầng kiểm tra quyền và tầng VFS có thể nhìn thấy 2 chuỗi khác nhau! `decode_string()` chặn đứng `cp == 0` và mọi lone surrogate UTF-16.
3. **Escape không bao giờ cắt cụt giữa chừng:** `fsp_json_escape()` kiểm tra đủ chỗ cho cả chuỗi escape (vd `\"` là 2 byte, `\u0001` là 6 byte) trước khi ghi — không bao giờ sinh ra JSON hỏng kiểu `"abc\"` bị thiếu ký tự sau `\`.
4. **Bộ ghi `fsp_json_fields_t` có cờ `overflow`:** Khi lắp ráp chuỗi trường JSON phản hồi (`fsp_jf_str`, `fsp_jf_int`, `fsp_jf_bool`), nếu bộ đệm đầy thì đặt `f.overflow = true` và dừng ghi an toàn — người gọi chỉ cần kiểm tra 1 lần duy nhất `if (f.overflow)` trước khi gửi.

---

### TẦNG 5 — ĐA LUỒNG POSIX (`pthread`), ATOMICS, SIGNALS & KHÓA OS

#### 5.1. Sở hữu bộ nhớ giữa Luồng chính và `client_thread` (`fsp_server.c`)
* Luồng chính (`fsp_server_run`) cấp phát `client_node_t *node = calloc(1, sizeof(*node))` trên **heap** (tuyệt đối không truyền địa chỉ biến cục bộ trên stack vào `pthread_create`!).
* Luồng chính thêm `node` vào danh sách liên kết đôi `s->clients` dưới khóa `s->lock`, tăng `s->active`, rồi gọi `pthread_create()` + `pthread_detach()`.
* Khi `client_thread` kết thúc, chính nó tự tháo `node` khỏi `s->clients`, đóng `fd`, giảm `s->active`, phát tín hiệu `pthread_cond_broadcast(&s->all_gone)` nếu `active == 0`, mở khóa `s->lock`, và cuối cùng gọi `free(node)`.

#### 5.2. Async-Signal-Safety & Graceful Shutdown (`SIGINT` / `SIGTERM`)
* Khi người dùng nhấn `Ctrl+C`, OS ngắt luồng chính ở bất kỳ lệnh máy nào để nhảy vào hàm `on_stop_signal()` trong [server_main.c](../../../src/server/server_main.c).
* **Luật sắt POSIX:** Bên trong signal handler **cấm** gọi `printf`, `malloc`, `free`, hay `pthread_mutex_lock` (có thể gây deadlock hoặc hỏng heap nếu tín hiệu chen ngang đúng lúc luồng chính đang giữ khóa heap!).
* **Cách M1 làm chuẩn sách giáo khoa:**
  1. `on_stop_signal()` chỉ gọi `fsp_server_request_stop(g_server)` — thực chất là **1 lệnh ghi `atomic_store(&server->stop, 1)` lock-free** (`<stdatomic.h>`).
  2. Vòng lặp chính không chặn vô hạn ở `accept()`, mà dùng **`poll(&pfd, 1, 200)`** (timeout 200 ms) → tối đa 200 ms sau khi `Ctrl+C`, `fsp_server_run()` thoát sạch!
  3. `fsp_server_destroy()` duyệt `s->clients` dưới `s->lock` và gọi `shutdown(fd, SHUT_RDWR)` trên từng client đang ngủ trong `recv()` → đánh thức mọi `client_thread` thoát vòng lặp, chạy `dispatcher_run_cleanups()` (dọn `.part` & hủy session), rồi chờ `pthread_cond_wait(&s->all_gone)` cho đến khi `active == 0` mới `free(s)`!

#### 5.3. Khóa độc quyền tiến trình `fcntl(F_SETLK)` chống Split-Brain (`ADR-0002`)
* Nếu ai đó lỡ chạy 2 tiến trình `./build/fsp_server 8088` và `./build/fsp_server 8089` trỏ chung vào `./storage/`, cả hai sẽ tự giữ bản sao `users.json` và `permissions.json` riêng trong RAM rồi ghi đè lẫn nhau (**Split-Brain**).
* `fsp_server_acquire_storage_lock("storage/.fsp_server.lock")` dùng chuẩn POSIX `fcntl(fd, F_SETLK, &fl)` với `F_WRLCK` (không chặn):
  * Tiến trình 1 giữ khóa thành công.
  * Tiến trình 2 nhận ngay `EACCES`/`EAGAIN` và thoát với thông báo lỗi rõ ràng.
  * **Ưu điểm vượt trội so với file `.pid`:** Nếu tiến trình 1 bị crash hoặc nhận `SIGKILL` (`kill -9`), chính **nhân hệ điều hành (OS Kernel)** tự động thu hồi khóa ngay khi đóng bảng file descriptor → server Standby (`:8089`) có thể lên thay lập tức mà không bao giờ bị kẹt "stale lockfile"!

---

### TẦNG 6 — BẢN ĐỒ ĐỌC HIỂU & CONFIG CODE M1 THỰC TẾ (COOKBOOK)

Khi giảng viên yêu cầu đọc code hoặc sửa nhanh cấu hình của M1, dùng bảng tra sau:

| Yêu cầu thay đổi / Câu hỏi thực tế | Mở file nào? | Hàm / Hằng số cụ thể | Lưu ý an toàn |
| :--- | :--- | :--- | :--- |
| **Đổi cổng lắng nghe mặc định** | [Config.h](../../../include/common/Config.h) hoặc dòng lệnh | `FSP_SERVER_PORT` (`8088u`) hoặc `./build/fsp_server <port>` | `parse_port()` chỉ nhận `1..65535` |
| **Đổi thời gian timeout kết nối rỗi / đọc chậm** | [Config.h](../../../include/common/Config.h) · [fsp_server.h](../../../include/server/fsp_server.h) | `FSP_SOCKET_TIMEOUT_S` (`30`) · `fsp_server_set_recv/send_timeout_ms()` | Phải `> 10s` (chu kỳ heartbeat `PING` của client `client_net.c`) |
| **Đổi số client đồng thời tối đa** | [Config.h](../../../include/common/Config.h) · [fsp_server.h](../../../include/server/fsp_server.h) | `FSP_MAX_CLIENTS` (`64`) · `fsp_server_set_max_clients()` | Không để `<= 0` nếu muốn giới hạn tải |
| **Thêm 1 sự kiện FSP mới (ví dụ `STAT_INFO`)** | [FSPProtocol.h](../../../include/common/FSPProtocol.h) · [fsp_dispatcher.h](../../../include/server/fsp_dispatcher.h) · [server_main.c](../../../src/server/server_main.c) | Thêm macro tên sự kiện (`< 32B`), gọi `dispatcher_register("STAT_INFO", fn)` | Kiểm tra `FSP_DISPATCHER_MAX_HANDLERS = 32`; **không sửa struct 42B/88B** |
| **Chỉnh độ trễ phản hồi `Ctrl+C` (shutdown)** | [fsp_server.c](../../../src/server/fsp_server.c) | `#define ACCEPT_POLL_MS 200` | Nhỏ hơn thì phản hồi nhanh hơn nhưng đánh thức CPU thường xuyên hơn |
| **Tắt log kết nối khi chạy test tự động** | [fsp_server.h](../../../include/server/fsp_server.h) | `fsp_server_set_verbose(server, 0)` | Dùng sẵn trong `tests/test_network_core.c` |
| **Đổi đường dẫn khóa split-brain** | [server_main.c](../../../src/server/server_main.c) | `fsp_server_acquire_storage_lock("storage/.fsp_server.lock")` | Phải nằm chung thư mục `storage/` với `users.json` & `permissions.json` |

---

## 3. CHECKLIST TỰ KIỂM TRA LÀM CHỦ KIẾN THỨC M1 (SELF-CHECK)

Trước khi chuyển sang [02-high-level-design.md](02-high-level-design.md), hãy tự kiểm tra xem bạn đã tự giải thích được 8 câu hỏi sau **bằng lời của chính mình** chưa:

1. Tại sao `sizeof(FSPHeader)` bắt buộc phải có `#pragma pack(push, 1)` và `_Static_assert(..., 42)`?
2. Tại sao TCP lại xảy ra "dính gói" và "phân mảnh", và vòng lặp `recv_exact()` giải quyết nó bằng cơ chế nào?
3. Trong `fsp_send_frame()`, tại sao M1 dùng `sendmsg()` với 2 `iovec` thay vì gọi `send_exact()` 2 lần?
4. Tại sao `fsp_recv_frame()` lại cấp phát `malloc(len + 1)` và luôn gán `payload[len] = '\0'`, kể cả khi `len == 0`?
5. Điều gì xảy ra nếu 1 client xấu gửi header có `payload_len = 0xFFFFFFFF` (~4 GB)? Dòng code nào chặn nó?
6. Tại sao `fsp_crc32()` không cần mutex khi 10 luồng gọi cùng lúc, và tại sao CRC32 không thay thế được TLS?
7. Tại sao trong `on_stop_signal()` không được gọi `printf()` hay `fsp_server_destroy()`, mà chỉ gọi `atomic_store(&s->stop, 1)`?
8. Nếu tiến trình `fsp_server` bị giết bằng `kill -9` (`SIGKILL`), tệp `storage/.fsp_server.lock` có khóa chết server Standby mãi mãi không? Vì sao?

> **Bước tiếp theo:** Mở [02-high-level-design.md](02-high-level-design.md) để hiểu toàn bộ sơ đồ kiến trúc, máy trạng thái và **tại sao** M1 chọn từng kiến trúc thông qua so sánh với các hệ thống thật trên thị trường.
