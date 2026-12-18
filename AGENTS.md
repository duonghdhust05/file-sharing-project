# 🤖 AGENTS.MD: HƯỚNG DẪN DÀNH CHO AI AGENTS & DEVELOPERS
## DỰ ÁN: CLIENT-SERVER ONLINE FILE SHARING APPLICATION (TOPIC 6 - GROUP 7)

> **Mục đích:** Tài liệu này quy định cách làm việc, nguyên tắc viết mã, chuẩn kiểm thử và ranh giới an toàn cho mọi AI Coding Agent (Cursor, Claude, Copilot, Gemini, ChatGPT...) và 4 thành viên trong dự án.
> **Nguyên tắc tối cao:** Developer là người quyết định (Lead / Gatekeeper). Agent là cộng sự thi công có kiểm soát: không tự ý vượt phạm vi, không sinh code rác, không tạo test đối phó.
> **Nguồn sự thật duy nhất về yêu cầu:** [docs/pdf-document/SRS.md](docs/pdf-document/SRS.md) v3.2. Nếu tài liệu khác mâu thuẫn với SRS, **SRS thắng**.

---

## 1. BỐI CẢNH DỰ ÁN & PHÂN CÔNG

* **Đề tài:** Topic 6 — Ứng dụng chia sẻ file client-server bằng lập trình socket. Phần mềm tham chiếu: **FileZilla** (xem SRS §1.4).
* **Phạm vi:** đồ án môn học, hoàn thành trong **2 tuần**. Ưu tiên theo MoSCoW trong SRS: làm hết **MUST** trước, chỉ làm **COULD** khi MUST đã xong và có test.
* **Công nghệ:** **C11**, POSIX TCP socket (`<sys/socket.h>`), `pthread`, GTK 3, CMake 3.16+. Server & client chạy trên Linux/WSL.
* **Giao thức:** FSP — header cố định **42 byte**, `FileChunkHeader` cố định **88 byte** ([include/common/FSPProtocol.h](include/common/FSPProtocol.h)).
* **Phân công:**
  * **Trần Sỹ Nguyên (M1 - 20235985)** — `feat/m1-network-engine`: socket, `send_exact`/`recv_exact`, frame 42 byte + CRC32, server 1 thread/client, dispatcher, PING/PONG.
  * **Bùi Đức Hiếu (M2 - 20235931)** — `feat/m2-auth-permissions`: đăng ký/đăng nhập (salted SHA-256), phiên (token), phân quyền `can_access` (SRS FR-6), `PERM_GET`/`PERM_SET`.
  * **Vũ Nhật Minh Dương (M3 - 20235925)** — `feat/m3-filesystem-transfer`: VFS + chặn path traversal, lệnh kiểu FTP, truyền file 64 KB, truyền thư mục (manifest), tìm kiếm lọc theo quyền.
  * **Hà Đức Dương (M4 - 20235923)** — `feat/m4-gui-client`: GUI GTK (luồng GTK + luồng mạng qua `g_idle_add`), CLI client để test, tích hợp.

---

## 2. NGUYÊN TẮC "CẤM TUYỆT ĐỐI" (ZERO-TOLERANCE RULES)

1. ⛔ **CẤM THƯ VIỆN MẠNG CẤP CAO**
   * Không dùng Boost.Asio, libcurl, libuv, POCO, ZeroMQ, socket.io hay tương tự.
   * Mã mạng chỉ dùng `<sys/socket.h>`, `<netinet/in.h>`, `<arpa/inet.h>`, `<pthread.h>`.
2. ⛔ **CẤM TEST GIẢ / TEST ĐỐI PHÓ**
   * Không viết `assert(1)`, không mock hàm luôn trả về thành công, không tự viết lại logic cần test bên trong file test rồi so sánh với chính nó.
   * Mọi assertion phải kiểm tra **dữ liệu thật**: byte nhận được, file trên đĩa, CRC32 tính thật, mã trạng thái do **hàm thật của module** trả về.
