# Phase 5 --- IPC & Frame Transport

**Trạng thái:** Có Unix socket và `SCM_RIGHTS` cơ bản; chưa hoàn thiện
protocol hardening, GJS integration và frame release lifecycle.

## Mục tiêu cần đạt

Cung cấp giao thức daemon ↔ GNOME extension ổn định để gửi control
command, trạng thái playback và frame DMA-BUF FD. Protocol phải có
framing, validation, timeout/cancellation, ownership rõ và xử lý
disconnect.

## Những gì đã có

-   Unix domain socket.
-   `sendmsg`/`recvmsg` và `SCM_RIGHTS`.
-   Message structure trong `native/common/ipc_protocol.hpp/.cpp`.
-   Các test IPC cơ bản.
-   Có C++ daemon xử lý request.

## Thiếu sót cần khắc phục

### 1. Wire format phụ thuộc layout struct

Memcpy raw struct trực tiếp lên socket có thể phụ thuộc padding,
alignment, compiler và endianness. Cùng máy/cùng build có thể chạy nhưng
khó bảo trì và khó versioning.

**Cần làm:** định nghĩa wire header rõ ràng: magic, protocol version,
message type, payload length, flags, request/frame ID. Serialize từng
trường với kiểu kích thước cố định.

### 2. Ancillary data validation chưa đủ

`recvmsg()` phải kiểm tra `MSG_CTRUNC`, cmsg length hợp lệ, số FD tối đa
và số FD đúng theo message type. Phải đóng tất cả FD nhận được nếu
message invalid hoặc handler từ chối.

### 3. `FRAME_RELEASE` chưa hoàn tất

Nếu release message là no-op, producer không có tín hiệu chắc chắn để
tái sử dụng buffer. Đây là lỗ hổng ownership, không chỉ là thiếu tối ưu.

**Cần làm:** map frame/buffer ID sang slot; chỉ release slot khi
consumer xác nhận đã hoàn tất sử dụng theo synchronization contract.

### 4. Chưa có GJS IPC client trong đường chạy thực tế

C++ server/client test không chứng minh GJS có thể nhận FD và tích hợp
vào Clutter. Cần xác nhận API GLib/GJS cụ thể hỗ trợ Unix FD passing và
ancillary data.

### 5. Socket path và security

Daemon đang dùng path mặc định `/tmp/gwe-daemon.sock` và unlink trước
bind. Điều này có thể xóa nhầm file hoặc gây xung đột nếu daemon khác
đang chạy.

**Cần làm:** dùng `$XDG_RUNTIME_DIR`, kiểm tra file tồn tại là socket và
thuộc user hiện tại trước khi xử lý; đặt permission chặt; xử lý
already-running; cân nhắc `SO_PEERCRED`.

### 6. Blocking và disconnect

`sendmsg()` blocking có thể giữ worker; `stop()` join worker có thể treo
nếu peer không đọc. Cần cơ chế cancellation, timeout hoặc non-blocking
I/O và shutdown socket để đánh thức thread.

## Hướng hoàn thiện

1.  Chốt protocol v1 với framing/versioning.
2.  Định nghĩa message type và số FD hợp lệ cho từng message.
3.  Harden `recvmsg` ancillary parsing và cleanup.
4.  Implement `FRAME_RELEASE` với buffer state machine.
5.  Chuyển socket path sang runtime directory và kiểm tra peer.
6.  Thêm timeout/cancellation/disconnect handling.
7.  Tạo GJS client thử nghiệm thực tế.
8.  Fuzz hoặc test malformed header, truncated control message, extra
    FD, peer disconnect.

## Acceptance criteria

-   [ ] Protocol có magic/version/length/type và validation.
-   [ ] Không phụ thuộc raw C++ struct layout.
-   [ ] Mọi FD được close đúng trên cả success và error path.
-   [ ] `MSG_CTRUNC` và ancillary malformed bị từ chối an toàn.
-   [ ] Message type quy định chính xác FD count.
-   [ ] `FRAME_RELEASE` giải phóng đúng slot và không release nhầm
    frame.
-   [ ] Peer disconnect không làm daemon/extension treo.
-   [ ] Daemon stop có thể đánh thức I/O đang chờ.
-   [ ] Socket path an toàn trong `$XDG_RUNTIME_DIR`.
-   [ ] Có test GJS ↔ daemon cho command, frame FD và disconnect.

## Chưa cần tối ưu

Chưa cần benchmark IPC latency hoặc thay socket bằng shared-memory ring.
Unix socket + FD passing là đủ để hoàn thiện phiên bản đầu nếu protocol
và lifetime đúng.
