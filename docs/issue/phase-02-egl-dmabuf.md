# Phase 2 --- EGL & DMA-BUF Importer

**Trạng thái:** Prototype EGL/GBM importer độc lập đã chứng minh được
một phần khả năng import; chưa đủ để kết luận tương thích với GNOME
Shell renderer.

## Mục tiêu cần đạt

Xác định frame DMA-BUF do GStreamer cung cấp có thể được import thành
texture bằng EGL trên GPU đích, với metadata chính xác, đồng bộ đúng và
lifetime tài nguyên an toàn.

## Những gì đã có

-   EGL/GBM/OpenGL ES importer độc lập.
-   Đã thử NV12 dạng external-only và XB24/RGBX dạng texture 2D thông
    thường.
-   Có thử nghiệm chuyển NV12 sang RGBX qua `vapostproc`.
-   Có test import và đọc pixel/FBO theo báo cáo.

## Thiếu sót cần khắc phục

### 1. Test importer độc lập không chứng minh tích hợp Cogl

EGL context của prototype không phải context mà GNOME Shell/Cogl đang sử
dụng. Không thể lấy kết quả prototype làm bằng chứng rằng texture có thể
được sử dụng trực tiếp bởi Clutter.

**Cần làm:** Phase 2 chỉ xác nhận importer và metadata ở mức EGL. Khả
năng gắn vào Clutter/Cogl phải được xác nhận trong Phase 3/3.5.

### 2. Cần xử lý DMA-BUF planes chính xác

Một frame NV12 có thể có hai plane nhưng FD có thể là một hoặc nhiều FD
tùy exporter. Không được giả định plane index bằng GstMemory index. Phải
dùng metadata video/DMA-BUF phù hợp để lấy: - FD cho từng plane; -
offset; - stride; - DRM fourcc; - modifier; - width/height; - số plane.

### 3. Thiếu kiểm chứng modifier và format negotiation

Chỉ kiểm tra fourcc chưa đủ. Modifier có thể quyết định
layout/tile/compression và khả năng import. EGL import phải dùng
modifier khi có và kiểm tra extension tương ứng.

**Cần làm:** kiểm tra format/modifier được driver quảng bá và xử lý
trường hợp modifier không hỗ trợ. Không giả định mọi DMA-BUF đều import
được.

### 4. Synchronization và lifetime chưa được mô tả đầy đủ

FD còn mở không có nghĩa GPU đã đọc xong buffer. Cần xác định
producer/consumer synchronization: - implicit sync có được driver hỗ trợ
và đủ tin cậy không; - có native fence/sync FD hay không; - thời điểm
consumer được phép release buffer; - thời điểm producer được phép tái sử
dụng slot.

### 5. Chuyển NV12 → RGBX là compatibility path

`vapostproc` chuyển đổi format có thể hữu ích để có texture dễ render,
nhưng thêm một bước xử lý và băng thông. Đây không phải zero-copy
end-to-end. Chưa cần bỏ ngay; cần ghi rõ nó là fallback/compatibility
path.

## Hướng hoàn thiện

1.  Chuẩn hóa `DmaBufFrame` thành mô tả đầy đủ của buffer và plane.
2.  Kiểm tra caps/DRM format/modifier từ GStreamer và khả năng EGL
    import.
3.  Viết test cho single-FD multi-plane và multi-FD multi-plane nếu
    thiết bị hỗ trợ.
4.  Kiểm tra offset/stride/alignment và kích thước.
5.  Kiểm tra import failure, invalid FD, unsupported modifier và
    cleanup.
6.  Ghi rõ synchronization model và quyền sở hữu FD.
7.  Định nghĩa fallback format conversion, không gọi fallback này là
    zero-copy.

## Acceptance criteria

-   [ ] Importer xác minh format, modifier, plane count, offset và
    stride.
-   [ ] Không giả định một plane tương ứng một GstMemory.
-   [ ] Ownership FD được mô tả và không double-close/leak.
-   [ ] Import lỗi được trả về có kiểm soát, không crash.
-   [ ] Test chạy được với các format thực tế được tuyên bố hỗ trợ.
-   [ ] Có bằng chứng GPU đọc được nội dung frame chính xác.
-   [ ] Có tài liệu synchronization và release semantics.
-   [ ] Báo cáo phân biệt rõ EGL standalone import và GNOME Shell Cogl
    integration.

## Chưa cần tối ưu

Không cần tối ưu số lần import hoặc benchmark băng thông ở phase này.
Nhưng cần tránh lỗi lifetime/sync ngay từ đầu; đó là correctness, không
phải tối ưu.
