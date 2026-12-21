# 🛡️ BỘ QUY CHUẨN KIỂM THỬ THỰC CHIẾN (ADVERSARIAL TESTING & TDD FRAMEWORK)
## DỰ ÁN: CLIENT-SERVER ONLINE FILE SHARING APPLICATION (C11 POSIX SOCKETS)

> **Phạm vi & Tính linh hoạt:**  
> * **Quy trình TDD (viết test trước) là TÙY CHỌN** — thành viên có thể viết test trước hoặc code trước, test sau.  
> * **Chất lượng kiểm thử là BẮT BUỘC 100%** — tuyệt đối không viết test đối phó (`assert(1)`, mock luôn thành công, hay tự viết lại logic cần test trong file test).  
> * **Nguồn sự thật yêu cầu:** [SRS.md](../pdf-document/SRS.md) v3.3 (13 UC, FR-1..FR-7, **28 NFR** = 20 MUST + 8 SHOULD, [ADR-0001](../adrs/0001-nfr-d4-resilience-auto-reconnect-failover.md) & [ADR-0002](../adrs/0002-multi-user-session-cap-and-storage-lock.md)), [NFR-CHECKLIST.md](../uc-details/NFR-CHECKLIST.md) & [AGENTS.md](../../AGENTS.md).  
> * **Cổng tài liệu tự động:** `python3 scripts/check_docs_governance.py` phải báo `PASSED` trước khi mở PR (xem §4 Phase 4).

---

## 1. CHỐNG ẢO TƯỞNG & 4 BẪY CHẾT NGƯỜI TRONG KIỂM THỬ SOCKET C11

| Căn bệnh kiểm thử | Cơ chế gây sai lệch | Hậu quả thực tế | Biện pháp bắt buộc |
| :--- | :--- | :--- | :--- |
| **1. Tautological Testing** *(Test tự xưng)* | Tự gán `expected = 0xAA`, không gọi hàm thật hoặc không chạm vào buffer nhị phân thực tế | Test xanh nhưng framing trên socket thật sai offset hoặc thiếu hàm | **No-Tautology:** Mọi assertion phải kiểm tra dữ liệu thật từ hàm module, đĩa thật, socket thật (`tests/test_util.h`) |
| **2. Happy-Path Monoculture** *(Chỉ test màu hồng)* | Chỉ test chuỗi ngắn 10 byte với 1 client tuần tự | Khi truyền file 500 MB hoặc mạng phân mảnh sẽ dính gói/rách frame và crash | Bắt buộc chạy **Probe 1** (dính/tách gói) và **Probe 4** (sai CRC32 chunk) |
| **3. Memory Corruption Blind Spot** *(Vùng mù bộ nhớ)* | Test chỉ kiểm tra logic đúng mà bỏ qua rò rỉ `malloc`/file descriptor hoặc tràn mảng | Chạy nhiều client đồng thời dẫn tới OOM hoặc `SIGSEGV` | Chạy toàn bộ `ctest` dưới `-fsanitize=address,undefined` (ASan + UBSan) |
| **4. Deceptive Fallback** *(Nuốt lỗi socket)* | `recv()`/`send()` trả về `<= 0` nhưng bỏ qua, ghi dữ liệu rỗng xuống đĩa | Hỏng file gốc, để lại file rác `.part` | **Fail-Closed:** Lỗi I/O hoặc sai CRC32 → đóng socket, hủy phiên, `unlink` file `.part`, trả mã lỗi chuẩn (`401`/`403`/`400`/`500`) |

---

## 2. KIẾN TRÚC TEST 4 TẦNG PHỤC VỤ KIỂM THỬ ĐỘC LẬP

1. **Tầng 1 — Pure Unit Test (Zero-IO / Sans-IO):** Hàm xử lý nhị phân, JSON, kiểm tra quyền `fsp_can_access()` và chuẩn hóa chuỗi đường dẫn nhận buffer/struct C thuần, không gọi `recv`/`send`/`open`.
2. **Tầng 2 — Component Socket/FS Test (`socketpair` & `mkdtemp`):** Giả lập phân mảnh TCP, dính gói và ngắt kết nối giữa chừng bằng `socketpair(AF_UNIX, SOCK_STREAM, 0, sv)` trên thư mục tạm `mkdtemp()`, kèm kiểm tra `CHECK_NO_PART_FILES`.
3. **Tầng 3 — Integration & Concurrency Test (Loopback `port = 0` + TSan):** Khởi chạy `fsp_server_create(0, ...)` trên port động và gọi từ client TCP thật (`fsp_client_api` / `pthread`), kiểm tra sạch race condition dưới `-fsanitize=thread` (`NFR-C3`).
4. **Tầng 4 — Resource & FD Hygiene:** Kiểm tra rò rỉ file descriptor bằng `CHECK_NO_FD_LEAK` (`/proc/self/fd`), chạy `ctest` headless dưới `-fsanitize=address,undefined` (`NFR-G1`), và theo dõi RSS ổn định khi truyền file 500 MB (`NFR-B1` — `FSP_M3_Transfer_Large` = `fsp_test_transfer --large`, đo roundtrip 500 MB giữ RSS `2628 KiB`, ngưỡng tăng < 16 MiB).