3. ⛔ **CẤM PHÁ HỢP ĐỒNG GIAO THỨC (`FSPProtocol.h`)**
   * `FSPHeader` đúng **42 byte**, `FileChunkHeader` đúng **88 byte**, bảo vệ bằng `#pragma pack(1)` / `__attribute__((packed))` và `_Static_assert`.
   * Không thêm/bớt/đổi trường, đổi giá trị hằng hoặc tên sự kiện nếu chưa có sự đồng ý của **cả 4 thành viên**.
4. ⛔ **CẤM NUỐT LỖI (FAIL-CLOSED)**
   * `recv()`/`send()` trả về `<= 0` (trừ `EINTR` được thử lại) → đóng kết nối, giải phóng phiên và tài nguyên.
   * Chunk sai CRC32 → hủy phiên truyền, xóa file `.part`, trả lỗi. Không âm thầm bỏ qua.
   * Không có quyền / token sai → trả `403` / `401`. Không có nhánh "tạm bỏ qua kiểm tra quyền".
5. ⛔ **CẤM VƯỢT SANDBOX (PATH TRAVERSAL)**
   * Mọi đường dẫn từ client là đường dẫn ảo; server chuẩn hóa (`realpath()` trên đường dẫn đã tồn tại hoặc thư mục cha) và kiểm tra tiền tố với `./storage/server_root`.
   * Không bao giờ truy cập ra ngoài `./storage/server_root`.
6. ⛔ **CẤM PHÌNH PHẠM VI (SCOPE CREEP)**
   * Không thêm tính năng, thư viện, tầng kiến trúc ngoài SRS (ví dụ: web client, TLS, thread pool, regex search, resume) khi các mục MUST chưa xong.
   * Không đưa vào tài liệu các con số/khẳng định chưa được đo hoặc kiểm chứng.

---

## 3. CHUẨN KIỂM THỬ (TESTING STANDARDS)

> TDD (viết test trước) là **tùy chọn**. Nhưng **chất lượng test là bắt buộc 100%** — xem [docs/TDD/README.md](docs/TDD/README.md).

Mỗi tính năng phải được bao phủ bởi **6 Probe** sau (chi tiết: [docs/TDD/README.md](docs/TDD/README.md)):

| Probe | Nội dung | Phụ trách |
|:-:|:---|:-:|
| 1 | **Dính gói / tách gói:** 2 frame trong 1 buffer tách đúng; 1 frame đến thành nhiều mảnh ghép đúng | M1 |
| 2 | **Phiên:** không token, token giả, token đã logout → `401` | M2 |
| 3 | **Phân quyền:** mỗi bước 0–7 của `can_access` có test; file `PRIVATE` có bit `0666` vẫn từ chối người khác (`403`) | M2 |
| 4 | **Chunk hỏng:** lật 1 bit trong chunk → phát hiện sai CRC32, không còn file `.part` | M3 |
| 5 | **Path traversal:** `../../../../etc/passwd`, `cd ../../..` không thoát khỏi `/` ảo | M3 |
| 6 | **Bộ nhớ & đồng thời:** test chạy sạch dưới ASan + UBSan và TSan (`NFR-C3`); ≥ 5 client đồng thời hoạt động đúng | Cả nhóm |

Kiểm thử end-to-end bắt buộc trước demo: bảng truy vết SRS §9.
* **Quy ước truy vết (`@covers`):** Mỗi hàm `test_*()` gắn comment `/* @covers: UCxx, FR-x.y, NFR-xx */` để đối chiếu trực tiếp với [docs/uc-details/UC-CHECKLIST.md](docs/uc-details/UC-CHECKLIST.md) và [docs/uc-details/NFR-CHECKLIST.md](docs/uc-details/NFR-CHECKLIST.md).
* **FD & `.part` Hygiene:** Dùng `CHECK_NO_FD_LEAK` và `CHECK_NO_PART_FILES` trong [tests/test_util.h](tests/test_util.h) cho các test thao tác socket/file.

---

## 4. QUY TRÌNH LÀM VIỆC CỦA AGENT

