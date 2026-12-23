# Phase 3 --- GNOME Native Renderer

**Trạng thái:** Có `GweDmaBufContent`/ClutterContent prototype và
GIR/typelib, nhưng chưa chứng minh actor render liên tục trong GNOME
Shell thật.

## Mục tiêu cần đạt

Cung cấp một native content/actor bridge để GJS có thể đưa frame DMA-BUF
vào scene graph GNOME Shell, cập nhật nội dung và giải phóng tài nguyên
theo đúng vòng đời Cogl/Clutter.

## Những gì đã có

-   `libgwe-renderer-gnome.so`.
-   `GweDmaBufContent` triển khai `ClutterContent` ở C.
-   Có sử dụng đường import dựa trên symbol/private Cogl/Mutter.
-   Có GIR/typelib để GJS có thể nhìn thấy API.
-   Có báo cáo rendering/import.

## Thiếu sót cần khắc phục

### 1. Private Mutter/Cogl ABI có rủi ro theo phiên bản

Đường import hiện dựa vào private/internal symbol. Những symbol này có
thể đổi tên, đổi signature hoặc biến mất giữa các phiên bản Mutter.

**Cần làm:** cô lập mọi lời gọi private vào adapter nhỏ; kiểm tra
version/symbol lúc build hoặc runtime; thất bại có thông báo rõ. Không
để private ABI lan ra public C++ interface.

### 2. Chưa có bằng chứng runtime trong GNOME Shell

GIR tạo thành công chỉ chứng minh binding được sinh ra, không chứng
minh: - Shell nạp được typelib/library; - GJS tạo được object; - content
được gắn vào actor; - `ClutterContent.invalidate()` làm cập nhật đúng; -
frame mới được render qua nhiều chu kỳ; - disable/actor destroy không
crash.

**Cần làm:** tạo extension thử nghiệm tối thiểu chỉ để tạo actor, gắn
`GweDmaBufContent`, hiển thị test frame và cập nhật liên tục trong GNOME
Shell 51.

### 3. Import/destroy EGLImage và CoglTexture mỗi frame

`gwe_dmabuf_content_update_dmabuf()` đang release tài nguyên cũ, import
EGLImage mới và tạo CoglTexture mới theo từng frame. Prototype có thể
chấp nhận, nhưng cần phân biệt: - correctness của việc render; - hiệu
năng của việc tạo object mỗi frame.

Để đóng phase hoàn thiện, cần bảo đảm cleanup/sync an toàn. Cache
texture/buffer pool là công việc tối ưu tiếp theo, nhưng ownership không
rõ thì phải xử lý ngay.

### 4. Thread affinity

Clutter/Cogl thao tác scene graph thường phải chạy trên main thread của
Shell. Không được gọi cập nhật content trực tiếp từ worker thread của
daemon/GJS callback bất kỳ nếu API yêu cầu main context.

**Cần làm:** xác định thread contract và marshal update về Shell main
context. Worker chỉ nhận/đọc IPC và chuẩn bị metadata/FD.

### 5. C API/GObject là lựa chọn hợp lý tại boundary

Không cần chuyển `GweDmaBufContent` thành C++ chỉ để đồng nhất ngôn ngữ.
GObject/Clutter là C API; C implementation có thể là adapter idiomatic,
còn logic engine và policy nằm ở C++.

## Hướng hoàn thiện

1.  Tách API công khai của `GweDmaBufContent` khỏi private Mutter
    adapter.
2.  Xác định chính xác thread được phép gọi update/destroy.
3.  Viết test extension tối thiểu cho GNOME Shell 51.
4.  Tạo một test frame DMA-BUF known-pattern; render và xác nhận
    màu/kích thước/orientation.
5.  Test update nhiều frame, destroy actor, disable/enable extension và
    lỗi import.
6.  Xác định API version guard và thông báo lỗi khi ABI không tương
    thích.

## Acceptance criteria

-   [ ] GNOME Shell 51 load library/typelib thành công.
-   [ ] GJS tạo được content object và gắn vào Clutter actor.
-   [ ] Frame test hiển thị đúng trong Shell, không chỉ trong EGL
    standalone test.
-   [ ] Cập nhật liên tục không crash, corrupt hoặc deadlock.
-   [ ] Update và destroy tuân thủ thread contract.
-   [ ] FD/EGLImage/CoglTexture được cleanup đúng khi actor bị destroy.
-   [ ] Private ABI được cô lập và kiểm tra version.
-   [ ] Có test disable/enable extension và restart Shell/session.

## Chưa cần tối ưu

Chưa cần texture cache hoàn chỉnh hoặc benchmark. Trước hết phải chứng
minh native content hoạt động đúng trong Shell. Tuy nhiên, không được để
use-after-free hoặc giải phóng buffer khi GPU còn dùng.