> **Quy ước truy vết (`@covers`):** Mỗi hàm `test_*()` cần ghi chú `/* @covers: UCxx, FR-x.y, NFR-xx */` ngay phía trên để đối chiếu nhanh với [UC-CHECKLIST.md](../uc-details/UC-CHECKLIST.md) và [SRS.md](../pdf-document/SRS.md) §9. Quy ước này được **kiểm tra tự động** bởi `scripts/check_docs_governance.py`: mọi UC tick `[x]` ở cột Test của `UC-CHECKLIST.md` và mọi NFR tick `[x]` trong `NFR-CHECKLIST.md` (trừ `NFR-G2`, `NFR-G3`, `NFR-H1` kiểm chứng tĩnh) bắt buộc có ít nhất một thẻ `@covers` tương ứng trong `tests/*.c`, nếu không CI sẽ FAIL.

---

## 3. MA TRẬN 6 PROBE ĐỐI KHÁNG (THE 6 ADVERSARIAL PROBES)

Mỗi tính năng trong dự án phải được bao phủ bởi **6 Probe** sau (tổng hợp từ SRS §9 & `AGENTS.md`):

| Mã Probe | Tên Probe | Tình huống đối kháng | Tiêu chí đạt (Passing Criteria) | Phụ trách |
| :---: | :--- | :--- | :--- | :---: |
| **PROBE-1** | **Dính gói & Tách gói** | Gửi 2 frame liên tiếp trong 1 buffer; hoặc xé 1 frame thành nhiều lần `recv()` rời rạc | `fsp_parse_frames` / `fsp_recv_frame` tách và ghép đúng từng frame 42B + payload + CRC32 (`tests/test_packet.c`) | **M1** |
| **PROBE-2** | **Cô lập Phiên & Token** | Không token, token giả, token đã logout (hoặc hết hạn 30 phút / khóa 5 lần sai — COULD) | Server từ chối ngay với `401 Unauthorized` (`tests/test_auth_permissions.c`) | **M2** |
| **PROBE-3** | **Phân quyền Linux + Sharing Level** | Kiểm tra đủ **bước 0–6** của `fsp_can_access`; file `PRIVATE` bật bit `0666` vẫn từ chối người ngoài | `fsp_can_access()` trả `false`, server trả `403 Forbidden` (`tests/test_auth_permissions.c`) | **M2** |
| **PROBE-4** | **Chunk hỏng & CRC32** | Lật 1 bit bất kỳ trong khối `64 KB` (`FILE_CHUNK`) đang upload | Phát hiện `chunk_crc` không khớp, hủy phiên truyền và xóa sạch file `.part` | **M3** |
| **PROBE-5** | **Vượt Sandbox (Path Traversal)** | Gửi `../../../../etc/passwd`, `cd ../../..`, hoặc symlink thoát khỏi `./storage/server_root` | `vfs_resolve` (`realpath()`) chặn đứng tại biên gốc và trả `403 Forbidden` | **M3** |
| **PROBE-6** | **Đồng thời & An toàn bộ nhớ** | Ít nhất **5 client** `pthread` đồng thời đăng ký, đăng nhập, phân quyền, truyền file | 0 data race, 0 memory leak / UB dưới `ctest` với `-fsanitize=address,undefined` | **Cả nhóm** |

---

## 4. QUY TRÌNH TDD THEO LÁT CẮT DỌC (CONTRACT-FIRST: RED → MIN GREEN → PURPOSEFUL REFACTOR)

Thay thế quy trình 2 cổng cũ (vốn dễ bỏ sót edge case ở RED, over-engineer ở GREEN và thiếu pha Refactor có chủ đích), các module nghiệp vụ/mạng (M1–M3, `fsp_client_api`, `client_net`, Sans-IO `gui_*_logic`; không ép lên code vẽ widget GTK thuần túy) áp dụng chu trình **4 pha khép kín theo từng lát cắt dọc (Vertical Slice)**:

