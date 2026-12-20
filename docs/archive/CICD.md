# TÀI LIỆU THIẾT KẾ CI/CD CHUẨN CÔNG NGHIỆP (CI/CD PIPELINE DESIGN)
## DỰ ÁN: CLIENT-SERVER ONLINE FILE SHARING (FSP - GROUP 7)

> **Trạng thái:** Đồng bộ theo `.github/workflows/ci.yml` trên `develop`, [SRS.md](../pdf-document/SRS.md) v3.3 (**28 NFR** = 20 MUST + 8 SHOULD) và cổng [`scripts/check_docs_governance.py`](../../scripts/check_docs_governance.py) (Wave 1 — M1).

**Mục tiêu:** Thiết lập quy trình Tích hợp Liên tục (CI) và Phân phối Liên tục (CD) tự động hóa 100%, bảo đảm chất lượng mã nguồn **C (C11)**, ngăn chặn lỗi bộ nhớ (buffer overflow, memory leak, data race) và tự động đóng gói sản phẩm phát hành.

---

## 1. BỐI CẢNH & THÁCH THỨC ĐẶC THÙ CỦA LẬP TRÌNH HỆ THỐNG MẠNG TRONG C

Trong đồ án **Lập trình Mạng Hệ thống bằng C (POSIX Socket & `pthread`)**, có 4 thách thức kỹ thuật sống còn mà pipeline CI/CD phải kiểm soát:

1. **Quản lý Bộ nhớ Thủ công trong C (Manual Memory Management)**:
   * Lập trình raw socket trong C thao tác trực tiếp trên mảng byte (`uint8_t buffer[]`), cấp phát động (`malloc`/`calloc`/`free`) và ép kiểu gói tin (`__attribute__((packed))`).
   * Lỗi tràn bộ đệm (Buffer Overflow), rò rỉ bộ nhớ (Memory Leak), hay đọc vùng nhớ đã giải phóng (Use-After-Free) rất khó phát hiện bằng mắt thường.
2. **An toàn Đa luồng (`pthread` Concurrency & Race Conditions)**:
   * Server phục vụ đồng thời nhiều client qua `pthread` (1 thread / client), truy cập đồng thời vào bảng Session, Permission và VFS. Dữ liệu dùng chung bắt buộc phải được bảo vệ bằng `pthread_mutex_t`.
3. **Xung đột Định dạng Code ("Formatting Wars")**:
   * 4 thành viên sử dụng các môi trường biên tập khác nhau. Nếu không có chuẩn format tự động (`.clang-format`), các file merge sẽ bị xung đột dòng.
4. **Phá vỡ Hợp đồng Giao thức (Protocol Regression)**:
   * Nếu một thành viên vô tình thay đổi kích thước `FSPHeader` (vượt quá 42 bytes) hoặc làm sai lệch thuật toán CRC32 / SHA-256, toàn bộ giao tiếp giữa Server và Client sẽ sụp đổ.

---

## 2. KIẾN TRÚC PIPELINE CI/CD (PIPELINE ARCHITECTURE)

Hệ sinh thái CI/CD được xây dựng bằng **GitHub Actions** với mô hình 3 tầng phòng thủ:

