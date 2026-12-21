# ⚙️ M1 — LOW-LEVEL DESIGN (LLD): NETWORK ENGINE
## Cấu trúc Dữ liệu, Luồng E2E (Happy + Error), Tối ưu C11, SOLID/Patterns/TDD, Kết quả & Lộ trình Tiến hóa
### Phụ trách: Trần Sỹ Nguyên (`20235985`) · Nhánh: `feat/m1-network-engine`

> **Mục tiêu tài liệu:** Phân tích sâu đến mức từng byte, từng con trỏ, từng lời gọi syscall và từng khóa mutex trong mã nguồn thực tế của M1 trên `HEAD`. Qua đó giúp thành viên hiểu cách **đơn giản hóa và tối ưu code low-level một cách có kỷ luật** (Tech Stack + Design Patterns + SOLID trong C11 + Contract-First TDD), nắm rõ **kết quả đã đo kiểm chứng**, hiểu **trần giới hạn của thiết kế hiện tại**, và biết **điều kiện cụ thể để nâng cấp từ LLD → HLD → tầng hệ thống cao hơn trong tương lai**.
>
> **Đọc trước:** [01-domain-core-knowledge.md](01-domain-core-knowledge.md) · [02-high-level-design.md](02-high-level-design.md).

---

## 1. CẤU TRÚC DỮ LIỆU, BỐ CỤC BỘ NHỚ, TRẠNG THÁI & LƯU TRỮ

### 1.1. Bố cục Nhị phân trên Đường truyền (`FSPProtocol.h` — `#pragma pack(push, 1)`)

```text
FSPHeader — ĐÚNG 42 BYTE (_Static_assert)
┌────────┬────────┬────────────────┬────────────────────────────────────┬────────────────┐
│ 0 (1B) │ 1 (1B) │   2..5 (4B)    │            6..37 (32B)             │   38..41 (4B)  │
├────────┼────────┼────────────────┼────────────────────────────────────┼────────────────┤
│ magic  │  type  │  payload_len   │             event[32]              │    checksum    │
│  0xAA  │  1..7  │ uint32_t (BE)  │  NUL-terminated, zero-padded '\0'  │ CRC32 (BE) / 0 │
└────────┴────────┴────────────────┴────────────────────────────────────┴────────────────┘

FileChunkHeader — ĐÚNG 88 BYTE (_Static_assert, đầu payload khi type == FSP_MSG_FILE_CHUNK)
┌───────────────────────────┬───────────────┬────────────────┬──────────────┬─────────────┐
│        0..63 (64B)        │  64..71 (8B)  │   72..79 (8B)  │  80..83 (4B) │ 84..87 (4B) │
├───────────────────────────┼───────────────┼────────────────┼──────────────┼─────────────┤
│      transfer_id[64]      │  chunk_index  │  total_chunks  │  chunk_size  │  chunk_crc  │
│      NUL-terminated       │ uint64_t (BE) │ uint64_t (BE)  │ uint32_t(BE) │ uint32_t(BE)│
└───────────────────────────┴───────────────┴────────────────┴──────────────┴─────────────┘
                                                              (<= 65 536 B)
```

### 1.2. Cấu trúc Dữ liệu Nội bộ & Quyền Sở hữu Bộ nhớ (Ownership)

| Cấu trúc (`struct`) | Tệp định nghĩa | Vị trí cấp phát | Quyền sở hữu & Bất biến sống còn (Invariants) |
| :--- | :--- | :--- | :--- |
| **`fsp_frame_t`** | [fsp_packet.h](../../../include/common/fsp_packet.h) | Struct trên stack; `payload` trên **heap (`malloc(len + 1)`)** | `payload` **luôn kết thúc `'\0'`** (kể cả khi `payload_len == 0`, thành chuỗi `""`) nên truyền thẳng vào `fsp_json_*` an toàn không UB. Mọi đường trả lỗi trong `fsp_recv_frame`/`fsp_parse_frames` tự `free()` sạch; khi thành công người gọi giải phóng bằng `fsp_frame_free()` (idempotent). |
| **`fsp_json_fields_t`** | [fsp_json.h](../../../include/common/fsp_json.h) | Stack (mượn `char buf[N]`) | **0 cấp phát heap.** Không bao giờ ghi quá `cap`; nếu đầy thì chốt `overflow = true` và `buf` luôn giữ `'\0'`. |
| **`dispatcher_entry_t`** | [fsp_dispatcher.c](../../../src/server/fsp_dispatcher.c) | Mảng tĩnh toàn cục (`g_handlers[32]`) | Bảo vệ bởi `g_lock`. Đăng ký một lần lúc khởi động; từ chối tên trùng/rỗng/`>= 32B` hoặc `fn == NULL`. Mảng cleanup `g_cleanups[8]` thực thi ngược **LIFO**. |
| **`client_ctx_t`** | [fsp_dispatcher.h](../../../include/server/fsp_dispatcher.h) | Nhúng trong `client_node_t` | **Độc quyền 1 thread (`client_thread`)** đọc/ghi trong suốt vòng đời kết nối → không cần khóa mutex riêng cho `ctx->token`, `ctx->cwd`, `ctx->upload`. |
| **`client_node_t`** | [fsp_server.c](../../../src/server/fsp_server.c) | **Heap (`calloc`)** | Nút của **Danh sách liên kết đôi (`prev`/`next`)** gắn vào `s->clients`. Thêm/gỡ trong thời gian **`O(1)`** dưới `s->lock`. |
| **`struct fsp_server`** | [fsp_server.c](../../../src/server/fsp_server.c) *(Opaque)* | **Heap (`calloc`)** | Ẩn hoàn toàn trường nội bộ khỏi `fsp_server.h`. Chia rõ biến `atomic_int` (`stop`, `recv_timeout_ms`, `send_timeout_ms`, `max_clients`) và nhóm dữ liệu dưới `s->lock` (`clients`, `active`, `next_conn_id`, `accepted`, `all_gone`). |

