# Phase 1 --- GStreamer & VA-API Playback

**Trạng thái:** Prototype decode/VA-API có giá trị; production playback
path cần hoàn thiện về codec discovery, lỗi và đầu ra frame.

## Mục tiêu cần đạt

Daemon C++ có thể mở media file, xác định container/codec thực tế, giải
mã bằng VA-API khi được hỗ trợ, phát hiện lỗi rõ ràng và cung cấp frame
có metadata hợp lệ cho bước DMA-BUF.

## Những gì đã có

-   Prototype GStreamer với `vah264dec`, `vah265dec`, `vavp9dec`.
-   Đã khảo sát DMA-BUF và system-memory output.
-   Có `GStreamerPlayer` trong daemon.
-   `appsink` được giới hạn queue (`max-buffers=2`, `drop=true`), là
    điểm khởi đầu tốt để tránh tích lũy frame cũ.

## Thiếu sót cần khắc phục

### 1. Không xác định codec bằng phần mở rộng file

`build_pipeline_for_file()` đang suy luận `.webm`/`.mkv` là VP9,
`.hevc`/`.h265` là H.265 và mặc định còn lại là H.264. Container không
xác định codec: - MKV có thể chứa H.264, HEVC, AV1, VP9... - MP4 có thể
chứa H.264 hoặc HEVC; - WebM có thể chứa VP8, VP9 hoặc AV1; - file
elementary stream không nhất thiết đi qua demuxer như container.

**Cần làm:** dùng `GstDiscoverer` hoặc typefinding/demuxer động để xác
định stream. Tạo pipeline theo caps thực tế, không theo extension.

### 2. Pipeline được tạo bằng chuỗi có nội suy đường dẫn

Đường dẫn file được ghép vào chuỗi `gst_parse_launch`. Tên file có dấu
nháy hoặc ký tự escape có thể làm hỏng pipeline hoặc thay đổi cách
parse.

**Cần làm:** ưu tiên tạo element bằng API GStreamer, đặt property
`location` riêng, nối pad theo caps. Nếu vẫn dùng parse-launch ở
prototype, phải escape đúng và có test đường dẫn đặc biệt; production
nên tránh nội suy chuỗi.

### 3. Chưa có chính sách fallback và thông báo lỗi đầy đủ

Cần phân biệt: - không tìm thấy file; - không có demuxer; - codec không
hỗ trợ; - VA-API không khởi tạo được; - decoder không xuất được
DMA-BUF; - lỗi giữa lúc playback; - EOS bình thường; - lỗi thiết
bị/driver.

**Cần làm:** chuẩn hóa error enum/status cho daemon và log nguyên nhân
GStreamer (element, domain, code, debug string). Xác định fallback có
kiểm soát: VA-API → software decode chỉ khi được cấu hình/cho phép, hoặc
báo unsupported rõ ràng. Không âm thầm chuyển đường xử lý mà khiến người
dùng không biết.

### 4. Cần xác minh output caps thực tế

Việc pipeline tạo được `appsink` không đồng nghĩa buffer luôn là
DMA-BUF. Phải kiểm tra caps feature, memory type, format, modifier và số
plane của từng sample.

**Cần làm:** tại runtime, xác nhận `memory:DMABuf` và ghi metadata của
frame. Nếu driver trả system memory, báo trạng thái rõ ràng và không giả
vờ đó là DMA-BUF.

### 5. Chưa phân tách rõ trạng thái playback

Cần có state machine tối thiểu: `Idle`, `Starting`, `Playing`, `Paused`,
`Stopping`, `Stopped`, `Ended`, `Error`. Các callback từ GStreamer có
thể đến từ thread khác; mọi chuyển trạng thái phải được đồng bộ và phát
event nhất quán.

## Hướng hoàn thiện

1.  Thay extension-based codec selection bằng discovery/caps-based
    pipeline.
2.  Tạo pipeline element-by-element hoặc dynamic pad handler.
3.  Thiết kế error model và playback state machine.
4.  Xác minh DMA-BUF caps, format, modifier, plane/stride/offset cho
    từng sample.
5.  Viết test media matrix: H.264/H.265/VP9/AV1 nếu hỗ trợ, nhiều
    container, file lỗi, file thiếu, đường dẫn có dấu
    cách/Unicode/quote.
6.  Test EOS, seek nếu cần, start/stop liên tục, lỗi giữa chừng và
    decoder fallback.

## Acceptance criteria

-   [ ] Codec được xác định từ nội dung/caps, không dựa vào phần mở
    rộng.
-   [ ] Các container/codec được tuyên bố hỗ trợ đều có test.
-   [ ] File path đặc biệt không làm hỏng pipeline.
-   [ ] EOS được phân biệt với lỗi.
-   [ ] Unsupported codec/VA-API failure trả lỗi có thể hiểu và xử lý.
-   [ ] Daemon xác minh loại memory/caps trước khi phát frame cho IPC.
-   [ ] Start/stop/error không deadlock hoặc để callback truy cập object
    đã hủy.
-   [ ] Có integration test chạy trên media file thực tế.

## Chưa cần tối ưu

Chưa cần so sánh hàng loạt decoder hoặc tối ưu throughput. Chỉ cần
pipeline đúng, có thể dự đoán, có giới hạn queue và đưa ra frame hợp lệ.
