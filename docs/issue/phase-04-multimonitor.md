# Phase 4 --- Multi-monitor & Display Topology

**Trạng thái:** Chưa có bằng chứng đủ về native multi-monitor. Logic
hiện có trong `modules/wallpaper50.js` vẫn thuộc đường MPV
actor/Clutter.Clone cũ.

## Mục tiêu cần đạt

Quản lý wallpaper trên nhiều monitor, hỗ trợ resolution, vị trí, scale
factor, primary monitor, monitor add/remove và thay đổi topology trong
lúc extension đang chạy.

## Những gì đã có

-   Legacy GJS có logic lấy monitor bounds và tạo actor/clone.
-   Đặc tả dự án hướng đến dùng chung nguồn decode/frame khi có thể.
-   Chưa thấy báo cáo native multi-monitor hoàn chỉnh hoặc monitor
    manager native có test.

## Thiếu sót cần khắc phục

### 1. Chưa có monitor manager cho native renderer

Cần một thành phần theo dõi topology hiện tại và ánh xạ monitor sang
actor/render target. GJS có thể lấy thông tin monitor từ GNOME Shell và
gửi metadata xuống C++ nếu native engine cần policy; không nên tạo hai
nguồn sự thật độc lập.

### 2. Chưa phân biệt shared decode với shared render pass

Một decoder và một frame pool có thể dùng chung cho nhiều màn hình,
nhưng compositor vẫn có thể cần render pass riêng cho từng monitor.
Không nên mô tả "một texture cho hai monitor" như bảo đảm rằng GPU chỉ
render một lần.

### 3. Chưa định nghĩa scaling/cropping

Cần quyết định chính sách: - fill/crop; - fit/letterbox; - stretch; -
scale theo pixel hoặc logical coordinate; - xử lý monitor khác aspect
ratio; - xử lý scale factor khác nhau.

### 4. Hotplug và topology changes

Khi monitor được cắm/rút, đổi resolution, đổi vị trí hoặc thay primary
monitor, actor cũ phải được cập nhật/hủy đúng. Không để giữ reference
tới monitor/actor đã bị destroy.

## Hướng hoàn thiện

1.  Chốt data model `MonitorInfo`: stable ID, geometry, scale,
    transform, primary, logical size và pixel size nếu API cung cấp.
2.  Xây dựng monitor manager ở lớp GJS integration; gửi snapshot/event
    xuống native core nếu cần.
3.  Xác định chính sách wallpaper layout/crop/scale.
4.  Tạo actor/content cho mỗi monitor nhưng dùng chung playback/frame
    source khi phù hợp.
5.  Xử lý add/remove/change topology theo event.
6.  Test hai màn hình khác resolution/aspect ratio/scale, đảo vị trí,
    đổi primary và hotplug.
7.  Test một monitor bị remove khi daemon đang phát frame.

## Acceptance criteria

-   [ ] Hai monitor hiển thị wallpaper đồng thời.
-   [ ] Một playback source có thể phục vụ nhiều monitor khi
    format/layout cho phép.
-   [ ] Mỗi monitor có đúng geometry, scale và transform.
-   [ ] Scaling/crop nhất quán với policy đã chọn.
-   [ ] Hotplug add/remove không crash hoặc leak actor.
-   [ ] Resolution/scale/topology change được cập nhật mà không cần
    restart Shell.
-   [ ] Primary monitor change được phản ánh.
-   [ ] Monitor remove trong lúc frame đang in-flight không gây
    use-after-free.
-   [ ] Có test trên ít nhất hai cấu hình monitor khác nhau.

## Chưa cần tối ưu

Chưa cần tối ưu GPU pass, texture sharing nâng cao hoặc giảm copy giữa
các monitor. Trước hết cần hành vi đúng với các topology hỗ trợ. Không
cam kết một decode source luôn là một GPU render operation.