### 1.3. Lưu trữ & Tài nguyên OS của M1
M1 không quản lý cơ sở dữ liệu nghiệp vụ (`users.json`/`permissions.json` do M2 quản lý), nhưng trực tiếp quản lý **3 tài nguyên hệ điều hành sống còn**:
1. **`listen_fd`:** Socket TCP lắng nghe (`SO_REUSEADDR`), chỉ đóng ở `fsp_server_destroy()` sau khi mọi worker đã thoát.
2. **Tập `ctx->fd` của các client:** Đóng **bên trong `s->lock`** tại cuối `client_thread` (xem §3.1 — chống lỗi FD Reuse Race).
3. **Tệp khóa `storage/.fsp_server.lock`:** Mở với `O_RDWR | O_CREAT | O_CLOEXEC`, quyền `0600` (chỉ user sở hữu đọc/ghi), khóa ghi toàn tệp (`l_start = 0, l_len = 0`) bằng `fcntl(fd, F_SETLK, F_WRLCK)`. Đóng cuối cùng ở `cleanup:` trong `server_main.c` (`O_CLOEXEC` bảo đảm khóa không bị rò rỉ sang tiến trình con nếu có `exec`).

---

## 2. LUỒNG E2E CHI TIẾT: HAPPY PATH + TOÀN BỘ NHÁNH ERROR / EXCEPTION

Hãy truy vết trọn vẹn **1 vòng đời đầy đủ của một yêu cầu FSP** (ví dụ Client gửi `DIR_LIST` hoặc `ECHO`) đi xuyên qua từng hàm C11 của M1 từ đầu dây này sang đầu dây kia, đối chiếu từng bước với FR/NFR.

### 2.1. Đường đi Chuẩn (E2E Happy Path — Từng Bước Thực thi)

```mermaid
flowchart TD
    C1["1. Client gọi fsp_send_frame(fd, EVENT_REQ, event, json, len)"] --> C2["2. send_params_ok(): kiểm event 1..31B, len<=128KB, type 1..7"]
    C2 --> C3["3. build_header(): memset 0, magic=0xAA, htonl(len), fsp_crc32()"]
    C3 --> C4["4. send_two(): sendmsg(iov[0]=hdr 42B, iov[1]=payload, MSG_NOSIGNAL)"]
    C4 -->|"TCP Byte Stream"| S1["5. Server client_thread: fsp_recv_frame(ctx->fd, &req)"]
    S1 --> S2["6. recv_exact(fd, &hdr, 42): lặp tới đủ 42B (bỏ qua EINTR)"]
    S2 --> S3["7. fsp_validate_header(&hdr, &len): kiểm magic, type, NUL, len<=128KB"]
    S3 --> S4["8. malloc(len+1) -> recv_exact(fd, payload, len) -> payload[len]='\\0'"]
    S4 --> S5["9. fsp_crc32(payload, len) == ntohl(hdr.checksum)"]
    S5 --> S6["10. dispatcher_handle(ctx, &req): copy fn dưới g_lock -> unlock -> gọi fn()"]
    S6 --> S7["11. Handler dùng fsp_json_get_*() đọc tham số, xử lý nghiệp vụ"]
    S7 --> S8["12. Handler dựng fsp_json_fields_t (kiểm !overflow) -> fsp_send_response()"]
    S8 --> S9["13. client_thread gọi fsp_frame_free(&req) -> quay lại bước 5"]
```

### 2.2. Ma trận Toàn bộ Nhánh Lỗi & Ngoại lệ (Error / Exception Handling — Fail-Closed)

Mọi nhánh dưới đây đều bám chặt **Chuẩn D2 (Fail-Closed)** và đã được cài đặt thực tế trong `src/common/` & `src/server/`:

