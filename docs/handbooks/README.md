# 📚 BỘ SỔ TAY KỸ THUẬT 4 THÀNH VIÊN (ENGINEERING HANDBOOKS — M1 ĐẾN M4)
## Dự án: Ứng dụng Chia sẻ File Client–Server qua Socket (FSP — Topic 6, Group 7)

> **Mục tiêu cốt lõi:** Giúp cả 4 thành viên **thực sự hiểu từ gốc đến ngọn** (không học vẹt) toàn bộ dự án **FSP (C11 / POSIX Raw TCP Sockets / `pthread` / GTK 3)** — từ bài toán ban đầu, khảo sát hệ thống thị trường, kiến thức nền tảng từng tầng, quyết định kiến trúc HLD, cho tới triển khai & tối ưu LLD, kết quả đã kiểm chứng và lộ trình tiến hóa trong tương lai.
>
> **Tuân thủ Living Docs Governance:** Bộ sổ tay này **không nhân bản** các tài liệu chuẩn (SSOT). Mọi đặc tả yêu cầu gốc tham chiếu trực tiếp về [SRS.md](../pdf-document/SRS.md) và thiết kế chuẩn tham chiếu về [SDD.md](../pdf-document/SDD.md).

---

## 1. CẤU TRÚC BỘ TÀI LIỆU (2 TÀI LIỆU CHUNG + 3 SỔ TAY RIÊNG MỖI THÀNH VIÊN)

```mermaid
flowchart TB
    subgraph COMMON["BỘ TÀI LIỆU CHUNG (Bắt buộc cho cả 4 thành viên)"]
        C1["Tài liệu chung #1: SRS (SSOT)<br/>docs/pdf-document/SRS.md<br/>Bài toán · Actors · 13 UC · FR/NFR"]
        C2["Tài liệu chung #2: Onboarding, Setup & Usage<br/>docs/handbooks/common/onboarding-setup-guide.md<br/>Lộ trình đọc · Thị trường · Tech Stack · Setup · Config"]
    end

    subgraph MEMBERS["4 BỘ SỔ TAY CHUYÊN SÂU — MỖI PHÂN HỆ 3 TRỤ CỘT (01 Core -> 02 HLD -> 03 LLD)"]
        M1["M1 — Trần Sỹ Nguyên<br/>Network Engine<br/>(Socket · 42B Frame · CRC32 · JSON · Dispatcher · Server)"]
        M2["M2 — Bùi Đức Hiếu<br/>Auth, Session & Permissions<br/>(SHA-256 · Lockout · UUID v4 · PA1 · 7-Step ACL)"]
        M3["M3 — Vũ Nhật Minh Dương<br/>VFS, Transfer & Search<br/>(Sandbox O_NOFOLLOW · 64KB .part/linkat · Manifest · Search)"]
        M4["M4 — Hà Đức Dương<br/>Client SDK, GTK 3 GUI & CLI<br/>(SDK 23 ops · i18n · client_net Mode 2 · Sans-IO · GTK/CLI)"]
    end

    C1 --> C2
    C2 --> M1 & M2 & M3 & M4
```

---

## 2. HAI BỘ TÀI LIỆU CHUNG (DÀNH CHO CẢ 4 THÀNH VIÊN)

| STT | Bộ tài liệu chung | Tệp đích | Mục đích chính |
| :-: | :--- | :--- | :--- |
| **1** | **Đặc tả Yêu cầu Phần mềm (SRS — SSOT)** | [docs/pdf-document/SRS.md](../pdf-document/SRS.md) *(v3.4)* | Nguồn sự thật duy nhất về 7 yêu cầu gốc (R1–R7), phần mềm tham chiếu FileZilla, 2 Tác nhân (`Guest`/`User`), 13 Use Case (`UC01`–`UC13`), `FR-1`..`FR-7`, 28 NFR (20 MUST + 8 SHOULD) & Ma trận truy vết. |
| **2** | **Hướng dẫn Đọc tài liệu, Thị trường, Setup, Config & Sử dụng** | [common/onboarding-setup-guide.md](common/onboarding-setup-guide.md) | Giúp người mới bắt đầu từ con số 0: cách đọc hệ thống `docs/`, so sánh sản phẩm thị trường (FileZilla, Google Drive, FTP/SFTP), nắm bản chất Tech Stack C11/POSIX/GTK 3, cài đặt môi trường Linux/WSL2, build 4 cổng CI (`clang-format`/`Release`/`ASan`/`TSan`), tra cứu cấu hình & chạy sản phẩm thực tế. |

---

## 3. BỘ SỔ TAY CHUYÊN SÂU THEO TỪNG THÀNH VIÊN (M1 → M4 — ĐÃ HOÀN THIỆN 12/12 TÀI LIỆU)

