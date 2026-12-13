# 📋 1-PAGE MICRO-PLAN: [TÊN TÍNH NĂNG / USE CASE]
## DỰ ÁN: CLIENT-SERVER FILE SHARING (C11 POSIX SOCKETS)

> **Kỷ luật:** Toàn bộ bản kế hoạch giữ gọn **DƯỚI 60–80 DÒNG**.
> **Nguyên tắc:** Áp dụng **Contract-First Vertical-Slice TDD (RED → Min GREEN → Purposeful REFACTOR)** cho các module nghiệp vụ/mạng (M1–M3, `fsp_client_api`, `client_net`, Sans-IO `gui_*_logic`).

---

### 1. CHỐT CONTRACT & INVARIANTS (TRƯỚC KHI VIẾT TEST RED)
- **Input / Output & Schema (Wire / Storage):**
  - Chữ ký hàm / sự kiện `FSP_EV_*`, khóa JSON/TSV, mã trả về `fsp_status_t` (`200`/`201`/`400`/`401`/`403`/`404`/`409`/`413`/`500`) hoặc `0`/`-1`.
  - Tác động lưu trữ: `storage/users.json`, `storage/permissions.json`, `fsp_session_t`, `./storage/server_root` (`.tmp` + `rename`, `.part` + `linkat`).
- **State Transitions (Hợp lệ & Bị cấm):**
  - Hợp lệ: `[Trạng thái A -> Trạng thái B]`
  - Bị cấm: `[Sự kiện X ở trạng thái Y -> từ chối 4xx, không làm bẩn trạng thái/đĩa]`
- **Domain Invariants (Bất biến bắt buộc):**
  - [ ] `FSPHeader` (42B) & `FileChunkHeader` (88B) bất biến; Sans-IO seam tách logic thuần khỏi socket/FS/GTK.
  - [ ] VFS Sandbox (`realpath()` + `O_NOFOLLOW`), `fsp_can_access()` (bước 0–7), thứ tự khóa `fsp_vfs_lock -> g_perm_lock -> g_user_lock` (không giữ khóa khi chặn I/O socket).
  - [ ] Bộ đệm cố định 64 KB + CRC32; `goto cleanup` + `CHECK_NO_FD_LEAK` + `CHECK_NO_PART_FILES`.

---

### 2. CHIA LÁT CẮT DỌC (VERTICAL SLICES)
1. **Slice 1 (Core Contract & Happy Flow):** `[Luồng chính + xác nhận schema/output]`
2. **Slice 2 (Authz, Sandbox & Business Errors):** `[401/403/404/409, lỗi nghiệp vụ, từ chối trạng thái sai]`
3. **Slice 3 (Adversarial, Stress & Boundary-Fuzz):** `[CRC hỏng/ngắt kết nối, ≥ 5 client song song, payload/path biên]`

---

### 3. TẬP TIN TÁC ĐỘNG & PHẠM VI `@covers`
- **Header:** `include/[server|client|common]/[module].h` · **Source:** `src/...` · **Test:** `tests/test_[module].c` + `CMakeLists.txt`
- **Phạm vi `@covers`:** `[UCxx, FR-x.y, NFR-xx]` · **Ngoài phạm vi (Flexible / Out-of-Scope):** `[...]`

---

### 4. CHU TRÌNH THỰC THI CHO MỖI SLICE
- **Phase 1 (RED + Edge-Case Harvest):** Sửa `.h` + stub `.c` + viết test cho slice + AI rà bổ sung edge case/lỗi nghiệp vụ → `ctest` FAIL đúng hành vi → khóa assertion.
- **Phase 2 (Minimum GREEN):** Cài đặt mã C11 tối giản nhất để pass bộ test (không over-engineer sớm) → xác nhận 100% GREEN.
- **Phase 3 (Purposeful REFACTOR — `tdd-refactor`):** Chuyển vai trò **Reviewer & Architect**, rà theo Bộ khung tiêu chuẩn cố định **A–F** qua từng bước nhỏ an toàn, xuất **Báo cáo Refactor** và đưa edge case mới phát hiện vào vòng RED kế tiếp.
- **Phase 4 (`preflight-audit`):** `clang-format` 18.1.3 + `ctest` trên `Release`, `ASan+UBSan` và `TSan`.