| Điểm xảy ra lỗi | Điều kiện kích hoạt cụ thể | Hành vi thực tế trong mã nguồn M1 | Kết nối sau lỗi | NFR áp dụng |
| :--- | :--- | :--- | :---: | :---: |
| **`fsp_listen()`** | Cổng đang bị chiếm (`EADDRINUSE`) hoặc thiếu quyền | Lưu `saved = errno`, `close(fd)`, khôi phục `errno`, trả `-1` → `server_main` in lỗi và `goto cleanup`. | Không mở | `NFR-D2`, `NFR-G1` |
| **`fsp_server_acquire_storage_lock()`** | Đã có server khác giữ khóa (`EACCES`/`EAGAIN`) | Retry nếu `EINTR`; ngược lại đóng `fd`, khôi phục `errno`, trả `-1` → thoát mã `1` trước khi nạp `users.json`. | Chặn split-brain | `NFR-D4` (`ADR-0002`) |
| **`accept()` cạn tài nguyên** | `errno == EMFILE / ENFILE / ENOBUFS / ENOMEM` | Gọi `sleep_ms(100)` rồi `continue` — **tránh vòng lặp busy-spin ăn 100% CPU** trong khi chờ client cũ ngắt! | Giữ server sống | `NFR-D1` |
| **Vượt trần client** | `active >= max_clients` (`FSP_MAX_CLIENTS = 64`) | Kiểm tra 2 lần (trước và sau `calloc` dưới `s->lock`), gọi `fsp_close(cfd)` ngay (client thấy EOF). | Từ chối client mới, bảo vệ 64 client cũ | `NFR-C1`, `NFR-C2d` |
| **Gửi tham số sai phía gọi** | `event` rỗng/`>=32B`, `len > 128KB`, `payload == NULL && len > 0`, `type` ngoài `1..7` | `fsp_send_frame()` trả `-1` **ngay trước khi gửi 1 byte nào** lên dây mạng. | Không làm bẩn stream | `NFR-B2`, `NFR-A4` |
| **Tín hiệu chen ngang syscall** | `recv`/`send`/`sendmsg`/`connect`/`fcntl`/`nanosleep` trả `-1` với `errno == EINTR` | Tự động `continue` lặp lại lời gọi hệ thống. | Giữ kết nối bình thường | `NFR-A4`, `NFR-D1` |
| **Client ngắt đột ngột / rớt mạng** | `recv()` trả `0` (EOF) hoặc `< 0` (`ECONNRESET`, `EPIPE`) | `recv_exact`/`send_two` trả `-1` → `client_thread` thoát vòng lặp → `dispatcher_run_cleanups(ctx)` (LIFO: xóa `.part`, hủy session) → đóng `fd` dưới `s->lock` → `free(node)`. | **Đóng (Fail-Closed)** | `NFR-D1`, `NFR-D2` |
| **Client rỗi quá lâu / đọc quá chậm** | Không gửi gì > `SO_RCVTIMEO` (30s) hoặc không đọc > `SO_SNDTIMEO` (30s) | Kernel trả `-1` (`EAGAIN`/`EWOULDBLOCK`) → `client_thread` thoát vòng lặp → chạy cleanup → thu hồi slot trong `s->active`. | **Đóng & thu hồi slot** | `NFR-D3`, `NFR-D3b` |
| **Frame dị dạng / DoS Header** | `magic != 0xAA`, `type` ngoài `1..7`, `event[32]` không có `'\0'`, `payload_len > 128KB` (vd `0xFFFFFFFF`), hoặc `len == 0 && crc != 0` | `fsp_validate_header()` trả `-1` **trước khi `malloc()`** → không cấp phát bộ nhớ, thoát `client_thread`, chạy cleanup, đóng socket. | **Đóng ngay (Fail-Closed)** | `NFR-B2`, `NFR-D1` |
| **Hỏng dữ liệu payload (1-bit flip)** | `fsp_crc32(payload, len) != ntohl(hdr.checksum)` | `free(payload)` ngay trong `fsp_recv_frame`, `out->payload = NULL`, trả `-1` → đóng kết nối & cleanup. Trong `fsp_parse_frames`: giải phóng toàn bộ frame trước đó trong cùng batch (`goto malformed`), đặt `*consumed = 0`. | **Đóng ngay, 0 memory leak** | `NFR-A2`, `NFR-G1` |
| **JSON dị dạng / tấn công `\u0000`** | Object lồng/mảng, ký tự điều khiển `0x01..0x1F`, `\u0000`, lone UTF-16 surrogate, số tràn `LLONG_MAX` | `fsp_json_get_*()` trả `-1` (hoặc `-2` nếu buffer đích nhỏ nhưng vẫn NUL-terminate) → handler trả `ERROR_RESP 400`. | Giữ kết nối (lỗi mức ứng dụng) | `NFR-E4`, `NFR-G6` |
| **Sự kiện lạ / Sai chiều `type`** | `EVENT_REQ` chưa đăng ký, hoặc client gửi `EVENT_RESP`/`ACK`/`PONG` lên server | Gửi `ERROR_RESP 400` (`"unknown event: ..."` / `"unexpected message type"`) và trả `0` (nếu gửi lỗi thành công). | Giữ kết nối (chỉ đóng nếu gửi `ERROR_RESP` lỗi) | `NFR-D1`, `NFR-F2` |
| **Tắt Server khi còn client đang treo** | `SIGINT` / `SIGTERM` | `atomic stop = 1` → `poll` thoát ≤ 200ms → `fsp_server_destroy()` gọi `shutdown(fd, SHUT_RDWR)` dưới `s->lock` → chờ `all_gone` → giải phóng sạch. | Đóng êm toàn bộ, 0 crash | `NFR-D1`, `NFR-C3` |

---

## 3. ĐƠN GIẢN HÓA & TỐI ƯU HÓA LOW-LEVEL TRONG C11

Viết code C11 tốt **không phải là viết code dài và rối**, mà là dùng đúng sức mạnh của ngôn ngữ C11 và POSIX để code **vừa ngắn gọn, vừa nhanh, vừa không có lỗ hổng bộ nhớ/race**.

### 3.1. Bảy Kỹ thuật Tối ưu Low-Level Thực tế Đang Chạy trong Mã nguồn M1

1. **Scatter-Gather I/O (`sendmsg` + `struct iovec[2]`) trong `send_two()` ([fsp_packet.c](../../../src/common/fsp_packet.c)):**
   * *Vấn đề nếu viết ngây thơ:* Gọi 2 lần `send_exact(hdr)` + `send_exact(payload)` dính tương tác **Nagle + Delayed ACK (~40ms/frame)**; còn gộp bằng `malloc(42 + len) + memcpy` lại tốn thêm 1 lần cấp phát heap và 1 lần copy 64 KB trên mỗi chunk!
   * *Tối ưu M1:* `sendmsg()` truyền mảng `iov[2]` trỏ thẳng tới `&hdr` trên stack và `payload` của người gọi — **1 syscall duy nhất, 0 `malloc`, 0 `memcpy`**, và vòng `while (idx < cnt)` xử lý chuẩn xác trường hợp partial write cắt ngang ranh giới `iov[0]` và `iov[1]`.

