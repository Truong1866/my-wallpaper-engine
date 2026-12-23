# Phase 3.5 --- End-to-End Native Rendering Integration

**Trạng thái:** Chưa hoàn thành; đây là phase còn thiếu quan trọng nhất
trước khi có thể coi kiến trúc native engine đã hoạt động.

## Vì sao cần phase này

Hiện repository có các mảnh riêng: - C++ daemon/GStreamer; - DMA-BUF
frame representation và Unix socket/SCM_RIGHTS; - EGL importer; - GNOME
`GweDmaBufContent`; - GJS extension legacy.

Nhưng `extension.js` vẫn đi theo đường MPV/FFmpeg và các module
wallpaper cũ. Chưa có bằng chứng GJS kết nối daemon, nhận frame FD, cập
nhật `GweDmaBufContent` và gắn vào actor đang hiển thị wallpaper.

Vì vậy các prototype chưa tạo thành một ứng dụng native end-to-end.

## Mục tiêu

Một video chạy được trên **một màn hình** theo luồng:

``` text
GStreamer / VA-API
    -> DMA-BUF frame
    -> C++ daemon
    -> Unix socket + SCM_RIGHTS
    -> GJS IPC client / native bridge
    -> GweDmaBufContent
    -> Clutter Actor
    -> GNOME Shell background
```

Không cần tối ưu multi-monitor hoặc zero-copy tuyệt đối ở phase này.
Nhưng phải có ownership, release và queue đúng.

## Thiếu sót hiện tại

1.  `extension.js` chưa khởi tạo native daemon/client path.
2.  Chưa có GJS IPC client xử lý control message và ancillary FD.
3.  Chưa có đường đi từ `FRAME_READY` đến `GweDmaBufContent`.
4.  `FRAME_RELEASE` hiện chưa hoàn thành vòng đời buffer.
5.  Chưa có backpressure xuyên suốt từ compositor về decoder.
6.  Chưa có test xác nhận frame hiển thị liên tục trên desktop thật.

## Thiết kế tích hợp đề xuất

### 1. Chốt frame protocol trước

Mỗi frame cần có tối thiểu: - frame/buffer ID; - sequence number hoặc
timestamp; - width/height; - DRM fourcc và modifier; - plane count, FD
mapping, offset và stride; - synchronization metadata nếu sử dụng
explicit sync; - trạng thái ownership.

FD được chuyển qua `SCM_RIGHTS`, không truyền pixel bytes qua D-Bus.
D-Bus có thể dùng cho cấu hình/control nếu cần; Unix socket là
data/control channel phù hợp hơn cho FD transfer.

### 2. Xác định ownership state machine

Ví dụ một buffer slot có các trạng thái:

``` text
FREE -> PRODUCER_WRITING -> READY_FOR_CONSUMER
     -> CONSUMER_USING -> RELEASE_PENDING -> FREE
```

Không được tái sử dụng slot khi Clutter/Cogl/GPU vẫn có thể đọc nó. Nếu
không có GPU completion fence, cần xác định một cơ chế đồng bộ an toàn
thay vì giả định frame đã dùng xong ngay khi `invalidate()` trả về.

### 3. Thiết kế queue giới hạn

-   Có giới hạn số buffer in-flight.
-   Ưu tiên frame mới nhất khi compositor chậm.
-   Có thể drop frame chưa được render để tránh tăng latency.
-   Không drop/reuse buffer đang được GPU sử dụng.
-   Socket send không được block vô hạn; dùng non-blocking/poll hoặc
    timeout và cancellation hợp lý.

### 4. Tạo GJS client mỏng

GJS chỉ nên: - spawn/kiểm tra daemon; - kết nối socket; - gửi
start/stop/config; - nhận frame metadata/FD; - marshal update về main
thread; - gắn content vào actor; - gửi release khi buffer thực sự an
toàn để tái sử dụng.

Không đưa decode, playlist policy hoặc buffer pool policy vào GJS.

### 5. Tích hợp một màn hình trước

Tạm thời chỉ hỗ trợ một monitor và một wallpaper actor. Dùng test clip
ngắn, cố định resolution/format để kiểm chứng luồng. Sau đó mới mở rộng
codec và cấu hình.

## Trình tự triển khai

1.  Viết protocol contract và state diagram cho buffer.
2.  Hoàn thiện IPC frame message và release message.
3.  Viết GJS IPC client hoặc native bridge phù hợp với khả năng nhận FD
    của GJS/GLib.
4.  Thêm daemon start/stop/reconnect và xử lý crash.
5.  Gắn `GweDmaBufContent` vào actor của extension.
6.  Chạy test frame pattern trước khi dùng video.
7.  Chạy clip video liên tục trên một màn hình.
8.  Test disable/enable extension, daemon crash, socket disconnect và
    Shell shutdown.

## Acceptance criteria --- cổng bắt buộc

-   [ ] Native path có thể được bật mà không cần MPV làm renderer chính.
-   [ ] GJS khởi tạo/kết nối daemon và báo lỗi rõ nếu daemon không chạy.
-   [ ] Daemon gửi frame metadata và FD; client nhận đúng.
-   [ ] Frame được import vào `GweDmaBufContent` và hiển thị trên
    Clutter actor.
-   [ ] Video chạy liên tục tối thiểu 10 phút mà không crash, deadlock
    hoặc tăng queue vô hạn.
-   [ ] Buffer không bị reuse trước khi consumer/GPU hoàn tất.
-   [ ] Stop/disable ngăn frame mới xuất hiện; không còn stale frame.
-   [ ] Daemon disconnect/crash được xử lý và extension không làm Shell
    crash.
-   [ ] Có log đủ để truy vết frame ID, buffer ID, release và lỗi.
-   [ ] Có test thủ công tái lập và ít nhất một integration test tự động
    cho protocol/lifecycle.

## Tiêu chí chưa bắt buộc

-   Không bắt buộc zero-copy tuyệt đối.
-   Không bắt buộc multi-monitor.
-   Không bắt buộc đạt FPS mục tiêu tối đa.
-   Không bắt buộc texture cache tối ưu nhất.

Tuy nhiên, queue phải bounded và buffer lifetime phải an toàn. Đây là
điều kiện correctness.

## Kết quả mong đợi

Khi Phase 3.5 đóng, dự án lần đầu tiên có một đường native thực sự hoạt
động từ decode đến desktop. Khi đó mới nên coi các phase native trước là
đã được tích hợp, thay vì chỉ là các prototype riêng lẻ.