1. **Phase 0 — Contract & Vertical-Slice Micro-Plan (`plan-drift`, < 80 dòng):**
   * Chốt trước **Contract & Invariants** bằng [micro-plan-template.md](templates/micro-plan-template.md): Input/Output & mã trạng thái, **State Transitions** (hợp lệ & bị cấm), **Domain Invariants**, schema lưu trữ/wire (`users.json`, `permissions.json`, VFS, `FSPProtocol.h`), và chia tính năng thành **2–4 Vertical Slices** nhỏ độc lập.
2. **Phase 1 — Vertical-Slice RED & AI Edge-Case Harvest (`adversarial-tdd`):**
   * Thực hiện **từng slice nhỏ** thay vì cố phủ 100% domain ngay từ lần đầu: chỉ sửa `.h`, viết hàm stub trả lỗi mặc định trong `.c` và viết test trong `tests/test_[module].c` theo mẫu [c11_test_template.c](templates/c11_test_template.c) (dựa trên [test_util.h](../../tests/test_util.h), gắn `/* @covers: ... */`).
   * **Bổ sung Edge Case trước khi khóa RED:** Đối chiếu Contract, State Transitions, Invariants và ma trận 6 Probe / Boundary-Fuzz để AI liệt kê thêm các edge case và lỗi nghiệp vụ còn thiếu, gộp vào bộ test đỏ.
   * Biên dịch sạch (`-Wall -Wextra -Wpedantic`) và chạy `ctest` xác nhận **FAIL đúng assertion hành vi (RED)** rồi khóa assertion.
3. **Phase 2 — Minimum GREEN (`adversarial-tdd`):**
   * Giữ nguyên 100% assertion đã khóa; cài đặt mã C11 **đơn giản nhất, ít phức tạp nhất** trong `src/` để xác nhận thiết kế test & contract là đúng và đưa bộ test sang **100% GREEN** (tuyệt đối không tối ưu hóa sớm, không tạo abstraction dư thừa, không viết nhánh đối phó).
4. **Phase 3 — Purposeful REFACTOR: Reviewer & Architect (`tdd-refactor`):**
   * Sau khi nhóm test xanh, Agent **chuyển hoàn toàn sang vai trò Reviewer & Architect** dựa trên **Bộ khung tiêu chuẩn cố định toàn dự án (Nhóm A–F)** tại [.agents/skills/tdd-refactor/references/fsp-standards-framework.md](../../.agents/skills/tdd-refactor/references/fsp-standards-framework.md) *(A: Domain & Protocol · B: Persistence & Metadata · C: Performance, Memory & Concurrency · D: Architecture & Fail-Closed Error Handling · E: Security · F: Adversarial, Stress & Boundary/Fuzz Tests)*.
   * **4 Guardrails bắt buộc:** (1) Đầu vào phải 100% GREEN, (2) Bảo toàn hành vi & khóa assertion, (3) Bước nhỏ an toàn — chạy lại `ctest` sau mỗi bước, (4) Không over-engineering.
   * **Quy trình 5 bước:** Xác nhận baseline GREEN → Đọc diff GREEN + contract/schema → Liệt kê điểm cần sửa theo Checklist A→F trước khi sửa → Áp dụng từng cải thiện & chạy lại test → Nếu lộ ra edge case chưa có test, **không tự ý đổi hành vi** mà ghi vào mục **Đề xuất test bổ sung** để đưa vào vòng **RED** tiếp theo.
   * **Báo cáo bắt buộc sau Refactor:** gồm 3 phần: *Các thay đổi đã thực hiện* (file, vấn đề gốc, lý do tối ưu), *Các điểm đã kiểm tra và đạt chuẩn*, và *Đề xuất test bổ sung (nếu có)*.
5. **Phase 4 — Nghiệm thu CI (`preflight-audit`):**
   * Sau khi hoàn tất Refactor, chạy `clang-format` (v18.1.3, `--dry-run --Werror`), `python3 scripts/check_docs_governance.py` (thêm `--diff-base origin/develop` để nhận cảnh báo code đổi mà tài liệu chưa đổi) và `ctest --output-on-failure` dưới cả `Release`, `-fsanitize=address,undefined` (`NFR-G1`) lẫn `-fsanitize=thread` (`NFR-C3`).