2. **Bảng tra Hằng `.rodata` cho CRC-32 ([fsp_crc32.c](../../../src/common/fsp_crc32.c)):**
   * *Vấn đề nếu viết ngây thơ:* Tạo bảng `static uint32_t table[256]` rồi khởi tạo lazy `if (!inited) init_table();` trong lần gọi đầu → **Data Race ngay dưới TSan** khi 2 client kết nối cùng lúc!
   * *Tối ưu M1:* Tính sẵn 256 phần tử dưới dạng `static const uint32_t FSP_CRC32_TABLE[256]`. Chi phí khởi tạo = 0, tốc độ tra 1 byte/vòng lặp, và **thread-safe tuyệt đối 0 mutex**.

3. **Đóng `fd` Bên trong `s->lock` để Triệt tiêu FD Reuse Race ([fsp_server.c](../../../src/server/fsp_server.c)):**
   * *Lỗi tinh vi trong đa luồng POSIX:* Nếu `client_thread` gọi `close(fd)` **trước** khi vào `s->lock`, OS có thể cấp lại đúng số `fd` đó (ví dụ `fd = 7`) cho một socket/file mới của luồng khác ngay trước khi `fsp_server_destroy()` gọi `shutdown(7, SHUT_RDWR)` → vô tình đánh sập nhầm kết nối khác!
   * *Tối ưu M1:* Giữ `s->lock` → `unlink_node_locked()` → `fsp_close(ctx->fd); ctx->fd = -1;` → `s->active--` → mở khóa. `fsp_server_destroy()` chỉ gọi `shutdown()` trên danh sách `s->clients` dưới cùng khóa `s->lock`, nên lỗi FD Reuse **bất khả thi về mặt toán học**.

4. **Snapshot Con trỏ Hàm Dưới Lock, Thực thi Ngoài Lock ([fsp_dispatcher.c](../../../src/server/fsp_dispatcher.c)):**
   * Cả `dispatcher_handle()` và `dispatcher_run_cleanups()` chỉ giữ `g_lock` trong vài chục nanosecond để copy con trỏ hàm (`fn` hoặc mảng `fns[8]`) ra biến cục bộ trên stack, rồi **mở khóa ngay trước khi gọi handler**. Nhờ vậy một handler truyền file 500 MB không bao giờ làm đứng các client khác và không thể deadlock nếu cleanup/handler gọi chéo khóa khác.

5. **Danh sách Liên kết Đôi `client_node_t` (`O(1)` Insert & Remove):**
   * Thay vì quản lý mảng `client_ctx_t *clients[64]` phải quét tìm chỗ trống và tìm phần tử khi xóa, dùng `prev`/`next` gắn đầu danh sách và tháo nút `unlink_node_locked()` chỉ tốn đúng vài phép gán con trỏ `O(1)`.

6. **Zero-Allocation JSON Parser & Stack Buffer cho `fsp_send_error()`:**
   * `fsp_json.c` quét thẳng bằng con trỏ `const char *p` trên buffer nhận về, **không gọi `malloc` lần nào**.
   * `fsp_send_error()` dùng mảng tĩnh trên stack (`escaped[512]`, `buf[640]`) nên ngay cả trong tình huống áp lực heap, server vẫn gửi được gói lỗi `ERROR_RESP` sạch sẽ.

7. **Double-Checked Cap Enforcement cho `FSP_MAX_CLIENTS` ([fsp_server.c](../../../src/server/fsp_server.c)):**
   * Kiểm tra `cur_active >= max_clients` ngay sau `accept()` để từ chối sớm mà không tốn `setsockopt`/`calloc`/`getpeername`; sau đó kiểm tra lại một lần nữa bên trong critical section `s->lock` khi tăng `s->active` để bảo đảm tuyệt đối không bao giờ lọt vượt trần.

---

### 3.2. Design Patterns Hiện thực Hóa Tự nhiên trong C11

| Design Pattern | Vị trí trong M1 | Cách hiện thực trong C11 | Lợi ích cụ thể |
| :--- | :--- | :--- | :--- |
| **Opaque Pointer (Encapsulation)** | `fsp_server.h` / `fsp_server.c` | Header chỉ khai báo `typedef struct fsp_server fsp_server_t;`; định nghĩa đầy đủ giấu trong `.c` | Không module nào sửa trộm `s->active` hay `s->clients` bỏ qua `s->lock`. |
| **Command / Registry Pattern** | `fsp_dispatcher.c` | Bảng tĩnh `{name, fsp_handler_fn}` + `dispatcher_register()` | Tách rời hoàn toàn khung mạng M1 khỏi 20 lệnh nghiệp vụ M2/M3. |
| **LIFO Cleanup Hook (Observer)** | `dispatcher_run_cleanups()` | Stack `fsp_cleanup_fn[8]` chạy ngược từ `n-1` về `0` | M2 đăng ký cleanup trước (session), M3 đăng ký sau (`.part`) → khi đứt TCP, M3 xóa `.part` xong rồi M2 mới hủy session! |
| **Sans-IO Seam Pattern** | `fsp_parse_frames()`, `fsp_validate_header()`, `fsp_pack_frame()`, `fsp_json_*`, `fsp_crc32()` | Hàm thuần thao tác trên `const uint8_t *buf` / `const char *json`, không đụng `fd` | Kiểm thử tốc độ siêu nhanh, tiêm được mọi chuỗi byte lỗi/fuzz dễ dàng (Probe 1). |
| **Single-Exit `goto cleanup` (C11 RAII)** | `server_main.c`, `fsp_parse_frames()` | Khởi tạo biến tài nguyên về giá trị rỗng (`-1`, `NULL`), mọi lỗi `goto cleanup` giải phóng theo thứ tự ngược | Triệt tiêu rò rỉ `fd`, `malloc`, và khóa `storage/.fsp_server.lock` trên mọi nhánh lỗi. |

