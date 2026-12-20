# BẢN THIẾT KẾ PHẦN MỀM (SOFTWARE DESIGN DOCUMENT - SDD)
## Dự án: Ứng dụng chia sẻ file Client-Server qua Socket (Topic 6 — Group 7)

* **Phiên bản:** 2.1 (Đồng bộ [SRS.md](SRS.md) v3.1, 13 Use Case v1.0 & 27 NFR chính thức)
* **Công nghệ:** C11, POSIX TCP socket, `pthread`, GTK 3, CMake
* **Nhóm 7:** Trần Sỹ Nguyên (20235985), Bùi Đức Hiếu (20235931), Vũ Nhật Minh Dương (20235925), Hà Đức Dương (20235923)
* **Tài liệu liên kết:** [UC-CHECKLIST.md](../uc-details/UC-CHECKLIST.md) · [NFR-CHECKLIST.md](../uc-details/NFR-CHECKLIST.md) · [uc-details/](../uc-details/README.md)

> SRS trả lời câu hỏi **"làm gì"**; SDD trả lời **"làm thế nào"**. Mọi mã yêu cầu (`FR-x`, `NFR-A..H`, `UC01`–`UC13`) tham chiếu tới SRS v3.1.

---

## MỤC LỤC
1. [Tổng quan thiết kế](#1-tổng-quan-thiết-kế)
2. [Kiến trúc tổng thể (HLD)](#2-kiến-trúc-tổng-thể-hld)
3. [Giao thức FSP](#3-giao-thức-fsp)
4. [M1 — Tầng mạng & server core](#4-m1--tầng-mạng--server-core-trần-sỹ-nguyên)
5. [M2 — Người dùng, phiên & phân quyền](#5-m2--người-dùng-phiên--phân-quyền-bùi-đức-hiếu)
6. [M3 — Hệ thống file ảo, truyền dữ liệu & tìm kiếm](#6-m3--hệ-thống-file-ảo-truyền-dữ-liệu--tìm-kiếm-vũ-nhật-minh-dương)
7. [M4 — Client GUI & CLI](#7-m4--client-gui--cli-hà-đức-dương)
8. [Chiến lược kiểm thử](#8-chiến-lược-kiểm-thử)
9. [Vấn đề mở cần nhóm quyết định](#9-vấn-đề-mở-cần-nhóm-quyết-định)

---

## 1. TỔNG QUAN THIẾT KẾ

### 1.1 Mục tiêu thiết kế
| Mục tiêu | Quyết định thiết kế tương ứng |
|:---|:---|
| Đáp ứng đủ 7 yêu cầu gốc R1–R7 | Mỗi yêu cầu ↔ một nhóm sự kiện FSP (§3.4) |
| Dễ hiểu, dễ giải thích cho cả nhóm | 1 kết nối TCP / client, 1 thread / client, JSON phẳng cho lệnh |
| Truyền file lớn an toàn bộ nhớ | Bộ đệm cố định 64 KB, file tạm `.part` |
| Không lộ dữ liệu | Mọi handler đi qua `session_lookup` → `vfs_resolve` → `perm_can_access` |
| 4 người làm song song | Hợp đồng chung `FSPProtocol.h` + bảng sự kiện §3.4 được chốt trước |

### 1.2 So sánh với phần mềm tham chiếu (FileZilla)
| | FileZilla (FTP) | Hệ thống này (FSP) |
|:---|:---|:---|
| Kết nối | 1 kết nối điều khiển + 1 kết nối dữ liệu cho mỗi lần truyền | **1 kết nối TCP duy nhất** cho cả lệnh và dữ liệu |
| Định dạng lệnh | Dòng văn bản (`CWD /home\r\n`) | Frame nhị phân 42 byte + payload JSON |
| Dữ liệu file | Byte thô trên kết nối dữ liệu, kết thúc bằng đóng kết nối | Chunk ≤ 64 KB, mỗi chunk có header 88 byte + CRC32 |
| Trạng thái phiên | `cwd` lưu theo kết nối | `cwd` lưu trong phiên, khóa bằng token |

### 1.3 Ma trận Hiện thực hóa 13 UC (v1.0) & 27 NFR Chính thức vào Kiến trúc

#### A. Ánh xạ 13 Use Case chính thức → Sự kiện FSP & Module C11
| UC | Sự kiện FSP | Module / Hàm C11 chủ chốt | NFR trọng tâm của UC |
|:-:|:---|:---|:---|
| `UC01` | `AUTH_REGISTER` | `fsp_user_register`, `fsp_perm_register` *(+ tạo dir `/home/<user>`)* | `NFR-A4, A5, C2, D2, E3, E4, F2, F3` |
| `UC02` | `AUTH_LOGIN` | `fsp_user_verify_login`, `fsp_session_create`, `fsp_client_login` | `NFR-A4, C1, C2, C3, E2, E3, E4, F2, F3` |
| `UC03` | `AUTH_LOGOUT` | `fsp_session_destroy`, `dispatcher_run_cleanups`, `fsp_client_logout` | `NFR-A4, C2, D1, D2, D3, E2` |
| `UC04` | `DIR_LIST` | `vfs_resolve`, `vfs_list`, `fsp_can_access(READ)` | `NFR-A4, B2, B3, E1, E2, F1, F2, F4` |
| `UC05` | `DIR_CHANGE`, `DIR_PWD` | `vfs_resolve`, `fsp_session_set_cwd`, `fsp_client_cd/pwd` | `NFR-A4, B3, E1, E2, F1, F2, F4` |
| `UC06` | `DIR_MKDIR` | `vfs_mkdir`, `fsp_perm_register`, `fsp_client_mkdir` | `NFR-A4, A5, B3, E1, E2, F1–F4` |
| `UC07` | `FS_DELETE`, `FS_RENAME` | `vfs_delete/rename`, `fsp_perm_remove/rename` | `NFR-A4, A5, B3, C2, E1, E2, F1, F2` |
| `UC08` | `FILE_UPLOAD_REQ`, `FILE_CHUNK`, `FILE_UPLOAD_FINISH` | `transfer_upload_*`, `fsp_crc32`, `.part`, `fsp_client_upload_file` | `NFR-A1–A5, B1–B2, C1–C3, D1–D3, E1–E2, F1–F4` |
| `UC09` | `FILE_DOWNLOAD_REQ`, `FILE_CHUNK` | `transfer_send_file`, `fsp_can_access(READ)`, `fsp_client_download_file` | `NFR-A1–A4, B1–B2, C1–C3, D1–D3, E1–E2, F1–F4` |
| `UC10` | `FOLDER_UPLOAD_REQ` (+ `UC08`) | `manifest_build/apply`, `vfs_mkdir`, `fsp_perm_register` | `NFR-A1–A5, B1–B2, C1–C2, D1, E1–E2, F1–F4` |
| `UC11` | `FOLDER_DOWNLOAD_REQ` (+ `UC09`) | `manifest_build` lọc `READ` + `skipped`, `transfer_send_file` | `NFR-A1–A4, B1–B2, C1–C2, D1, E1–E2, F1–F4` |
| `UC12` | `SEARCH_QUERY` (+ include `UC09`) | `search_by_name`, `fsp_can_access(READ)`, max 100 | `NFR-A4, B2–B3, C2, E1–E2, E4, F1–F4` |
| `UC13` | `PERM_GET`, `PERM_SET` | `fsp_can_access(SHARE)`, `fsp_perm_set_recursive`, `grant/revoke` | `NFR-A4, A5, B3, C2–C3, E1–E2, F1–F4` |

#### B. Ánh xạ 27 NFR chính thức → Cơ chế Thiết kế Kỹ thuật
| Nhóm NFR | Mã đã chốt | Cơ chế hiện thực hóa trong kiến trúc SDD |
|:---|:---|:---|
| **A. Toàn vẹn** | `NFR-A1`, `NFR-A2`, `NFR-A3`, `NFR-A4`, `NFR-A5` | `send_exact`/`recv_exact` + header 42B (`A4`); chunk ≤ 64 KB + CRC32 (`A2`); ghi `.part` → `rename()` (`A3`, `A1`); ghi `users.json`/`permissions.json` qua `.tmp + rename()` (`A5`). |
| **B. Bộ nhớ & Phản hồi** | `NFR-B1`, `NFR-B2`, `NFR-B3` | Bộ đệm truyền cố định 64 KB (`B1`); chặn `payload_len > FSP_BUFFER_SIZE` 128 KB (`B2`); `SEARCH_QUERY` giới hạn 100 kết quả, JSON phẳng + TSV (`B3`). |
| **C. Đồng thời** | `NFR-C1`, `NFR-C2`, `NFR-C3` | `1 thread / client` (`pthread_create` + `pthread_detach`) phục vụ ≥ 5 client (`C1`); mutex riêng cho `user`, `session`, `perm` theo thứ tự khóa cố định (`C2`); kiểm tra bằng TSan (`C3`). |
| **D. Tin cậy** | `NFR-D1`, `NFR-D2`, `NFR-D3` | Lỗi socket chạy `dispatcher_run_cleanups()` hủy phiên & `unlink(.part)` (`D1`); `SIGPIPE` `SIG_IGN` + `SO_REUSEADDR` (`D2`); `PING`/`PONG` + `SO_RCVTIMEO = 30s` (`D3`). |
| **E. Bảo mật** | `NFR-E1`, `NFR-E2`, `NFR-E3`, `NFR-E4` | `vfs_resolve()` + `realpath()` (`E1`); `session_validate` (`401`) + 8 bước `fsp_can_access` (`403`) + Zero-Leak search/folder (`E2`); Salted SHA-256 + constant-time (`E3`); lockout 5 lần, TTL 30p, chặn `\u0000` JSON (`E4`). |
| **F. UI/UX GTK 3** | `NFR-F1`, `NFR-F2`, `NFR-F3`, `NFR-F4` | Luồng GTK tách luồng mạng `pthread`, giao tiếp qua hàng đợi + `g_idle_add()` (`F1`); `ERROR_RESP` có trường `"error"` tiếng Việt (`F2`); `gtk_widget_set_sensitive(FALSE)` (`F3`); progress `%` + vùng nhật ký (`F4`). |
| **G. Chất lượng C11** | `NFR-G1`, `NFR-G2`, `NFR-G3` | `ctest` headless dưới ASan + UBSan (`G1`); `-std=c11 -Wall -Wextra -Wpedantic` + `.clang-format` (`G2`); thuần POSIX socket + `pthread` (`G3`). |
| **H. Triển khai** | `NFR-H1`, `NFR-H2` | CMake ≥ 3.16 trên Linux/WSL2 (`H1`); `fsp_client_cli` dùng chung `libfsp_common` + `fsp_client_api` (`H2`). |

---

## 2. KIẾN TRÚC TỔNG THỂ (HLD)

### 2.1 Sơ đồ thành phần

```mermaid
flowchart TB
    subgraph CLIENT["Client GUI (M4)"]
        UI["Luồng GTK<br>gui_login / gui_main / gui_dialogs"]
        CQ["Hàng đợi lệnh<br>mutex + cond"]
        NT["Luồng mạng<br>client_net.c"]
        UI -->|"client_net_post()"| CQ --> NT
        NT -->|"g_idle_add()"| UI
    end

    subgraph COMMON["libfsp_common (M1)"]
        SK["fsp_socket.c<br>send_exact / recv_exact"]
        PK["fsp_packet.c<br>fsp_send_frame / fsp_recv_frame"]
        CRC["fsp_crc32.c"]
        JS["fsp_json.c<br>JSON phẳng"]
    end

    subgraph SERVER["Server"]
        MAIN["server_main.c<br>accept loop"]
        CT["client_thread()<br>1 thread / client"]
        DP["fsp_dispatcher.c"]
        AU["fsp_user.c / fsp_session.c / fsp_sha256.c (M2)"]
        PE["fsp_perm.c (M2)"]
        VF["fsp_vfs.c (M3)"]
        TR["fsp_transfer.c (M3)"]
        SE["fsp_search.c (M3)"]
    end

    NT --> PK
    PK <-->|"TCP :8088"| CT
    MAIN --> CT --> DP
    DP --> AU & VF & TR & SE & PE
    VF & TR & SE --> PE
```

### 2.2 Luồng xử lý một yêu cầu trên server

```mermaid
sequenceDiagram
    participant C as Client
    participant T as client_thread
    participant D as Dispatcher
    participant S as Session (M2)
    participant V as VFS (M3)
    participant P as Permission (M2)

    C->>T: Frame [header 42B][payload JSON]
    T->>T: fsp_recv_frame(): đọc đủ 42B, kiểm tra magic, độ dài, CRC32
    T->>D: dispatcher_handle(ctx, event, payload)
    D->>S: session_lookup(token)
    alt token sai
        S-->>C: ERROR_RESP 401
    end
    D->>V: vfs_resolve(cwd, path)
    alt ra ngoài thư mục gốc
        V-->>C: ERROR_RESP 403
    end
    D->>P: perm_can_access(user, vpath, action)
    alt không có quyền
        P-->>C: ERROR_RESP 403
    end
    D->>V: thực hiện thao tác
    D-->>C: EVENT_RESP 200 + JSON kết quả
```

### 2.3 Mô hình luồng (threading)
| Tiến trình | Luồng | Nhiệm vụ | Đồng bộ |
|:---|:---|:---|:---|
| Server | Luồng chính | `socket → bind → listen → accept` lặp vô hạn | — |
| Server | 1 luồng / client (`pthread_create` + `pthread_detach`) | Đọc frame, gọi dispatcher, gửi phản hồi, phục vụ truyền file | Bảng user, bảng phiên, bảng quyền: mỗi bảng 1 `pthread_mutex_t` |
| Client | Luồng GTK | Vẽ giao diện, nhận thao tác | Chỉ đọc kết quả qua callback `g_idle_add` |
| Client | Luồng mạng | Lấy lệnh từ hàng đợi, gửi/nhận frame, truyền file | Hàng đợi lệnh: `pthread_mutex_t` + `pthread_cond_t` |

> **Giới hạn đã chấp nhận:** mỗi client dùng **một kết nối**, lệnh xử lý **tuần tự**. Trong lúc đang truyền file, lệnh duyệt thư mục phía Remote sẽ chờ tới khi truyền xong (GUI vẫn không treo vì chờ ở luồng mạng). Mở kết nối thứ hai cho truyền file là hướng mở rộng (COULD).

### 2.4 Bố cục lưu trữ
```
storage/server_root/            ← gốc "/" ảo
  home/<username>/...           ← thư mục cá nhân (tạo khi đăng ký)
storage/users.json              ← JSON-lines: id, username, full_name, salt, password_hash, group_id, created_at
storage/permissions.json        ← JSON-lines: path, owner_id, group_id, perm_bits, sharing_level, acl
storage/client_downloads/       ← thư mục tải về mặc định của client
```
File `storage/*.json` ghi theo kiểu **ghi file tạm rồi `rename()`** để không bao giờ bị ghi dở.

### 2.5 Cấu trúc mã nguồn
```
include/common/   FSPProtocol.h  Config.h  fsp_socket.h  fsp_packet.h  fsp_crc32.h  fsp_json.h
include/server/   fsp_dispatcher.h  fsp_user.h  fsp_session.h  fsp_sha256.h  fsp_perm.h
                  fsp_vfs.h  fsp_transfer.h  fsp_search.h
include/client/   client_net.h  gui.h
src/common/       (libfsp_common — dùng chung server, CLI, GUI)
src/server/       server_main.c + các module trên
src/client_cli/   cli_main.c
src/client_gui/   gui_main.c  gui_login.c  gui_dialogs.c  client_net.c
tests/            test_*.c (CTest)
```

---

## 3. GIAO THỨC FSP

### 3.1 Header cố định 42 byte (`FSPHeader`)
| Offset | Trường | Kiểu | Kích thước | Ý nghĩa |
|:-:|:---|:---|:-:|:---|
| 0 | `magic` | `uint8_t` | 1 | Luôn `0xAA`, sai → đóng kết nối |
| 1 | `type` | `uint8_t` | 1 | `EVENT_REQ=1`, `EVENT_RESP=2`, `FILE_CHUNK=3`, `ACK=4`, `ERROR_RESP=5`, `PING=6`, `PONG=7` |
| 2–5 | `payload_len` | `uint32_t` | 4 | Độ dài payload, **big-endian** (`htonl`/`ntohl`) |
| 6–37 | `event` | `char[32]` | 32 | Tên sự kiện, kết thúc `\0`, phần dư đệm `0` |
| 38–41 | `checksum` | `uint32_t` | 4 | CRC32 (IEEE 802.3) của payload, big-endian; `0` nếu không có payload |

**Giới hạn:** `payload_len ≤ BUFFER_SIZE` (128 KB, trong `Config.h`). Lớn hơn → đóng kết nối (chống cấp phát bộ nhớ vô hạn).

### 3.2 Header chunk 88 byte (`FileChunkHeader`)
Đặt ở đầu payload của frame `type = FILE_CHUNK`, theo sau là `chunk_size` byte dữ liệu thô.

| Trường | Kiểu | Kích thước | Ý nghĩa |
|:---|:---|:-:|:---|
| `transfer_id` | `char[64]` | 64 | Mã phiên truyền do server cấp |
| `chunk_index` | `uint64_t` | 8 | Thứ tự chunk, bắt đầu từ 0 |
| `total_chunks` | `uint64_t` | 8 | Tổng số chunk |
| `chunk_size` | `uint32_t` | 4 | Số byte dữ liệu theo sau (≤ 65 536) |
| `chunk_crc` | `uint32_t` | 4 | CRC32 riêng của phần dữ liệu |

Các trường số nguyên trong `FileChunkHeader` cũng gửi dạng **big-endian** (dùng hàm chuyển 64-bit tự viết cho `uint64_t`).

### 3.3 Quy ước payload
* **Yêu cầu (`EVENT_REQ`)**: một object **JSON phẳng** (không lồng, không mảng). Mọi yêu cầu trừ `AUTH_REGISTER`/`AUTH_LOGIN` có trường `"token"`.
* **Phản hồi thành công (`EVENT_RESP`)**: dòng đầu là JSON phẳng có `"status"`. Với phản hồi dạng danh sách, **các dòng tiếp theo** là bản ghi, các trường cách nhau bằng ký tự tab (`\t`). Cách này giúp cả server và client C xử lý danh sách bằng `strtok`, không cần thư viện JSON đầy đủ.
* **Phản hồi lỗi (`ERROR_RESP`)**: `{"status":403,"error":"Bạn không có quyền ghi vào thư mục này"}`.
* Trường `event` của phản hồi **lặp lại tên sự kiện của yêu cầu** để client biết đây là phản hồi cho lệnh nào.

### 3.4 Bảng sự kiện (hợp đồng giữa 4 thành viên)

| Sự kiện | Yêu cầu (JSON phẳng) | Phản hồi thành công | Lỗi có thể | Handler |
|:---|:---|:---|:---|:-:|
| `AUTH_REGISTER` | `username`, `password`, `full_name`? | 201 `{"user_id":N}` | 400, 409, 500 *(403 nếu home thuộc user khác)* | M2 |
| `AUTH_LOGIN` | `username`, `password` | 200 `{"token":"…","home":"/home/an"}` | 400, 401, 409, 500 | M2 |
| `AUTH_LOGOUT` | `token` | 200 (không có trường bổ sung) | 400, 401, 500 | M2 |
| `DIR_PWD` | `token` | 200 `{"path":"/home/an"}` | 401 | M3 |
| `DIR_CHANGE` | `token`, `path` | 200 `{"path":"/home/an/BaoCao"}` | 401, 403, 404 | M3 |
| `DIR_LIST` | `token`, `path`? (mặc định `cwd`) | 200 `{"path":…,"count":N}` + dòng: `name⇥type(f/d)⇥size⇥mtime⇥owner⇥perm(octal)⇥level` | 401, 403, 404 | M3 |
| `DIR_MKDIR` | `token`, `path` | 201 | 401, 403, 409 | M3 |
| `FS_DELETE` | `token`, `path` | 200 | 401, 403, 404, 409 (thư mục không rỗng) | M3 |
| `FS_RENAME` | `token`, `path`, `new_name` | 200 | 401, 403, 404, 409 | M3 |
| `FILE_UPLOAD_REQ` | `token`, `path` (đích, gồm tên file), `size` | 200 `{"transfer_id":…,"chunk_size":65536,"total_chunks":N}` | 401, 403, 409 | M3 |
| *(client → server)* `FILE_CHUNK` | frame `type=3`, payload = `FileChunkHeader` + dữ liệu | *(không phản hồi từng chunk)* | `ERROR_RESP` 400 nếu sai CRC/thứ tự → phiên bị hủy | M3 |
| `FILE_UPLOAD_FINISH` | `token`, `transfer_id` | 201 `{"path":…}` | 400 (thiếu chunk), 401 | M3 |
| `FILE_DOWNLOAD_REQ` | `token`, `path` | 200 `{"transfer_id":…,"size":S,"total_chunks":N}` rồi server gửi liên tiếp N frame `FILE_CHUNK` | 401, 403, 404 | M3 |
| `FOLDER_UPLOAD_REQ` | dòng 1: `token`, `path` (thư mục đích mới); các dòng sau: `d⇥rel/path` hoặc `f⇥rel/path⇥size` | 201 `{"dirs":D}` (server đã tạo các thư mục) — sau đó client upload từng file bằng `FILE_UPLOAD_REQ` | 401, 403, 409 | M3 |
| `FOLDER_DOWNLOAD_REQ` | `token`, `path` | 200 `{"count":N,"skipped":K}` + dòng `d⇥rel/path` / `f⇥rel/path⇥size` (chỉ mục có quyền đọc) — sau đó client tải từng file bằng `FILE_DOWNLOAD_REQ` | 401, 403, 404 | M3 |
| `SEARCH_QUERY` | `token`, `keyword`, `ext`? | 200 `{"count":N}` + dòng `path⇥size⇥owner` (tối đa 100) | 400 (từ khóa rỗng), 401 | M3 |
| `PERM_GET` | `token`, `path` | 200 `{"owner_id":N,"owner":…,"group_id":G,"perm_bits":N,"perm":"0644","sharing_level":0/1/2}` + dòng `username⇥mask` | 400, 401, 403, 404 | M2 |
| `PERM_SET` | `token`, `path`, và các trường tùy chọn: `perm_bits` hoặc `perm`, `level`, `grant_user`+`grant_mask` (1–7), `revoke_user`, `recursive` (`true`/`false`) | 200 (không có trường bổ sung) | 400, 401, 403, 404, 413, 500 | M2 |
| `PING` / `PONG` | frame `type=6/7`, không payload | — | — | M1 |

> `FOLDER_UPLOAD_REQ` là yêu cầu duy nhất có nhiều dòng; dòng đầu vẫn là JSON phẳng. Tất cả tên sự kiện đã có sẵn trong `FSPProtocol.h` — **không cần thêm sự kiện mới**.

### 3.5 Trình tự upload một file (UC08)

```mermaid
sequenceDiagram
    participant C as Client (luồng mạng)
    participant S as Server (client_thread)
    participant D as Đĩa

    C->>S: FILE_UPLOAD_REQ {path, size}
    S->>S: session, vfs_resolve(thư mục cha), can_access(WRITE), file chưa tồn tại
    S->>D: open("<tên>.part")
    S-->>C: 200 {transfer_id, total_chunks}
    loop i = 0 .. N-1
        C->>S: FILE_CHUNK [hdr 88B: id, i, N, size, crc][dữ liệu ≤ 64KB]
        S->>S: id đúng? i đúng thứ tự? crc32(dữ liệu) == chunk_crc?
        alt sai
            S->>D: close + unlink(.part)
            S-->>C: ERROR_RESP 400
        end
        S->>D: write(dữ liệu)
    end
    C->>S: FILE_UPLOAD_FINISH {transfer_id}
    S->>S: đủ N chunk? tổng byte == size?
    S->>D: close, rename(.part → tên thật)
    S->>S: perm_register(path, owner=user, 0644, PRIVATE)
    S-->>C: 201
```

Mất kết nối giữa chừng → `client_thread` thoát vòng lặp, đóng file và `unlink` file `.part` (NFR-4).

---

## 4. M1 — TẦNG MẠNG & SERVER CORE (Trần Sỹ Nguyên)

### 4.1 API `libfsp_common`
```c
/* fsp_socket.h */
int  fsp_listen(uint16_t port, int backlog);           /* trả fd hoặc -1 */
int  fsp_connect(const char *host, uint16_t port);     /* trả fd hoặc -1 */
int  send_exact(int fd, const void *buf, size_t len);  /* 0 = OK, -1 = lỗi/đóng */
int  recv_exact(int fd, void *buf, size_t len);        /* 0 = OK, -1 = lỗi/đóng */

/* fsp_packet.h */
typedef struct {
    uint8_t  type;
    char     event[FSP_EVENT_NAME_MAX_LEN];
    uint32_t payload_len;
    uint8_t *payload;           /* malloc bởi fsp_recv_frame, người gọi free */
} fsp_frame_t;

int  fsp_send_frame(int fd, uint8_t type, const char *event, const void *payload, uint32_t len);
int  fsp_recv_frame(int fd, fsp_frame_t *out);         /* 0 = OK, -1 = phải đóng kết nối */
void fsp_frame_free(fsp_frame_t *f);
int  fsp_parse_frames(const uint8_t *buf, size_t len, /* tách frame từ buffer — dùng cho Probe 1 */
                      fsp_frame_t *out, size_t max_out, size_t *consumed);

/* fsp_crc32.h */
uint32_t fsp_crc32(const void *data, size_t len);
```

### 4.2 Thuật toán `recv_exact` và `fsp_recv_frame`
```
recv_exact(fd, buf, len):
    got = 0
    while got < len:
        n = recv(fd, buf + got, len - got, 0)
        if n > 0:  got += n
        elif n < 0 and errno == EINTR: continue
        else: return -1              # n == 0 (đóng) hoặc lỗi thật
    return 0

fsp_recv_frame(fd, out):
    recv_exact(fd, hdr, 42)                     → lỗi thì return -1
    hdr.magic != 0xAA                           → return -1
    len = ntohl(hdr.payload_len); len > BUFFER_SIZE → return -1
    payload = malloc(len); recv_exact(fd, payload, len)
    fsp_crc32(payload, len) != ntohl(hdr.checksum) → free, return -1
    điền out, return 0
```

### 4.3 Server core
```c
typedef struct {
    int      fd;
    char     token[65];         /* rỗng nếu chưa đăng nhập */
    uint32_t user_id;
    char     cwd[FSP_PATH_MAX];  /* đường dẫn ảo */
    fsp_upload_t upload;        /* trạng thái upload đang dở (M3) */
} client_ctx_t;

typedef int (*fsp_handler_fn)(client_ctx_t *ctx, const fsp_frame_t *req);
int dispatcher_register(const char *event, fsp_handler_fn fn);   /* gọi lúc khởi động */
int dispatcher_handle(client_ctx_t *ctx, const fsp_frame_t *req);
```
* `server_main`: `fsp_listen(8088)` → lặp `accept` → `malloc(client_ctx_t)` → `pthread_create(client_thread)` → `pthread_detach`.
* `client_thread`: lặp `fsp_recv_frame` → nếu `type == PING` trả `PONG`; nếu `FILE_CHUNK` chuyển cho M3; còn lại `dispatcher_handle`. Khi lỗi: hủy upload dở (M3), `session_destroy` (M2), `close(fd)`, `free(ctx)`.
* Bảng dispatcher là mảng tĩnh `{tên, hàm}` (~20 phần tử), tìm tuyến tính bằng `strcmp` — đủ nhanh và dễ hiểu.
* `SO_REUSEADDR` để khởi động lại server ngay; `SIGPIPE` bị bỏ qua (`signal(SIGPIPE, SIG_IGN)`) để `send` vào socket đã đóng trả lỗi thay vì giết tiến trình (`NFR-D2`).
* Bổ sung `setsockopt(SO_RCVTIMEO)` với `FSP_SOCKET_TIMEOUT_S = 30` (`Config.h`) kết hợp `PING`/`PONG` để dọn kết nối treo im lặng (`NFR-D3`).
* Bảng CRC32 khởi tạo **một lần trước khi tạo thread** (hoặc là mảng hằng) để tránh data race.

---

## 5. M2 — NGƯỜI DÙNG, PHIÊN & PHÂN QUYỀN (Bùi Đức Hiếu)

> Module M2 đã hoàn tất port sang C11 tại `include/server/fsp_{user,session,perm,auth_handler}.h` và `src/server/`. Phần này đặc tả chi tiết giao diện và hành vi tương ứng.

### 5.1 Người dùng
* `users.json` (JSON-lines): `id`, `username`, `salt` (32 hex), `password_hash` (64 hex), `full_name`, `group_id`, `created_at`; ghi nguyên tử qua `.tmp` → `fsync` → `rename` dưới khóa `g_user_lock`.
* Đăng ký: kiểm tra `username` `[A-Za-z0-9_]{3,32}`, `password` **6–128 byte** (không phải số ký tự UTF-8), `full_name` tùy chọn tối đa 100 byte. Trùng `username` xét **không phân biệt hoa/thường ASCII** → `409` ([ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md)); khi đăng nhập vẫn phân biệt hoa/thường.
* Sinh salt 16 byte từ `/dev/urandom` → `hash = SHA256(salt_hex ‖ password)` → user đầu tiên có `id = 1` (Admin) → `group_id = id` (nhóm riêng).
* Sau khi lưu user, handler gọi `fsp_vfs_prepare_home()` (M3 tạo `/home/<username>` và gọi `fsp_perm_register`). Nếu `fsp_vfs_prepare_home()` lỗi thì gọi `fsp_user_remove()` để gỡ bản ghi user; thư mục đã kịp tạo trên đĩa có thể còn lại.
* Đăng nhập: so sánh hash thời gian hằng (`fsp_constant_time_memcmp`); sai 5 lần liên tiếp khóa 5 phút (`FSP_LOCKOUT_SECONDS = 300`), đo bằng `CLOCK_MONOTONIC`. Bảng `g_failures` tối đa 1000 mục, mục hết hạn tự bị dọn.

```c
int  fsp_user_register(const char *username, const char *password, const char *full_name, uint32_t *out_id);
int  fsp_user_verify_login(const char *username, const char *password, fsp_user_t *out_user);
bool fsp_user_is_locked_out(const char *username);
int  fsp_user_find_by_id(uint32_t id, fsp_user_t *out_user);
int  fsp_user_find_by_name(const char *username, fsp_user_t *out_user);
int  fsp_user_set_group(uint32_t actor_id, uint32_t user_id, uint32_t group_id); /* Admin, COULD */
int  fsp_user_remove(uint32_t user_id);
```

### 5.2 Phiên
* Token là **UUID v4 (36 ký tự)** (buffer `token[65]` giữ headroom), lưu trong bảng phiên trên RAM (`fsp_session_t`) bảo vệ bằng `g_session_lock`, so khớp thời gian hằng.
* `cwd` **có** trong bảng phiên (`fsp_session_t.cwd`); `client_ctx_t.cwd` là bản sao theo kết nối.
* Giới hạn PA1 tối đa `FSP_MAX_SESSIONS_PER_USER = 8` phiên đồng thời/user ([ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md)): phiên hết hạn được thu hồi trước khi đếm; vượt trần trả `409` (`FSP_SESSION_ERR_LIMIT`); cùng socket đăng nhập lại cùng user thì tự thay slot của chính nó.
* `AUTH_LOGOUT`, `PERM_GET`, `PERM_SET` bắt buộc gửi `token` tường minh khớp `ctx->token`; ràng buộc có hiệu lực khi socket đã gắn token.
* Hủy khi `AUTH_LOGOUT` hoặc khi kết nối đóng (`vfs_disconnect`). TTL 30 phút (`FSP_SESSION_TIMEOUT_S = 1800`) đo bằng `CLOCK_MONOTONIC`.

```c
int fsp_session_create(uint32_t user_id, const char *username, char *out_token, size_t out_size); /* FSP_SESSION_ERR_LIMIT -> 409 */
int fsp_session_validate(const char *token, fsp_session_t *out_session);
int fsp_session_set_cwd(const char *token, const char *cwd);
int fsp_session_destroy(const char *token);
```

### 5.3 Phân quyền
* `permissions.json` (JSON-lines): `path` (ảo), `owner_id`, `group_id`, `perm_bits` (0–0777), `sharing_level` (0/1/2), `acl` dạng `"uid:mask,uid:mask"`; ghi nguyên tử qua `.tmp` → `fsync` → `rename`.
* Đường dẫn của `PERM_*` đi qua `fsp_vfs_normalize_virtual()` theo `cwd` (chỉ xử lý chuỗi), không qua `vfs_resolve`.
* **Chú ý hai bảng mã khác nhau:**
  * `perm_bits` theo kiểu Linux: r = 4, w = 2, s = 1 (ví dụ `OWNER_READ = 0400`).
  * `mask` trong ACL và tham số `access` dùng `fsp_access_t`: `FSP_ACCESS_READ = 1`, `FSP_ACCESS_WRITE = 2`, `FSP_ACCESS_SHARE = 4`.
* Thuật toán `fsp_can_access(user_id, path, access)` — đúng bảng bước 0–7 trong SRS FR-6 *(trong mã, việc user tồn tại được kiểm tra sau bước 1, 2 và 3; kết quả qua mạng không đổi vì handler đã trả `401` trước đó)*:
```
0. không có bản ghi cho path, hoặc user không tồn tại    → DENY
1. user_id == 1 (Admin)                                  → ALLOW
2. user_id == owner: READ/SHARE → ALLOW; WRITE → bit OWNER_WRITE
3. level == PRIVATE                                      → DENY
4. user.group == meta.group và bit GROUP_<access> bật    → ALLOW
5. level == PUBLIC và access == READ                     → ALLOW
6. level == SHARED và acl[user_id] chứa access           → ALLOW
7.                                                       → DENY
```
* `PERM_SET` gọi `fsp_perm_update()`: một lần khóa `g_perm_lock`, một lần ghi đĩa, lỗi thì khôi phục toàn bộ trạng thái trong RAM. Thứ tự khóa: `g_perm_lock` → `g_user_lock`.
* Đệ quy (`recursive=true`, FR-6.4): áp dụng thay đổi cho `path` và các bản ghi hậu duệ (`path + "/"`, `/a-b` **không** phải con của `/a`) mà người gọi có quyền `SHARE` (bỏ qua mục con không có quyền `SHARE`); danh sách chia sẻ (`acl`) của gốc thay thế danh sách của mục con.
* `PERM_SET` nhận `grant_user` / `revoke_user` là **username**; server đổi sang `user_id` bằng `fsp_user_find_by_name` (không tồn tại → `404`). Trần `FSP_MAX_ACL_ENTRIES = 32` người mỗi đường dẫn: người thứ 33 → `413`; cập nhật người đã có vẫn trả `200`.

```c
int  fsp_perm_register(const char *path, uint32_t owner_id, uint16_t perm_bits, fsp_sharing_level_t level);
int  fsp_perm_remove(const char *path);                                    /* gọi khi xóa */
int  fsp_perm_rename(uint32_t actor_id, const char *old_path, const char *new_path);
bool fsp_can_access(uint32_t user_id, const char *path, fsp_access_t access);
int  fsp_perm_get_meta(const char *path, fsp_path_meta_t *out_meta);
int  fsp_perm_update(uint32_t actor_id, const char *path, const fsp_perm_update_req_t *req);
int  fsp_perm_chmod(uint32_t actor_id, const char *path, uint16_t perm_bits);
int  fsp_perm_chown(uint32_t actor_id, const char *path, uint32_t new_owner_id, uint32_t new_group_id);
int  fsp_perm_set_level(uint32_t actor_id, const char *path, fsp_sharing_level_t level);
int  fsp_perm_grant(uint32_t actor_id, const char *path, uint32_t target_user, uint8_t mask);
int  fsp_perm_revoke(uint32_t actor_id, const char *path, uint32_t target_user);
int  fsp_perm_set_recursive(uint32_t actor_id, const char *path, uint16_t perm_bits, fsp_sharing_level_t level, bool recursive);
```

---

## 6. M3 — HỆ THỐNG FILE ẢO, TRUYỀN DỮ LIỆU & TÌM KIẾM (Vũ Nhật Minh Dương)

> Đồng bộ As-Built trên baseline `48b1af8`. Phạm vi M3: FR-2..FR-5; 7 UC thuộc M3 đạt `v1.5 As-Built — 28 NFR`. M4 hợp nhất phiên bản toàn tài liệu ở GATE 1; mục này không xác nhận GATE 1 hoặc kết quả CI toàn nhóm.

### 6.1 Chuẩn hóa đường dẫn & thao tác FD trong sandbox

- [fsp_vfs.c](../../src/server/fsp_vfs.c), [fsp_vfs.h](../../include/server/fsp_vfs.h): `fsp_vfs_normalize_virtual(cwd,input,out_vpath)` chỉ chuẩn hóa **từ vựng**, không truy cập đĩa. Path tuyệt đối bắt đầu lại từ `/`; tương đối ghép với cwd; bỏ `.` và dấu `/` lặp; `..` vượt gốc trả `403`. Rỗng, quá dài (không chứa được trong `FSP_PATH_MAX=512`), ký tự điều khiển trả `400`.
- `vfs_resolve(cwd,input,must_exist,out_vpath,vpath_size,out_realpath,realpath_size)` gọi hàm trên; `realpath()` root, cha và đích để kiểm tra bằng root hoặc bắt đầu root + `/`. Tạo mới cho phép leaf chưa tồn tại, nhưng cha phải tồn tại trong sandbox; root cấu hình sai trả `500`.
- `fsp_vfs_open_parent(vpath,leaf)` đi từ FD root qua từng thành phần bằng `openat(O_DIRECTORY | O_NOFOLLOW)`. Handler dùng `fstatat(AT_SYMLINK_NOFOLLOW)` kiểm tra leaf, từ chối symlink/file đặc biệt và mở đích bằng `O_NOFOLLOW`. Không coi realpath một lần là đủ chống thay symlink.
- Ví dụ: `cd ../../..` từ `/home/an` → `403`, cwd không đổi. `/home/an/../../evil` lại là `/evil` **trong** sandbox, xử lý theo quyền tại đó.
- Thứ tự khóa khi lồng: **`fsp_vfs_lock → g_perm_lock → g_user_lock`**. Metadata/user tự khóa trong API M2. Không giữ VFS khi gửi/nhận socket; FD và buffer được đóng/giải phóng ở mọi nhánh cleanup.

### 6.2 Lệnh kiểu FTP, Zero-Leak & rollback Disk ↔ Metadata

[UC04](../uc-details/UC04-liet-ke-thu-muc.md)–[UC07](../uc-details/UC07-xoa-doi-ten.md) dùng `handle_vfs()`. Token phải hợp lệ và khớp `ctx->token` nếu socket đã gắn token; thiếu/sai trả `401`. Đối tượng/path được resolve trước kiểm tra quyền nên không hứa che sự tồn tại qua mọi mã `403/404`.

| Sự kiện | Hiện thực / wire | Quyền |
| :--- | :--- | :--- |
| `DIR_LIST` | `fdopendir/readdir/fstatat`; bỏ symlink, `.part`, tên có ký tự điều khiển và loại đặc biệt; JSON `status,path,count` + TSV `name,type,size,mtime,owner,perm,level` | READ thư mục và **từng mục con**, thiếu metadata thì bỏ mục |
| `DIR_CHANGE` | Resolve, mở dir nofollow, `fsp_session_set_cwd()`; response `status,path` | READ đích |
| `DIR_PWD` | Resolve/kiểm tra cwd của phiên; response `status,path` (không phải `cwd`) | READ cwd |
| `DIR_MKDIR` | `mkdirat(0755)` rồi `fsp_perm_register(PRIVATE)`; thành công `201` | WRITE cha |
| `FS_DELETE` | Chỉ file thường hoặc dir rỗng; `fsp_perm_remove` trước `unlinkat`; thành công `200` | WRITE đối tượng |
| `FS_RENAME` | Request `token,path,new_name`; basename cùng cha, không ghi đè; `fsp_perm_rename` trước `renameat` | WRITE đối tượng; M2 cập nhật path metadata cây con |

- `DIR_LIST` chỉ xuất mục có READ (PRIVATE + 0666 của user khác vẫn bị lọc). `owner` trên TSV là **username** qua `fsp_user_find_by_id()`, fallback chuỗi ID số nếu không tìm thấy user hoặc username không an toàn; `perm` octal, `level=0/1/2` là PRIVATE/SHARED/PUBLIC. Tràn danh sách trả `413`, không publish một phần.
- `DIR_MKDIR` lưu metadata lỗi thì `unlinkat(AT_REMOVEDIR)` bỏ thư mục vừa tạo; cleanup lỗi trả `500`.
- `FS_DELETE` kiểm tra dir rỗng trước, sao lưu metadata; lỗi DB không xóa đĩa. Unlink lỗi thì `restore_meta()` khôi phục owner/group/ACL/mode/level; rollback lỗi trả `500`.
- `FS_RENAME` đổi metadata cả cây theo ranh giới path; DB lỗi chưa đổi tên đĩa. `renameat()` lỗi thì rename metadata ngược; rollback lỗi trả `500`. Không cập nhật cwd của phiên khác khi rename/delete.
- `fsp_transfer_path_busy()` dùng danh sách reservation dưới khóa VFS để cấm rm/mv tổ tiên của upload đang hoạt động (`409`); kiểm tra cả destination rename. Path upload cuối chưa tồn tại có thể trả `404` ở resolve trước busy.
- Metadata M2 lưu `.tmp → fflush → fsync → fclose → rename`; các hoàn tác trên xử lý lỗi được báo trong tiến trình, không phải giao dịch chống mọi lỗi đĩa/mất điện.

### 6.3 Truyền file

[fsp_transfer.c](../../src/server/fsp_transfer.c) duy trì `fsp_upload_t` cho mỗi kết nối: `id`, token, path, cha, leaf, tên `.part`, owner, size/total/index/received, `parent_fd`, `FILE*` và liên kết reservation. Không dùng struct minh họa khác với nguồn.

- `FILE_UPLOAD_BEGIN`: xác thực, WRITE cha, size không âm; giữ VFS khi resolve/no-overwrite/reserve; `openat(O_CREAT | O_EXCL | O_NOFOLLOW)` tạo `<leaf>.part`. Trả `200` với `transfer_id,chunk_size,total_chunks`. Một upload hoạt động/socket.
- `FILE_CHUNK`: re-check phiên và WRITE cha, kiểm tra ID, index tuần tự, total, size dự kiến ≤ 65536, đúng chiều dài payload và CRC32. Sai → hủy, dọn `.part`, không ACK từng chunk.
- `FILE_UPLOAD_FINISH`: đủ byte/chunk, đúng ID/phiên; re-check WRITE dưới VFS, đóng file, đăng ký metadata `0644 PRIVATE`, **`linkat(.part,leaf)`** publish không ghi đè. Link lỗi → xóa metadata mới; cleanup đóng FD, unlink `.part` và bỏ reservation. Thành công `201,path`; lỗi cleanup báo `500`.
- `FILE_DOWNLOAD_REQ`: resolve/READ, `openat(O_NOFOLLOW | O_NONBLOCK)` và `fstat` chỉ regular file; nhả VFS rồi gửi `200,transfer_id,size,total_chunks`. Trước mỗi chunk re-check phiên/READ, đọc ≤64 KB, tính CRC32, gửi header chunk 88B + dữ liệu; không có frame finish riêng.
- Transfer ID: `fsp_random_hex(16,...)`, hex ASCII zero-padded trong trường protocol. File rỗng có 0 chunk. RAM cho byte file không tăng theo kích thước file; manifest/results có giới hạn riêng. Số đo 500 MB do M1 đồng bộ UC08–09, không suy ra benchmark từ cấu trúc buffer.
- Disconnect/logout/relogin gọi abort để dọn upload. Lỗi cleanup được báo, không hứa luôn dọn thành công khi OS từ chối unlink.

### 6.4 Truyền thư mục

[UC10](../uc-details/UC10-upload-thu-muc.md)–[UC11](../uc-details/UC11-download-thu-muc.md), [fsp_transfer.h](../../include/server/fsp_transfer.h):

- Wire: JSON phẳng dòng đầu `token,path`; manifest TSV `d⇥rel` / `f⇥rel⇥size`, **không** mảng JSON dirs/files. Path root không có dòng TSV riêng. Tối đa 1024 mục; payload FSP ≤128 KB.
- Upload: client `fsp_client_upload_folder()`/`walk_local_dir()` dùng lstat, bỏ symlink; server `manifest_parse()` kiểm tra path tương đối duy nhất, cha trước con, không `.`/`..`/thành phần `.part`, size hợp lệ. `manifest_apply()` resolve root mới, WRITE cha và từng cha thư mục, preflight path/metadata/busy, `mkdirat` + register `0755 PRIVATE`. Lỗi hoàn tác ngược **chỉ** dir/metadata vừa tạo. Thành công `201,dirs` (gồm root); chưa tạo placeholder/metadata file.
- Client sau đó upload từng file qua §6.3. Lỗi pha file chỉ dọn file dở, không rollback các file/dir đã thành công; không reservation toàn batch sau pha manifest.
- Download: `manifest_build()`/`walk_manifest()` duyệt FD nofollow, READ root rồi từng mục. Chỉ xuất mục READ, bỏ symlink/part/loại đặc biệt. Dir bị chặn tăng `skipped` một lần, không duyệt con; các symlink/part bị bỏ không tăng `skipped`.
- Response download: JSON `{"status":200,"count":N,"skipped":K}` + TSV; `skipped` là **số**, không tên/path bị chặn (Zero-Leak). Tràn 1024 mục hoặc vùng TSV `FSP_BUFFER_SIZE-256` → `413`, không gửi một phần. Client tạo dir rồi tải từng UC09; quyền được kiểm tra lại khi tải.

### 6.5 Tìm kiếm

[UC12](../uc-details/UC12-tim-kiem-file.md), [fsp_search.c](../../src/server/fsp_search.c):

- `handle_search()` nhận JSON `token,keyword,ext`; kiểm tra JSON một dòng và binding token/socket. `search_by_name(user_id,keyword,ext,results,limit,out_count)` giữ VFS khi duyệt từ `/`.
- Khớp substring trong **basename**, fold ASCII A–Z, không Unicode case-fold/regex. `keyword` rỗng/ký tự điều khiển → `400`; ext tùy chọn, `pdf`/`.pdf`/`.tar.gz` so suffix đúng ranh giới dấu chấm.
- `fstatat(AT_SYMLINK_NOFOLLOW)` + `openat(O_NOFOLLOW)` bỏ symlink, `.part`, loại đặc biệt và tên có control. Duyệt qua cả cha PRIVATE để phát hiện file con được chia sẻ, không kế thừa/kiểm tra chuỗi cha.
- Chỉ regular file có READ và metadata mới được thêm, tối đa 100 kết quả **sau lọc quyền**. Không đọc nội dung file.
- Nhả VFS trước serialize username và gửi response: JSON `status,count` + TSV `path⇥size⇥owner`. Owner username, fallback ID số nếu không tra được user. Không khớp/không có READ → `count:0` với TSV rỗng; không mảng `results`. Download từ kết quả kiểm tra lại quyền.

### 6.6 Bằng chứng kiểm thử M3

Các liên kết là truy vết test thật hiện có, không thay cho CI trên bản hợp nhất:

- [test_vfs.c](../../tests/test_vfs.c), [test_vfs_commands.c](../../tests/test_vfs_commands.c): chuẩn hóa/control/path boundary, token/READ/WRITE, listing và lỗi DB/đĩa khôi phục metadata.
- [test_transfer.c](../../tests/test_transfer.c): CRC bit-flip, index/length/finish, no-overwrite, busy rm/mv, revoke quyền, cleanup và đồng thời.
- [test_folder_transfer.c](../../tests/test_folder_transfer.c): cây 3 cấp/20 file, manifest TSV/giới hạn, rollback phase-one, `skipped`/Zero-Leak/symlink và 5 client.
- [test_search.c](../../tests/test_search.c): substring/ext, PRIVATE+0666, username wire, giới hạn100, token/framing và 5 client.
- `NFR-C3` là SHOULD: kiểm chứng TSan theo CI; không nâng mức ưu tiên khi đồng bộ tài liệu.

---

## 7. M4 — CLIENT SDK, GUI (GTK 3) & CLI (Hà Đức Dương)

Kiến trúc phía Client tách thành **4 lớp độc lập** (`CMakeLists.txt`) để phần lớn nghiệp vụ, i18n, mạng bất đồng bộ và máy trạng thái UI có thể kiểm thử headless 100% dưới ASan+UBSan và TSan mà không phụ thuộc `libgtk3`:

| Lớp | Thư viện / Binary | File nguồn chính | Vai trò |
| :--- | :--- | :--- | :--- |
| **1. Client SDK & i18n** | `libfsp_client_api.a` | `src/client_api/fsp_client_api.c`, `src/client_api/fsp_i18n.c` | Đóng gói giao thức FSP (21 thao tác mạng), streaming 64 KB + mở `.part` trước `FILE_DOWNLOAD_REQ` (chống desync TCP) + CRC32, kiểm tra fail-closed tràn JSON/đường dẫn & `mode` octal trong `fsp_client_set_perm()` (giữ nguyên `sharing_level` nếu bỏ qua `level`), từ điển song ngữ **EN (mặc định) / VI (tùy chọn)** & định dạng lỗi theo ngữ cảnh (gồm `413` giới hạn 32 user ACL). |
| **2. Luồng mạng & Resilience** | `libfsp_client_net.a` | `src/client_net.c` ([client_net.h](../../include/client/client_net.h)) | Worker `pthread` + hàng đợi FIFO + Keepalive/Reconnect Mode 2 + Active-Standby failover (`NFR-D4`, [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md)). |
| **3. Sans-IO UI Logic** | `libfsp_gui_login_logic.a`, `libfsp_gui_main_logic.a` | `src/client_gui/gui_login_logic.c`, `src/client_gui/gui_main_logic.c` | Kiểm tra hợp lệ form đăng nhập/đăng ký, máy trạng thái khóa `busy` theo `req_id`, hàng đợi truyền tải `%`, chuẩn hóa tham số tìm kiếm & phân quyền — tách hẳn GTK 3 để chạy `FSP_M4_GUI_Login` & `FSP_M4_GUI_Main`. |
| **4. Giao diện GTK 3 & CLI** | `fsp_client_gui`, `fsp_client_cli` | `src/client_gui/gui_main.c`, `gui_login.c`, `gui_dialogs.c`; `src/client_cli/cli_cmd.c`, `cli_main.c` | Desktop GUI 2 ngăn kiểu FileZilla (build có điều kiện qua `pkg-config gtk+-3.0`) và CLI chạy độc lập không cần X11 (`NFR-H2`). |

### 7.1 Mô hình hai luồng & Cơ chế Resilience (`client_net.c` — `NFR-F1`, `NFR-D4`)
```c
typedef enum {
    CMD_CONNECT = 0, CMD_DISCONNECT, CMD_PING,
    CMD_REGISTER, CMD_LOGIN, CMD_LOGOUT,
    CMD_PWD, CMD_LIST, CMD_CD, CMD_MKDIR, CMD_DELETE, CMD_RENAME,
    CMD_UPLOAD, CMD_DOWNLOAD, CMD_UPLOAD_DIR, CMD_DOWNLOAD_DIR,
    CMD_SEARCH, CMD_PERM_GET, CMD_PERM_SET, CMD_PERM_GRANT, CMD_PERM_REVOKE
} client_cmd_type_t;

typedef void (*client_net_dispatch_fn)(client_net_event_t *ev, void *ui_ctx);

client_net_t *client_net_start(client_net_dispatch_fn dispatch_fn, void *ui_ctx);
uint64_t      client_net_post(client_net_t *net, const client_cmd_t *cmd);
void          client_net_stop(client_net_t *net);
void          client_net_event_free(client_net_event_t *ev);
```
* **Luồng UI → Luồng mạng:** UI gọi `client_net_post()` đẩy bản sao `client_cmd_t` (mang `req_id` tăng dần) vào hàng đợi FIFO bảo vệ bằng `pthread_mutex_t` + `pthread_cond_t` (`CLOCK_MONOTONIC`).
* **Luồng mạng → Luồng UI:** Sau khi thực thi qua `fsp_client_api`, worker cấp phát `client_net_event_t` (`CLIENT_EV_RESULT`, `CLIENT_EV_PROGRESS` khi `%` thay đổi, hoặc `CLIENT_EV_CONN_STATE`) và gọi `dispatch_fn`. Ở GTK, `gui_net_dispatch()` chỉ bọc `g_idle_add()` để đẩy về luồng chính GTK, xử lý rồi gọi `client_net_event_free(ev)` và trả `G_SOURCE_REMOVE`.
* **Keepalive, Auto-Reconnect Mode 2 & Failover ([ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md)):**
  * Khi rỗi, worker dùng `pthread_cond_timedwait(CLOCK_MONOTONIC)` gửi `PING`/`PONG` mỗi `10s` (< `SO_RCVTIMEO = 30s` của server).
  * Khi mất kết nối, worker xoay vòng tối đa `FSP_MAX_ENDPOINTS = 4` endpoint (`--backup host:port`), thử lại theo backoff mũ `0.5s → 1s → 2s → 4s` (±15% jitter, tối đa `4` vòng), tự chạy `AUTH_LOGIN` + khôi phục `cwd` (`DIR_CHANGE`, fallback `home`), và **xóa sạch thông tin đăng nhập tạm bằng `secure_zero()`** khi `LOGOUT`, `DISCONNECT`, `401`, cạn retry hoặc `client_net_stop()`.
  * Chỉ lệnh chỉ đọc thuần (`PING`, `PWD`, `LIST`, `CD`, `SEARCH`, `PERM_GET`) được retry tối đa 1 lần sau khi nối lại; mọi lệnh ghi và truyền file/thư mục fail-closed ngay (`status < 0`) để bảo toàn `NFR-A3`.

### 7.2 Cấu trúc giao diện GTK 3 & Đa ngôn ngữ (`fsp_i18n`, SRS §6)
| Màn hình / Hộp thoại | Widget chính & Ràng buộc an toàn UI |
| :--- | :--- |
| **Đăng nhập / Đăng ký** (`gui_login.c`) | `GtkGrid` (Server, Port, Username, Password max 128B), chọn ngôn ngữ `English` / `Tiếng Việt`, nút `[Sign In]` / `[Register]`, `GtkLabel` lỗi định dạng qua `fsp_i18n` (gồm cả `409` giới hạn 8 phiên PA1 và `401` lockout 5 phút). Khóa nút theo `req_id` chống double-submit (`NFR-F3`). |
| **Màn hình chính** (`gui_main.c`) | Khởi động nhận `--lang en|vi` và `--backup host:port`; top-bar hiện `user@host:port \| Remote CWD` + trạng thái reconnect + chuyển đổi `EN ↔ VI` trực tiếp; `GtkPaned` 2 ngăn Local (`opendir`/`readdir` trực tiếp) và Remote (`GtkTreeView`/`GtkListStore`); `COMMAND LOG` (`GtkTextView`); `TRANSFER QUEUE` (`GtkCellRendererProgress`). Tự quay về màn hình đăng nhập khi `401` hoặc cạn reconnect. |
| **Hộp thoại Phân quyền** (`gui_dialogs.c`) | Lưới 3×3 `GtkCheckButton` (`r`/`w`/`s` cho Owner/Group/Others), 3 `GtkRadioButton` (`Private`/`Shared`/`Public`), danh sách `share_list` theo `username` + `[Add]`/`[Remove]` (cắt khoảng trắng đầu/cuối `username` trước khi gửi, sao chép an toàn tránh overlap `perm_target_path`), checkbox đệ quy, `[Save]`/`[Cancel]`. |
| **Hộp thoại Tìm kiếm** (`gui_dialogs.c`) | `GtkEntry` từ khóa + đuôi file, `GtkTreeView` kết quả (`Path`, `Size`, `Owner` dạng `username`), nút `[Download Selected]` gọi trực tiếp `CMD_DOWNLOAD` (`UC09`). |

### 7.3 CLI Client (`fsp_client_cli` — `NFR-H2`)
* Dùng chung `libfsp_client_api` + `libfsp_cli_core` + `libfsp_client_net`, không phụ thuộc GTK/X11; hỗ trợ cờ `--host`, `--port`, `--backup <host:port>` (tối đa 3 backup), `--lang en|vi` (mặc định `en`).
* Đủ **22 lệnh** (`src/client_cli/cli_cmd.c`): `register`, `login`, `logout`, `ping`, `pwd`, `cd`, `ls`, `mkdir`, `rm`, `mv`, `put`, `get`, `putdir`, `getdir`, `find`, `chmod`, `share`, `unshare`, `getperm`, `lang`, `help`, `quit | exit`. `chmod <path> <mode>` bỏ qua `[level]` giữ nguyên `sharing_level` hiện tại; `cd` hiển thị `cli->current_dir` đã chuẩn hóa từ server.

### 7.4 Giới hạn đã biết phía Client (Rà soát Đợt 2 M4)
* **Failover trên CLI (`RT-M4-11`):** `fsp_client_cli` (`cli_main.c`) sử dụng `--backup` để xoay vòng endpoint **tại thời điểm kết nối khởi đầu**; cơ chế tự kết nối lại giữa phiên (Chế độ 2) và Heartbeat chạy trong worker `client_net` của `fsp_client_gui`, không áp dụng cho vòng lặp đồng bộ của CLI.
* **Ngưỡng bộ đệm hiển thị tĩnh phía Client (`RT-M4-12`):** `CMD_LIST` (`client_net.c`) và CLI `ls` giới hạn `256` mục/thư mục; duyệt ngăn Local (`gui_local_list_dir`) và manifest tải thư mục (`fsp_client_download_folder`) giới hạn `1024` mục; bảng `TRANSFER QUEUE` lưu tối đa `GUI_QUEUE_MAX = 64` dòng (tự đẩy dòng hoàn tất cũ nhất). Phù hợp chuẩn kho test `< 1.000` tệp của đồ án.
* **Phạm vi ngăn Local (`RT-M4-13`):** Ngăn Local trên `fsp_client_gui` hỗ trợ duyệt thư mục và Upload (`UC08`, `UC10`), không bao gồm tạo/đổi tên/xóa file cục bộ hay kéo-thả (`FR-7.8` = `COULD`, `NFR-F5` = `OUT-OF-SCOPE`).
* **Tranh chấp PA1 khi Primary tắt đột ngột (`RT-M4-14`):** Nếu một kết nối cũ half-open trên Primary vẫn chiếm đủ trần `8` phiên PA1 (`409 Conflict`), worker Mode 2 tiếp tục thử theo backoff cho đến khi slot cũ hết timeout `30s` hoặc cạn retry (báo mất kết nối để người dùng đăng nhập lại).
* **Đồng bộ trạng thái đóng & đăng xuất (`RT-M4-06`, `RT-M4-07`):** Cờ dừng `fsp_gui_app_t.closing` dùng `atomic_bool` (`<stdatomic.h>`) giữa luồng GTK và luồng `client_net`; khi đăng xuất hoặc hết phiên `401`, `gui_main_state_reset_pending()` xóa sạch `req_id` đang chờ để phản hồi trễ không bật hộp thoại lỗi đè lên màn hình đăng nhập; mật khẩu tạm trong `gui_login_state_t` và `client_net_post()` luôn được xóa bằng `secure_zero()`.

---

## 8. CHIẾN LƯỢC KIỂM THỬ & CỔNG CI

| Mức kiểm thử | Nội dung thực tế trên `HEAD` | Công cụ / Mục tiêu CTest |
| :--- | :--- | :--- |
| **Unit & Contract** | Hợp đồng 42B/88B, đóng/mở frame, JSON phẳng + `\u0000`, SHA-256, `can_access` 0–7, `fsp_perm_update`, `vfs_resolve`, parser TSV, Sans-IO GUI logic & `fsp_i18n` | `FSP_Protocol_Contract`, `FSP_Probe1_Packet`, `FSP_Json`, `FSP_Probe5_VFS`, `FSP_M4_GUI_Main` |
| **Tích hợp Loopback** | Server thật trên cổng động (`port = 0`) + socket TCP thật, fault-injection `client_net` Mode 2/failover, `fork()` kiểm thử khóa `storage/.fsp_server.lock` | `FSP_M2_Auth_Permissions`, `FSP_Network_Core_Integration`, `FSP_M3_VFS_Commands`, `FSP_Probe4_Transfer`, `FSP_M3_Folder_Transfer`, `FSP_M3_Search`, `FSP_M4_Client_API`, `FSP_M4_Client_CLI`, `FSP_M4_Client_Net`, `FSP_M4_GUI_Login` |
| **Đồng thời & File lớn** | ≥ 5 client tranh chấp đa luồng (`pthread_barrier_t`, `SIGPIPE` ignore) & truyền 500 MB giữ bộ nhớ O(1) | `FSP_M4_Concurrency_Probe6`, `FSP_M3_Transfer_Large` *(17/17 CTest trong `CMakeLists.txt`)* |
| **Bộ nhớ, Race & Governance** | ASan + UBSan (`NFR-G1`), TSan (`NFR-C3`, bọc `setarch x86_64 -R` trên WSL2), `clang-format 18.1.3 --dry-run --Werror`, kiểm tra tài liệu & `@covers` | `.github/workflows/ci.yml` + `scripts/check_docs_governance.py` + `CHECK_NO_FD_LEAK` / `CHECK_NO_PART_FILES` |

**Ánh xạ 6 Probe bắt buộc → bài test CTest thực tế:**

| Probe | Target CTest / File test | Kiểm chứng cốt lõi (`@covers`) |
|:-:|:---|:---|
| 1 | `FSP_Probe1_Packet` (`tests/test_packet.c`) & `FSP_Network_Core_Integration` | 2 frame dính trong 1 buffer tách đúng; 1 frame gửi từng mảnh ghép đúng (`NFR-A4`). |
| 2 | `FSP_M2_Auth_Permissions` (`tests/test_auth_permissions.c`) | Không token, token giả, token hết TTL/đã logout, token đánh tráo giữa 2 socket (`ctx->token`) → `401`; vượt trần 8 phiên PA1 → `409` (`NFR-E2`). |
| 3 | `FSP_M2_Auth_Permissions` & `FSP_M4_Client_API` | Đủ 8 bước `0–7` của `fsp_can_access()`; `PRIVATE` + `0666` vẫn `403`; đệ quy `SHARE` không chạm `/a-b` và không leo thang tệp của user khác; ACL thứ 33 trả `413`. |
| 4 | `FSP_Probe4_Transfer` (`tests/test_transfer.c`) & `FSP_M4_Client_API` | Lật 1 bit trong chunk 64 KB → bắt sai CRC32, hủy phiên truyền, `CHECK_NO_PART_FILES` xác nhận sạch `.part` (`NFR-A2`, `NFR-A3`). |
| 5 | `FSP_Probe5_VFS` (`tests/test_vfs.c`), `FSP_M3_VFS_Commands`, `FSP_M2_Auth_Permissions` | `../../../../etc/passwd`, `cd ../../..`, symlink thoát `./storage/server_root`, traversal trong `PERM_*` & manifest `rel_path` → `403` (`NFR-E1`). |
| 6 | `FSP_M4_Concurrency_Probe6` (`tests/test_concurrency.c`), `FSP_M3_Transfer_Large` + toàn bộ 17 suite dưới ASan+UBSan & TSan | ≥ 5 client đồng thời tranh chấp đăng ký/upload/`rm`/`mv`/quyền, 0 leak, 0 UB, 0 data race, 500 MB O(1) RSS (`NFR-C1`, `NFR-C3`, `NFR-G1`). |

---

## 9. CÁC QUYẾT ĐỊNH KIẾN TRÚC ĐÃ CHỐT (ĐÓNG CÁC VẤN ĐỀ MỞ)

Toàn bộ các vấn đề mở từ giai đoạn thiết kế đầu (v2.1) đã được cả nhóm thống nhất, hiện thực hóa trên `develop` và kiểm chứng qua CTest:

| # | Vấn đề mở ban đầu | Quyết định đã chốt & Hiện thực trên `HEAD` | Tài liệu căn cứ |
|:-:|:---|:---|:---|
| 1 | `FSP_DEFAULT_DIR_PERM = 0755` trong `FSPProtocol.h` bật bit `s` cho Nhóm | **Giữ nguyên `0755` để bảo toàn hợp đồng `FSPProtocol.h` bất biến**; an toàn thực tế được bảo vệ bởi 2 lớp: thư mục mới luôn có mức `PRIVATE` (Bước 3 bỏ qua mọi bit Nhóm) và mỗi user mặc định thuộc nhóm riêng `group_id = user_id` (chỉ Admin mới ghép nhóm chung). | `FSPProtocol.h`, `fsp_user.c`, `fsp_perm.c` |
| 2 | Định dạng danh sách "JSON dòng đầu + TSV các dòng sau" (§3.3) | **Đã chốt và thống nhất 100%** cho `DIR_LIST`, `SEARCH_QUERY`, `FOLDER_UPLOAD_REQ`/`FOLDER_DOWNLOAD_REQ` Manifest và `PERM_GET` (`share_list`: `username\tmask`), kèm cột `owner` dạng `username` trên cả `DIR_LIST` lẫn `SEARCH_QUERY`. | `fsp_vfs.c`, `fsp_search.c`, `fsp_auth_handler.c`, `fsp_client_api.c` |
| 3 | Dư thừa C++ / hằng `THREAD_POOL_SIZE` cũ trong `Config.h` | **Đã chuyển đổi hoàn toàn sang C11 thuần** (`CMAKE_C_STANDARD 11`, `CMAKE_C_EXTENSIONS OFF`), CRC32 nằm tại `src/common/fsp_crc32.c`, server dùng `1 thread / client` giới hạn `FSP_MAX_CLIENTS = 64`. | `CMakeLists.txt`, `include/common/Config.h`, `fsp_server.c` |
| 4 | Một kết nối TCP tuần tự (§2.3) & độ chịu lỗi khi rớt mạng | **Giữ 1 kết nối TCP / client** và bổ sung `NFR-D4` (Heartbeat `PING`/`PONG` 10s, Auto-Reconnect Mode 2, Active-Standby `--backup` failover, `RTO ≤ 5s`, `RPO = 0`). | [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) |
| 5 | Rủi ro multi-user (nhiều tab cùng tài khoản, NTFS hoa/thường, split-brain `storage/`) | **Đã chốt theo PA1 & gia cố 4 lát cắt:** trần `FSP_MAX_SESSIONS_PER_USER = 8` (`409` + self-slot replace), ràng buộc `ctx->token`, cấm trùng username hoa/thường, `fsp_vfs_normalize_virtual()`, `fsp_perm_update()` nguyên tử + chặn leo thang `SHARE` + ACL `413`, và khóa `storage/.fsp_server.lock` bằng POSIX `fcntl(F_SETLK)`. | [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md) |
