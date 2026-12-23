# Phase 7 --- Lifecycle, Pause, Stop & Restart

**Trạng thái:** Có prototype start/stop/restart; cần chốt semantics
daemon lifecycle và chứng minh cleanup không stale frame/leak/deadlock.

## Mục tiêu cần đạt

Extension có thể enable/disable, start/stop playback, pause/resume nếu
hỗ trợ, restart sau lỗi và shutdown an toàn. Mọi tài nguyên
native/GStreamer/IPC/Clutter phải có ownership rõ.

## Những gì đã có

-   Có báo cáo `pause-restart-report.md`.
-   Đã thử luồng Start → FrameReady → Stop và restart lặp lại.
-   Daemon có thể dừng pipeline và join worker.
-   Có đường stop ở playback layer.

## Thiếu sót cần khắc phục

### 1. STOP pipeline không đồng nghĩa dừng daemon process

Implementation hiện tại dừng GStreamer pipeline/worker nhưng daemon vẫn
tồn tại. Cần phân biệt các lệnh: - `STOP_PLAYBACK`: dừng media hiện
tại; - `SHUTDOWN_DAEMON`: kết thúc process; - `PAUSE_PLAYBACK`: giữ
pipeline ở trạng thái pause nếu semantics hỗ trợ; - `RESUME_PLAYBACK`:
tiếp tục.

Không dùng một lệnh STOP với ý nghĩa mơ hồ.

### 2. Stale frame sau stop

Sau khi stop, có thể còn frame trong socket, main context hoặc Clutter
render queue. Cần generation/session ID để frame cũ không được gắn lại
sau khi start phiên mới.

### 3. Thread join và blocked I/O

Nếu worker đang block trong sendmsg hoặc chờ socket, join có thể treo.
Shutdown phải đánh thức mọi thread đang chờ và đảm bảo thread kết thúc
trong thời hạn xác định.

### 4. Cleanup order chưa được chứng minh

Cần quy định thứ tự: 1. ngăn nhận frame mới; 2. yêu cầu producer dừng;
3. drain/reject message đang đến; 4. đợi consumer/GPU release buffer; 5.
hủy content/actor; 6. đóng FD và socket; 7. giải phóng pipeline/daemon
theo ownership.

Thứ tự chính xác cần điều chỉnh theo implementation, nhưng phải có
contract và test.

### 5. Enable/disable và crash recovery

Cần kiểm thử extension disable trong lúc đang phát, daemon crash, Shell
shutdown, socket disconnect và enable lại nhiều lần.

## Hướng hoàn thiện

1.  Chốt command semantics cho playback stop và daemon shutdown.
2.  Xây state machine lifecycle ở extension và daemon.
3.  Dùng session/generation ID để loại frame stale.
4.  Implement cancellation cho I/O/thread và timeout shutdown.
5.  Định nghĩa thứ tự cleanup và FD ownership.
6.  Test enable/disable/restart lặp lại.
7.  Test daemon crash và reconnect/relaunch.
8.  Test Shell shutdown trong lúc playback và khi frame đang in-flight.

## Acceptance criteria

-   [ ] `STOP_PLAYBACK` và `SHUTDOWN_DAEMON` có semantics khác nhau,
    được test.
-   [ ] Stop không để frame cũ xuất hiện sau phiên mới.
-   [ ] Không thread nào bị join vô hạn do socket I/O.
-   [ ] FD, GstSample, EGLImage, CoglTexture, actor và socket được
    cleanup đúng.
-   [ ] Enable/disable lặp lại không tăng dần FD/RAM hoặc tạo daemon mồ
    côi.
-   [ ] Daemon crash không làm GNOME Shell crash.
-   [ ] Extension có thể phục hồi hoặc báo lỗi có kiểm soát.
-   [ ] Shell shutdown trong lúc playback không treo.
-   [ ] Có test trong trạng thái frame đang in-flight.

## Chưa cần tối ưu

Chưa cần giảm thời gian restart xuống mức thấp nhất. Ưu tiên shutdown có
giới hạn thời gian, không leak, không stale frame và không làm Shell mất
ổn định.