---

### 3.3. Áp dụng 5 Nguyên tắc SOLID vào C11 (Không cần OOP)

Nhiều sinh viên tưởng SOLID chỉ dành cho Java/C++. Thực tế M1 áp dụng đủ cả 5 chữ cái trong C11 thuần:

| Nguyên tắc | Cách M1 hiện thực trong C11 | Bằng chứng trực tiếp trong mã nguồn |
| :---: | :--- | :--- |
| **S — Single Responsibility** | Mỗi cặp `.h`/`.c` chỉ đảm nhận **đúng 1 lý do để thay đổi** | `fsp_socket` (stream byte) · `fsp_crc32` (checksum) · `fsp_packet` (framing 42B) · `fsp_json` (JSON phẳng) · `fsp_dispatcher` (định tuyến) · `fsp_server` (luồng/socket lifecycle) · `server_main` (CLI/signal/wire-up). |
| **O — Open/Closed** | Mở để mở rộng sự kiện mới, **đóng không cần sửa lõi** | Khi dự án bổ sung `FS_COPY` & `FS_MOVE` ở giai đoạn sau, M3 chỉ gọi `dispatcher_register()` — **0 dòng code bị sửa** trong `fsp_server.c` hay `fsp_dispatcher.c`! |
| **L — Liskov Substitution** | Mọi handler đều thay thế được cho nhau dưới cùng hợp đồng `fsp_handler_fn` | Bất kỳ hàm nào (từ `h_echo` trong test đến `auth_handle_login` hay `transfer_handle_chunk`) đều nhận `(client_ctx_t *, const fsp_frame_t *)` và trả `0` (giữ kết nối) hoặc `-1` (đóng kết nối). |
| **I — Interface Segregation** | Tách nhỏ header theo đúng nhu cầu sử dụng | `fsp_crc32.h` chỉ có 2 hàm (16 dòng); `fsp_socket.h` chỉ có 7 hàm (46 dòng). Client M4 link `libfsp_common` mà không phải biết đến bất kỳ header server nào. |
| **D — Dependency Inversion** | Tầng cao (`fsp_server` + `fsp_dispatcher`) phụ thuộc vào **abstraction** (`fsp_handler_fn`, `fsp_cleanup_fn`), không phụ thuộc chi tiết M2/M3 | `server_main.c` đóng vai trò **Composition Root**, lắp ghép M2 và M3 vào M1 lúc khởi động. Nhờ vậy `test_network_core.c` thay thế M2/M3 bằng 4 handler mẫu trong vài dòng code. |

---

### 3.4. Quy trình Contract-First TDD & Kiểm thử Đối kháng trên M1

M1 áp dụng đúng kiến trúc test 4 tầng ([docs/TDD/README.md](../../TDD/README.md)) và bộ chuẩn cố định A–F ([fsp-standards-framework.md](../../../.agents/skills/tdd-refactor/references/fsp-standards-framework.md)):
* **Tầng 1 (Contract & Pure Unit — Sans-IO):** `test_protocol.c`, `test_json.c`, phần `fsp_parse_frames()` của `test_packet.c` — không dùng socket thật, phủ toàn bộ biên byte (`1..41B`, `0xFFFFFFFF`, control chars `0x01..0x1F`, `\u0000`, surrogate pairs).
* **Tầng 2 (Component Socket — `socketpair`):** `test_packet.c` dùng `socketpair(AF_UNIX, SOCK_STREAM, ...)` và luồng gửi tách 3 mảnh (`send_in_three_pieces`) + frame `FILE_CHUNK` đầy `88 + 65536` byte để kiểm chứng thật trên kernel buffer.
* **Tầng 3 (Integration Loopback TCP + `fork`):** `test_network_core.c` dựng `fsp_server_create(0, 32)` (port động do OS chọn để không bao giờ xung đột cổng), chạy client TCP thật, kiểm thử dính 500 frame, gửi từng 1 byte, 10 client đồng thời, `SO_RCVTIMEO`, `SO_SNDTIMEO` (slow reader `FLOOD`), `max_clients = 3`, graceful shutdown 6 idle client, và `fork()` 2 tiến trình con để kiểm chứng khóa split-brain `fcntl(F_SETLK)`!
* **Tầng 4 (Hygiene & Sanitizers):** Dùng `CHECK_NO_FD_LEAK` (`/proc/self/fd`) và chạy toàn bộ dưới `Release`, `ASan+UBSan` (`NFR-G1`), và `TSan` (`NFR-C3`).

---

## 4. KẾT QUẢ ĐÃ KIỂM CHỨNG THỰC TẾ (VERIFIED OUTCOMES)

