# ADR-0001: Chính thức hóa NFR-D4 — Client Keepalive, Auto-Reconnect (Mode 2) & Active-Standby Failover

* **Trạng thái:** Accepted
* **Ngày:** 2026-12-14
* **Liên quan:** [SRS.md](../pdf-document/SRS.md) §5.2–5.3 · [NFR-CHECKLIST.md](../uc-details/NFR-CHECKLIST.md) · [FSPProtocol.h](../../include/common/FSPProtocol.h)

## Bối cảnh
* Trước đây `NFR-D4` (*Auto-reconnect, Multi-server failover, Uptime 99.9%*) nằm trong danh sách loại bỏ do thiếu mô hình đo kiểm phù hợp đồ án C11/POSIX và lo ngại phát sinh phân tán phức tạp.
* Thực tế [client_net.c](../../src/client_net.c) chỉ ngủ vô hạn ở `pthread_cond_wait()` mà không gửi `PING` định kỳ, khiến phiên GUI nhàn rỗi > 30s bị server cắt bởi `SO_RCVTIMEO` (`NFR-D3`).
* Giao thức [FSPProtocol.h](../../include/common/FSPProtocol.h) (header 42B / chunk 88B) bị khóa cứng không được thay đổi; phiên server lưu trong RAM và hủy ngay khi đóng TCP (`NFR-D1`).

## Quyết định (Option A + Chế độ 2)
Đưa **`NFR-D4`** lên mức **🟡 SHOULD chính thức** (nâng tổng NFR từ `27 -> 28 = 20 MUST + 8 SHOULD`) trong đúng kiến trúc C11/POSIX với 4 trụ cột:
1. **Client Heartbeat (`PING`/`PONG`):** `worker_main` dùng `pthread_cond_timedwait(CLOCK_MONOTONIC)` mặc định `10s` (< `30s` `SO_RCVTIMEO`) và thoát tức thì khi `client_net_stop()`.
2. **Bounded Exponential Backoff + Jitter (±15%):** Tối đa `4` vòng (`0.5s -> 1s -> 2s -> 4s`, chặn tổng ngân sách `<= 10s`), hỗ trợ `SO_RCVTIMEO`/`SO_SNDTIMEO` phía client.
3. **Active-Standby Endpoint Failover (`--backup host:port`, tối đa 4 endpoint):** Xoay vòng sang endpoint dự phòng cùng trỏ vào `storage/` bền vững (nhờ `fsync` + atomic `.tmp -> rename` ở `NFR-A5b`), đạt **`RPO = 0`** cho dữ liệu đã commit và **`RTO <= 5s`** trên LAN/loopback.
4. **Chế độ 2 — Seamless Re-Auth + CWD Restore:** Giữ thông tin đăng nhập tạm trong RAM riêng của worker `client_net`, tự chạy `AUTH_LOGIN` + `DIR_CHANGE(saved_cwd)` (fallback `home` nếu thư mục đã xóa), **xóa trắng bắt buộc bằng `secure_zero()` (`volatile`)** trên `LOGOUT`/`DISCONNECT`/`401`/cạn retry/`stop`.

## Các phương án bị loại bỏ
* **SLA 99.9%/năm & Active-Active Multi-Master Replication:** Không đo kiểm được trong đồ án 2 tuần và gây rủi ro split-brain trên file JSON/VFS — giữ nguyên ngoài phạm vi tại `SRS §5.3`.
* **Auto-retry lệnh ghi/truyền file hoặc retry khi `401`:** Bị cấm tuyệt đối để bảo toàn `NFR-A3` (không hỏng file/trùng ghi, xóa `.part`, không resume) và chống tự kích hoạt khóa tài khoản 5 lần `NFR-E4`.

## Hệ quả & Kiểm chứng
* **Không đổi 1 byte nào** trong `FSPProtocol.h`; không thêm thư viện ngoài.
* Chỉ lệnh chỉ đọc thuần (`PING`, `PWD`, `LIST`, `CD`, `SEARCH`, `PERM_GET`) được retry tối đa 1 lần sau khi nối lại; mọi lệnh ghi/truyền file fail-closed ngay (`status < 0`).
* Kiểm chứng tự động bằng fault-injection loopback thật trong [test_client_net.c](../../tests/test_client_net.c) và [test_gui_main.c](../../tests/test_gui_main.c) dưới Release + GTK 3, ASan+UBSan và TSan.