1. **Xác định module & nhánh** (M1–M4) trước khi sinh mã; chỉ sửa file thuộc phạm vi đó, trừ khi được yêu cầu tích hợp.
2. **Đối chiếu SRS** (mã FR/NFR, mức ưu tiên). Nếu yêu cầu của thành viên vượt SRS → hỏi lại trước khi làm.
3. **Contract-First Vertical-Slice TDD (RED → Min GREEN → REFACTOR):** Với tính năng nghiệp vụ/mạng (M2, M3, tích hợp `fsp_client_api`, bỏ qua code vẽ widget GTK thuần túy), áp dụng chu trình 4 bước lặp theo từng lát cắt dọc nhỏ:
   * `plan-drift` (Phase 0): rà `HEAD`, Call-Graph, chốt **Contract & Invariants** (I/O, state transitions, bất biến, schema lưu trữ/wire) & chia **Vertical Slices** (< 80 dòng).
   * `adversarial-tdd` (Phase 1–2): **RED** theo từng slice + AI rà bổ sung edge case/lỗi nghiệp vụ → **Minimum GREEN** tối giản (tránh over-engineer sớm).
   * `tdd-refactor` (Phase 3): chuyển hoàn toàn sang vai trò **Reviewer & Architect** dựa trên **Bộ khung tiêu chuẩn cố định A–F**, giữ test luôn GREEN qua các bước nhỏ an toàn, xuất **Báo cáo Refactor** và chuyển các edge case mới phát hiện sang vòng RED tiếp theo.
   * `preflight-audit` (Phase 4): kiểm chứng CI (`clang-format` 18.1.3, Release, ASan+UBSan, TSan).
4. **C11 sạch:**
   * Quyền sở hữu con trỏ rõ ràng; mọi nhánh lỗi (`goto cleanup`) giải phóng `malloc` và đóng `fd`/`FILE*`.
   * Truyền file bằng **bộ đệm cố định 64 KB**, không đọc cả file vào RAM.
   * Dữ liệu dùng chung giữa các thread bảo vệ bằng `pthread_mutex_t` theo thứ tự cố định **`fsp_vfs_lock` → `g_perm_lock` → `g_user_lock`** (không bao giờ giữ `fsp_vfs_lock` khi chặn I/O socket).
   * Dùng `snprintf`/`memcpy` có kiểm tra độ dài; kiểm tra `payload_len` trước khi cấp phát/đọc.
5. **Giải thích được:** mã sinh ra phải đủ đơn giản để thành viên phụ trách tự giải thích trước giảng viên (xem [docs/archive/LEARNING-ROADMAP.md](docs/archive/LEARNING-ROADMAP.md)). Tránh kỹ thuật "khoe" không cần thiết.
6. **Format & build:** tuân thủ `.clang-format`; cập nhật `CMakeLists.txt` khi thêm file nguồn/test.

---

## 5. LỆNH THƯỜNG DÙNG

```bash
# 1. Format code & kiểm tra Living Docs Governance:
find include src tests -type f \( -name "*.h" -o -name "*.c" \) -exec clang-format -i {} +
python3 scripts/check_docs_governance.py

# 2. Build & chạy test:
cmake -B build -S .
cmake --build build --parallel
cd build && ctest --output-on-failure

# 3. Kiểm tra bộ nhớ (ASan + UBSan) & Data Race (TSan) trên Linux / WSL:
cmake -B build-asan -S . -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all -g"
cmake --build build-asan --parallel
ctest --test-dir build-asan --output-on-failure

cmake -B build-tsan -S . -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=thread -g -O1"
cmake --build build-tsan --parallel
ctest --test-dir build-tsan --output-on-failure
```

---