> Tuân thủ nguyên tắc **Không đưa số liệu chưa đo/ảo** (`AGENTS.md` §2.6): mọi kết quả dưới đây đối chiếu trực tiếp từ 4 bộ test CTest của M1 và các bài kiểm chứng tích hợp trên `HEAD`.

| CTest Target | Tệp test | Số hàm test | Kịch bản đối kháng đã kiểm chứng thực tế | Trạng thái CI (`Release` / `ASan+UBSan` / `TSan`) |
| :--- | :--- | :---: | :--- | :---: |
| **`FSP_Protocol_Contract`** | [test_protocol.c](../../../tests/test_protocol.c) | **4** | Offset từng trường của `FSPHeader` (42B) & `FileChunkHeader` (88B), hằng số `0xAA`/`8088`/`64KB`/`128KB`, vector chuẩn `CRC32("123456789") == 0xCBF43926` + incremental update, bitmask `0755`/`0644`. | ✅ PASS |
| **`FSP_Probe1_Packet`** | [test_packet.c](../../../tests/test_packet.c) | **9** | Round-trip frame có/không payload; **Probe 1a** tách 2 frame dính + giới hạn `max_out`; **Probe 1b** buffer tăng từng 7 byte; **Probe 1c** 1 frame gửi làm 3 mảnh qua `socketpair`; chunk đầy `88 + 65536B`; `test_nfr_g6_header_boundary_fuzz` (cắt `1..41B`, bad types `0x00/0x08/0x09/0xFF`, `payload_len = 128KB+1` & `0xFFFFFFFF`, event thiếu `\0`, 0 FD leak). | ✅ PASS |
| **`FSP_Json`** | [test_json.c](../../../tests/test_json.c) | **7** | Chuỗi UTF-8 + surrogate pair, khớp key cấu trúc (không nhận nhầm key nằm trong chuỗi giá trị), `LLONG_MAX` + chặn số thực/tràn, từ chối 16 mẫu JSON dị dạng (lồng/mảng), JSON dòng 1 + TSV dòng sau, escape không cắt cụt + cờ `overflow`, fuzz toàn bộ control char `0x01..0x1F` & `\u0000`. | ✅ PASS |
| **`FSP_Network_Core_Integration`** | [test_network_core.c](../../../tests/test_network_core.c) | **12** | `fork()` kiểm chứng khóa split-brain `storage/.fsp_server.lock` + OS tự nhả khóa khi con thoát; `ECHO`/`WHOAMI`/unknown event `400`; `PING`/`PONG`; **500 frame dính nhau trong 1 lần `send` qua TCP thật**; **gửi từng 1 byte qua TCP thật**; **10 client đồng thời × 50 request (= 500 roundtrips)** sạch TSan; 3 loại frame độc hại (`bad magic`, `bad CRC`, `4GB len`) cô lập đóng đúng kết nối mà server vẫn sống; routing `FILE_CHUNK` & từ chối đăng ký trùng; graceful shutdown 6 idle clients `< 2s`; `SO_RCVTIMEO` (150ms); `max_clients=3` + thu hồi slot; `SO_SNDTIMEO` (150ms) ngắt slow-reader `FLOOD`; 0 FD leak. | ✅ PASS |

* **Đóng góp vào kết quả toàn hệ thống:** Nền tảng M1 giúp toàn bộ **17/17 CTest** vượt qua cổng chất lượng CI (bao gồm `FSP_M3_Transfer_Large` truyền roundtrip file **500 MB** giữ RSS cố định `2628 KiB`, và `FSP_M4_Concurrency_Probe6` tranh chấp đa luồng dưới TSan).

---

## 5. GIỚI HẠN KỸ THUẬT HIỆN TẠI (KNOWN LIMITS — HIỂU TRẦN CỦA THIẾT KẾ)

Một kỹ sư giỏi không bao giờ tuyên bố thiết kế của mình "hoàn hảo". Dưới đây là **6 giới hạn thực tế** của M1 hiện tại mà bạn cần nắm rõ:

1. **Không mã hóa tầng truyền vận (Plaintext TCP — SRS §5.3):** Mọi byte (kể cả mật khẩu lúc gửi `AUTH_LOGIN` và nội dung file) đi dạng rõ trên mạng LAN. Cần thêm TLS nếu triển khai ngoài mạng tin cậy.
2. **Head-of-Line Blocking trên 1 kết nối TCP:** Mỗi client chỉ có 1 kết nối xử lý tuần tự; khi đang stream file 500 MB, các lệnh điều khiển nhỏ (`DIR_LIST`, `SEARCH_QUERY`) trên cùng kết nối phải xếp hàng đợi.
3. **Trần mở rộng của mô hình `1 Thread / Client` (`FSP_MAX_CLIENTS = 64`):** Mỗi `pthread` trên Linux mặc định giữ không gian stack ảo nhiều MB (thường 8 MB nếu không set `pthread_attr_setstacksize`), và context-switch giữa hàng nghìn luồng sẽ làm tụt hiệu năng nghiêm trọng nếu vượt vài trăm client đồng thời.
4. **Cấp phát Heap trên mỗi Frame (`malloc`/`free` per frame):**
   * `fsp_recv_frame()` gọi `malloc(len + 1)` và `client_thread()` gọi `free()` cho **từng frame một** (khi truyền file 500 MB ≈ 8.000 chunk → ~8.000 lần `malloc`/`free`).
   * `fsp_send_response()` cũng gọi `malloc(cap)` trên mỗi phản hồi. Ở quy mô 5–64 client LAN, allocator `glibc` xử lý rất nhanh, nhưng ở tải cao hàng trăm nghìn RPS đây sẽ trở thành điểm nghẽn tranh chấp heap arena.