```
                  [ THÀNH VIÊN TẠO PULL REQUEST / PUSH CODE ]
                                      |
                                      v
+-----------------------------------------------------------------------------+
| TẦNG 1: ĐỊNH DẠNG & LIVING DOCS GOVERNANCE (job code-formatting)            |
| • clang-format GHIM 18.1.3 (pip install clang-format==18.1.3)               |
|   find include src tests ... -exec clang-format --dry-run --Werror {} +     |
| • python3 scripts/check_docs_governance.py                                  |
|   - Vai trò tài liệu chuẩn duy nhất (SRS/SDD/WBS/checklist/UC)              |
|   - Link Markdown tương đối hợp lệ (root, docs/, .agents/)                  |
|   - UC/NFR tick [x] phải có @covers trong tests/*.c                         |
|   - AGENTS.md khớp header 42 byte / chunk 88 byte; NFR-G3 cấm thư viện mạng |
| • Mục đích: Từ chối ngay nếu format sai hoặc tài liệu lệch mã nguồn         |
+-----------------------------------------------------------------------------+
                                      | (Passed)
                                      v
+-----------------------------------------------------------------------------+
| TẦNG 2: BUILD & SANITIZERS (job build-and-test, needs: code-formatting)      |
| • Matrix ubuntu-latest × [Release, Debug (ASan+UBSan), TSan]                 |
| • Công cụ kiểm tra an toàn (Linux Debug):                                    |
|   - AddressSanitizer (ASan) + UBSan: Phát hiện Buffer Overflow, Leak, UB      |
|   - ThreadSanitizer (TSan - NFR-C3): Phát hiện Data Race đa luồng pthread   |
| • Automated Test Suite (CTest):                                             |
|   - Kiểm tra _Static_assert sizeof(FSPHeader) == 42 bytes, Chunk == 88 bytes|
|   - Kiểm tra tính toán CRC32 IEEE 802.3 & FIPS 180-4 SHA-256                |
|   - Kiểm tra 6 Adversarial Probes (Sticky packets, Auth, POSIX+ACL, VFS)    |
|   - FSP_M3_Transfer_Large: roundtrip 500 MB, RSS O(1) (NFR-A1, NFR-B1)      |
|   - Timeout SO_RCVTIMEO/SO_SNDTIMEO 30s, trần 64 client, khóa split-brain  |
+-----------------------------------------------------------------------------+
                                      | (Passed)
                                      v
+-----------------------------------------------------------------------------+
| TẦNG 3: TỰ ĐỘNG ĐÓNG GÓI & PHÁT HÀNH (CONTINUOUS DELIVERY - RELEASE)       |
| • Điều kiện kích hoạt: Push Git Tag (vd: v1.0.0, v2.0.0)                    |
| • Tự động biên dịch bản tối ưu Release và đóng gói binary                   |
| • Tự động tạo GitHub Release và đính kèm gói thực thi                       |
+-----------------------------------------------------------------------------+
```

---

## 3. CÁC TẬP TIN CẤU HÌNH TRONG DỰ ÁN

| File | Đường dẫn | Chức năng |
| :--- | :--- | :--- |
| **Code Style** | `.clang-format` | Chuẩn hóa thụt dòng 4 spaces, Column limit 100 |
| **CI Workflow** | `.github/workflows/ci.yml` | Kích hoạt khi push `main`/`develop`/`feat/**` và khi mở PR vào `main`/`develop`; chạy Format check + Governance, Build, Sanitizers và CTest |
| **Docs Governance** | `scripts/check_docs_governance.py` | Cổng tài liệu sống: vai trò canonical, link, truy vết `@covers`, hằng giao thức & `NFR-G3` (tùy chọn `--diff-base origin/develop` để cảnh báo code đổi mà docs chưa đổi) |
| **CD Workflow** | `.github/workflows/release.yml` | Tự động đóng gói nhị phân khi gắn tag phiên bản `v*.*.*` |
| **Unit Test Suite** | `tests/` | Kiểm tra header 42B/88B, CRC32, Sticky Packets, Auth & Permission Matrix |
| **CMake Integration** | `CMakeLists.txt` | Cấu hình `enable_testing()` và các mục tiêu kiểm thử CTest |

---

## 4. HƯỚNG DẪN DÀNH CHO CÁC THÀNH VIÊN TRƯỚC KHI PUSH CODE

### Bước 1: Format code tự động (đúng bản 18.1.3 như CI)
```bash
pip install clang-format==18.1.3
find include src tests -type f \( -name "*.h" -o -name "*.c" \) -exec clang-format -i {} +
```

### Bước 1b: Cổng tài liệu sống (bắt buộc trước mọi PR vào `develop`)
```bash
python3 scripts/check_docs_governance.py --diff-base origin/develop
# Kỳ vọng: "Living Docs Governance Check PASSED (canonical roles, links, @covers, NFR-G3)."
```
> Nhánh `docs/**` không tự chạy CI khi push; CI chỉ chạy khi mở PR vào `develop`, nên phải chạy bước này cục bộ trước.

### Bước 2: Biên dịch và chạy CTest kèm ASan/UBSan và TSan
```bash
# 1. AddressSanitizer + UndefinedBehaviorSanitizer (NFR-G1)
cmake -B build-asan -S . -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all -g"
cmake --build build-asan --parallel
ctest --test-dir build-asan --output-on-failure

# 2. ThreadSanitizer (NFR-C3)
cmake -B build-tsan -S . -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=thread -g -O1"
cmake --build build-tsan --parallel
ctest --test-dir build-tsan --output-on-failure
```
Chỉ khi governance báo **PASSED** và toàn bộ `ctest` báo **100% tests passed** (Release, ASan+UBSan, TSan; gồm `FSP_M3_Transfer_Large`), thành viên mới thực hiện `git push`.