## 6. TÀI LIỆU CẦN ĐỐI CHIẾU
* 📄 **SRS (yêu cầu — nguồn sự thật):** [docs/pdf-document/SRS.md](docs/pdf-document/SRS.md)
* 🎓 **Lộ trình kiến thức & kế hoạch 2 tuần:** [docs/archive/LEARNING-ROADMAP.md](docs/archive/LEARNING-ROADMAP.md)
* 📘 **SDD (thiết kế):** [docs/pdf-document/SDD.md](docs/pdf-document/SDD.md)
* 📋 **WBS (phân công & checklist):** [docs/WBS.md](docs/WBS.md)
* ✅ **Checklist Use Case & NFR:** [docs/uc-details/UC-CHECKLIST.md](docs/uc-details/UC-CHECKLIST.md) · [docs/uc-details/NFR-CHECKLIST.md](docs/uc-details/NFR-CHECKLIST.md) · [docs/uc-details/](docs/uc-details/README.md)
* 🚀 **CI/CD:** [docs/archive/CICD.md](docs/archive/CICD.md)
* 🛡️ **Chuẩn kiểm thử:** [docs/TDD/README.md](docs/TDD/README.md)
* ⚙️ **Hợp đồng giao thức:** [include/common/FSPProtocol.h](include/common/FSPProtocol.h)

---

## 7. SKILLS & AGENTS WORKSPACE (`.agents/` — TẢI THEO NHU CẦU)

| Skill / Agent | Khi nào sử dụng |
| :--- | :--- |
| `.agents/skills/plan-drift/SKILL.md` | Phase 0: rà `HEAD`, Call-Graph, chốt Contract/Invariants/State Transitions & chia Vertical Slice Micro-Plan (< 80 dòng) |
| `.agents/skills/adversarial-tdd/SKILL.md` | Phase 1–2: RED theo từng Vertical Slice + AI Edge-Case Harvest (`references/c11-probes.md`) → Minimum GREEN không over-engineer |
| `.agents/skills/tdd-refactor/SKILL.md` | Phase 3 & Repo Audit: vai trò **Reviewer & Architect**, 4 Guardrails, Bộ khung tiêu chuẩn cố định A–F (`references/fsp-standards-framework.md`), Báo cáo Refactor |
| `.agents/skills/preflight-audit/SKILL.md` | Phase 4 (sau `tdd-refactor`): chạy `clang-format` 18.1.3, `Release`, `ASan+UBSan`, `TSan` & đối chiếu diff trước khi commit/PR |
| `.agents/skills/build-fix/SKILL.md` | Sửa lỗi biên dịch `-Wall -Wextra -Wpedantic`, CMake, pthread/GTK3, ASan/UBSan/TSan từng bước tối thiểu |
| `.agents/skills/code-review/SKILL.md` | Review diff local hoặc PR dựa trên Bộ khung tiêu chuẩn cố định A–F: bảo mật, fail-closed, persistence & chống test ảo |
| `.agents/skills/pr/SKILL.md` | Tạo PR từ nhánh `feat/m1..m4-*` kèm phạm vi `@covers` và trạng thái kiểm chứng CI |
| `.agents/skills/session-checkout/SKILL.md` | Cuối phiên: lưu checkpoint nhánh (gồm cả test RED đề xuất còn tồn) vào `.scratch/checkpoints/` và xuất Daily Report |
| `.agents/skills/error-handling/SKILL.md` | Mẫu xử lý lỗi C11 (`goto cleanup`, `send_exact`/`recv_exact`, `EINTR`, `fsp_status_t`, thứ tự khóa mutex, xóa `.part`) |
| `.agents/skills/architecture-decision-records/SKILL.md` | Ghi nhận quyết định kiến trúc quan trọng vào `docs/adrs/` |
| `.agents/skills/living-docs-governance/SKILL.md` | Giữ `SRS.md`, `SDD.md`, `WBS.md`, `UC-CHECKLIST.md` đồng bộ với `HEAD` |
| `.agents/skills/context-budget/SKILL.md` | Rà soát độ gọn của `AGENTS.md` và `.agents/` tránh phình ngữ cảnh |
| `.agents/skills/strategic-compact/SKILL.md` | Gợi ý thời điểm chạy `/compact` tại ranh giới pha (`plan-drift` / `Min GREEN` / `tdd-refactor`) |
| `.agents/agents/code-architect.md`, `code-explorer.md` | Chuyên gia khảo sát call-chain/lock/cleanup (`code-explorer`) và thiết kế Contract/Slice hoặc rà soát Refactor (`code-architect`) |