5. **Giới hạn Socket & Địa chỉ Mạng:**
   * `fsp_listen()` hiện chỉ bind IPv4 (`AF_INET` / `INADDR_ANY`), chưa hỗ trợ dual-stack IPv6 (`AF_INET6`).
   * `fsp_connect()` dùng blocking `connect()` (không có connect timeout riêng) — nếu IP đích bị drop gói SYN âm thầm ngoài LAN, `connect()` sẽ chờ theo timeout mặc định của OS (~60–120s).
6. **Giới hạn Khung phản hồi 128 KB (`FSP_BUFFER_SIZE`) & Bảng Dispatcher tuyến tính:**
   * Phản hồi `DIR_LIST` hoặc `Manifest` nhét vào 1 frame duy nhất không thể vượt quá `128 KB` (phù hợp kho `< 1.000` tệp của đồ án, nhưng sẽ đụng trần nếu 1 thư mục có 5.000 tệp tên dài).
   * Bảng `g_handlers[32]` tìm tuyến tính `O(K)` với `K ~ 20` (rất nhanh ở `K=20`, chỉ cần nâng cấp nếu số sự kiện tăng lên hàng trăm).

---

## 6. LỘ TRÌNH TỐI ƯU & TIẾN HÓA TƯƠNG LAI (LLD → HLD → PRODUCTION)

Không bao giờ tối ưu sớm khi chưa có điều kiện kích hoạt (**Avoid Premature Optimization**). Bảng và sơ đồ dưới đây xác định rõ **chính xác điều kiện nào xảy ra thì mới nâng cấp tầng nào**:

```mermaid
flowchart LR
    NOW["Hiện tại (As-Built v1.0)<br/>C11 POSIX · 1 Thread/Client (Cap 64)<br/>Single TCP · Plaintext LAN · 17/17 CTest"]
    P1["Pha 1: Tối ưu LLD<br/>(Giữ nguyên HLD & FSPProtocol.h)<br/>• Per-conn scratch buffer (0 malloc/chunk)<br/>• Non-blocking connect timeout<br/>• TCP_NODELAY + thread stack 512KB<br/>• Dual-stack IPv6 + graceful 503"]
    P2["Pha 2: Tiến hóa HLD<br/>(Đổi Kiến trúc Mạng & Concurrency)<br/>• Reactor epoll + Worker Thread Pool<br/>• fsp_transport_t bọc TLS 1.3 (OpenSSL)<br/>• Stream Multiplexing / Dual Channel<br/>• Chunked Streaming Response (>128KB)"]
    P3["Pha 3: Tầng Hệ thống & Production<br/>(Observability & Distributed)<br/>• Structured JSON Logs + Prometheus Metrics<br/>• SQLite WAL / PostgreSQL + Object Storage<br/>• Stateless Nodes + Redis Session + LB"]

    NOW -->|"Trigger: Tải WAN / giảm latency<br/>& áp lực heap allocator"| P1
    P1 -->|"Trigger: > 200-1000 client đồng thời<br/>hoặc triển khai ngoài LAN (Internet)"| P2
    P2 -->|"Trigger: Multi-node HA (Active-Active)<br/>& vận hành doanh nghiệp"| P3
```

### 6.1. Pha 1 — Tối ưu hóa ngay tại Tầng LLD (Không đổi HLD, Không phá `FSPProtocol.h`)

| Điều kiện kích hoạt (Trigger) | Điểm tối ưu LLD cụ thể | Ảnh hưởng tới mã nguồn M1 |
| :--- | :--- | :--- |
| Profile thấy tốn CPU ở `malloc`/`free` khi tải đồng thời hàng chục file lớn | **Per-Connection Reusable Buffer:** Thêm 1 vùng đệm `uint8_t rx_buf[FSP_BUFFER_SIZE + 1]` tái sử dụng trong `client_ctx_t` (hoặc slab pool) thay vì `malloc`/`free` từng frame. | Chỉ sửa nội bộ `fsp_packet.c` & `fsp_server.c`; giảm từ ~8.000 lần `malloc`/500MB xuống **1 lần/kết nối**. |
| Triển khai trên mạng WAN hay mất gói SYN | **Non-blocking `connect()` + `poll(timeout_ms)`:** Chuyển `fd` sang `O_NONBLOCK` trong `fsp_connect()`, đợi `POLLOUT` với timeout 3–5s, kiểm `getsockopt(SO_ERROR)`, rồi trả về blocking. | Chỉ sửa nội bộ `fsp_socket.c`; rút thời gian phát hiện server chết từ ~60–120s xuống **≤ 3–5s**. |
| Muốn giảm độ trễ gói điều khiển nhỏ (`PING`, `DIR_PWD`, `CD`) | Bật **`TCP_NODELAY`** (`IPPROTO_TCP`) sau `accept()`/`connect()` kết hợp với `sendmsg(iov[2])` đã có sẵn. | 2 dòng `setsockopt` trong `fsp_socket.c` & `fsp_server.c`. |
| Muốn tăng trần từ 64 lên 200–300 kết nối mà tiết kiệm bộ nhớ ảo | Thiết lập **`pthread_attr_setstacksize(&attr, 512 * 1024)`** (512 KB thay vì mặc định 8 MB trên Linux) và bật IPv4/IPv6 dual-stack (`AF_INET6` + `IPV6_V6ONLY = 0`). | Chỉ sửa `fsp_server.c` và `fsp_socket.c`. |