Mỗi thành viên có **3 tài liệu cốt lõi** được thiết kế theo thang tư duy tăng dần:

1. **`01-domain-core-knowledge.md` (Domain Core Knowledge):** Làm chủ kiến thức cốt lõi từng tầng từ thấp đến cao (Low → High), gắn chặt với mã nguồn, bảng tra cứu cấu hình & câu hỏi tự kiểm tra.
2. **`02-high-level-design.md` (High-Level Design):** Bộ sơ đồ trực quan (Component, Sequence, State Machine), phân tích quyết định kiến trúc từ ý tưởng đơn giản/ngây thơ đến thiết kế thực tế kèm ví dụ hệ thống trên thị trường.
3. **`03-low-level-design.md` (Low-Level Design):** Cấu trúc dữ liệu & bố cục bộ nhớ, luồng E2E trọn vẹn (Happy Path + mọi nhánh Error/Exception), tối ưu & đơn giản hóa code bằng hiểu biết sâu về Tech Stack, Design Patterns, SOLID (trong C11), Contract-First TDD, kết quả đã kiểm chứng, giới hạn kỹ thuật và lộ trình tiến hóa (LLD → HLD → tầng cao hơn).

| Phân hệ | Thành viên (MSSV) | Trạng thái | 01 — Domain Core Knowledge | 02 — High-Level Design | 03 — Low-Level Design |
| :---: | :--- | :---: | :--- | :--- | :--- |
| **M1** | **Trần Sỹ Nguyên** (`20235985`)<br>*Domain: Network Engine* | ✅ **Sẵn sàng** | [01-domain-core-knowledge.md](m1-network-engine/01-domain-core-knowledge.md) | [02-high-level-design.md](m1-network-engine/02-high-level-design.md) | [03-low-level-design.md](m1-network-engine/03-low-level-design.md) |
| **M2** | **Bùi Đức Hiếu** (`20235931`)<br>*Domain: Auth, Session & Permissions* | ✅ **Sẵn sàng** | [01-domain-core-knowledge.md](m2-auth-permissions/01-domain-core-knowledge.md) | [02-high-level-design.md](m2-auth-permissions/02-high-level-design.md) | [03-low-level-design.md](m2-auth-permissions/03-low-level-design.md) |
| **M3** | **Vũ Nhật Minh Dương** (`20235925`)<br>*Domain: VFS, Transfer & Search* | ✅ **Sẵn sàng** | [01-domain-core-knowledge.md](m3-filesystem-transfer/01-domain-core-knowledge.md) | [02-high-level-design.md](m3-filesystem-transfer/02-high-level-design.md) | [03-low-level-design.md](m3-filesystem-transfer/03-low-level-design.md) |
| **M4** | **Hà Đức Dương** (`20235923`)<br>*Domain: Client SDK, GTK 3 GUI & CLI* | ✅ **Sẵn sàng** | [01-domain-core-knowledge.md](m4-gui-client/01-domain-core-knowledge.md) | [02-high-level-design.md](m4-gui-client/02-high-level-design.md) | [03-low-level-design.md](m4-gui-client/03-low-level-design.md) |

---

## 4. CÁCH SỬ DỤNG BỘ SỔ TAY ĐỂ HỌC SÂU & BẢO VỆ ĐỒ ÁN

1. **Bước 1 (Chung — 1 buổi):** Đọc [SRS.md](../pdf-document/SRS.md) và [onboarding-setup-guide.md](common/onboarding-setup-guide.md), tự build và chạy thử 17/17 CTest + Demo An–Bình–Chi trên máy mình.
2. **Bước 2 (Chuyên sâu — 1 đến 2 ngày):** Đọc tuần tự 3 tài liệu `01 → 02 → 03` của phân hệ mình phụ trách, **vừa đọc vừa mở song song các tệp `.h`/`.c` và `tests/` được dẫn chiếu**.
3. **Bước 3 (Thực hành chỉnh sửa & kiểm chứng):** Thử tự thay đổi 1 cấu hình nhỏ theo bảng Cookbook ở cuối file `01-domain-core-knowledge.md`, build lại và chạy `ctest` dưới `Release`, `ASan+UBSan`, `TSan` để kiểm nghiệm trực tiếp hiểu biết của mình.
4. **Bước 4 (Ôn vấn đáp chéo):** Đọc thêm tài liệu `02-high-level-design.md` của 3 thành viên còn lại (đặc biệt là ranh giới khóa `fsp_vfs_lock -> g_perm_lock -> g_user_lock` và luồng M4 ↔ M1 ↔ M2 ↔ M3) rồi luyện chạy theo [CHECKPOINT-DEMO-GUIDE.md](../CHECKPOINT-DEMO-GUIDE.md).