### 6.2. Pha 2 — Tiến hóa lên Tầng HLD (Khi Vượt Trần Mô hình Hiện tại)

| Điều kiện kích hoạt (Trigger) | Tiến hóa HLD | Tại sao kiến trúc M1 hôm nay giúp bước này rất dễ làm? |
| :--- | :--- | :--- |
| **Bài toán C10K:** Cần phục vụ đồng thời `> 500 – 10.000` kết nối (phần lớn ở trạng thái rỗi/heartbeat) | **Reactor (`epoll` / `io_uring`) + Worker Thread Pool:** 1–N luồng `epoll` đọc byte non-blocking vào ring buffer mỗi `fd`, tách frame hoàn chỉnh rồi đẩy job sang Worker Thread Pool xử lý disk I/O (M2/M3). | Vì M1 **đã tách sẵn Sans-IO `fsp_parse_frames()`**! Luồng `epoll` chỉ cần gọi lại chính `fsp_parse_frames()` mà không phải viết lại logic framing 42B hay CRC32! |
| **Triển khai qua Internet / Mạng không tin cậy** | **Bọc TLS 1.3 (OpenSSL / mbedTLS):** Đưa lớp giao diện `fsp_transport_t` gồm 2 con trỏ hàm `read_fn`/`write_fn` vào ngay dưới `send_exact`/`recv_exact` (`plain_tcp` vs `tls_tcp`). | Tầng `fsp_packet.c`, `fsp_json.c`, `fsp_dispatcher.c`, và toàn bộ M2/M3/M4 phía trên **gần như giữ nguyên 100%**. |
| **Client cần duyệt thư mục mượt mà song song khi đang upload 500 MB** | **Dual-Channel** (kênh Control + kênh Data mượn token chung) hoặc **FSP v3 Multiplexed Streams** (thêm `uint32_t stream_id` vào header phiên bản mới với `magic = 0xAB` để đàm phán ngược). | Cần ADR và đồng thuận cả 4 phân hệ vì liên quan đến phiên bản giao thức mới. |
| **Thư mục có > 5.000 tệp vượt trần frame 128 KB** | **Paginated / Chunked Streaming Responses:** Cho phép `DIR_LIST` và `Manifest` trả nhiều frame liên tiếp với cờ `has_more` / `cursor` thay vì nhét vào 1 frame 128 KB. | Giữ vững trần chống DoS `FSP_BUFFER_SIZE = 128 KB` (`NFR-B2`) nhưng mở khóa quy mô kho không giới hạn. |

### 6.3. Pha 3 — Tiến hóa lên các Tầng trên (Application, Observability & Distributed Systems)

Khi dự án bước từ bài toán mạng LAN 1 máy chủ sang hệ thống sản phẩm thực tế:
1. **Observability (Khả năng quan sát):** Thay `printf("[server] ...")` bằng structured JSON logger (kèm `conn_id`, `event`, `status`, `latency_ms`) và xuất bộ đếm metrics (số kết nối đang hoạt động, tỷ lệ lỗi CRC32, số kết nối bị cắt do `SO_RCVTIMEO`/`SO_SNDTIMEO`, số lần từ chối do `max_clients`).
2. **Storage & Database Evolution (M2/M3):** Thay `users.json`/`permissions.json` (tải toàn bộ vào RAM) bằng **SQLite ở chế độ WAL** (hoặc PostgreSQL), và tách lưu trữ tệp sang Object Storage (MinIO/S3) có hỗ trợ **Resume upload (multipart)** + kiểm toàn vẹn SHA-256 toàn tệp.
3. **Distributed High Availability (Vượt qua Active-Standby):** Tách trạng thái phiên (`fsp_session`) ra khỏi RAM server sang **Redis** (biến `fsp_server` thành **Stateless**), đặt **TCP Load Balancer (HAProxy / Envoy)** phía trước — khi đó nhiều node `fsp_server` chạy song song (**Active-Active**) mà không cần khóa tệp `storage/.fsp_server.lock` nữa!

---

## 7. TÓM TẮT ĐỂ BẢO VỆ ĐỒ ÁN (1-MINUTE EXECUTIVE SUMMARY CHO M1)

> *"Phân hệ **M1 (Network Engine)** cung cấp toàn bộ hạ tầng truyền dẫn C11 thuần POSIX không thư viện mạng ngoài: giao thức nhị phân cố định **42 byte** (`0xAA`, `payload_len` big-endian chặn cứng `128 KB`, `CRC32` bảng tra hằng không data race) kết hợp **Scatter-Gather `sendmsg(iov[2])`** và vòng lặp `send_exact`/`recv_exact` giải quyết triệt để dính gói và phân mảnh TCP; bộ **JSON phẳng + TSV** không cấp phát heap chặn `\u0000`; mô hình **1 thread/client** có trần `64` kết nối, timeout hai chiều `SO_RCVTIMEO`/`SO_SNDTIMEO` 30s, `PING`/`PONG`, tắt êm qua `poll(200ms)` + `atomic_int` + `shutdown()` dưới khóa chống FD Reuse Race; kiến trúc **Event Dispatcher** (SOLID/IoC) tách rời hoàn toàn M2/M3 với stack cleanup **LIFO**; và khóa độc quyền POSIX **`fcntl(F_SETLK)`** chống split-brain tương thích Cold-Standby failover. Toàn bộ 32 bài test riêng của M1 (4 suite CTest) và 17/17 suite toàn hệ thống đạt **100% PASS** sạch trên Release, ASan+UBSan và TSan."*
