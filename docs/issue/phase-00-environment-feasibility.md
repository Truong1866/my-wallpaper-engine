# Phase 0 --- Environment & Technical Feasibility

**Trạng thái:** Có nền tảng tốt, nhưng chưa đủ điều kiện đóng phase do
tài liệu môi trường và bằng chứng tương thích chưa đồng nhất.

## Mục tiêu cần đạt

Thiết lập một baseline có thể tái lập để mọi phase sau được build, chạy
và kiểm thử trên cùng một môi trường. Phase này cũng phải xác định được
GNOME Shell 51/Mutter 51 cung cấp API nào công khai, API nào
private/unstable cho đường DMA-BUF → Clutter/Cogl.

## Những gì đã có

-   Đã khảo sát GNOME Shell/Mutter, GStreamer, VA-API, EGL và DMA-BUF.
-   Có CMake/CMakePresets và cấu trúc native/GJS.
-   Đã có báo cáo prototype cho GStreamer, EGL importer, GNOME
    rendering, IPC và lifecycle.
-   Có quyết định hướng C++ làm lõi, GJS làm integration layer.

## Thiếu sót cần khắc phục

### 1. Môi trường chưa được ghi nhất quán

`docs/Project-Context.md` và `environment-report.md` đang không thống
nhất về driver i915/xe. ADR và báo cáo GIR cũng có khác biệt về trạng
thái `g-ir-scanner`/typelib. Một kết quả thử nghiệm chỉ có ý nghĩa khi
biết chính xác: - GNOME Shell, Mutter, Clutter, Cogl version; - kernel
và driver GPU thực tế; - Mesa version; - GStreamer và plugin VA-API
version; - EGL vendor/extensions; - Wayland session và GPU đang render.

**Cần làm:** tạo một báo cáo môi trường chuẩn duy nhất, sinh bằng script
(ví dụ `scripts/capture-environment.sh`) và lưu output theo ngày/commit.
Các báo cáo khác tham chiếu baseline này thay vì tự ghi số phiên bản.

### 2. Chưa có compatibility matrix cho renderer

Renderer đang dựa vào các symbol/private Mutter-Cogl path. Cần phân loại
rõ: - API public và có GIR; - API public nhưng không có binding phù
hợp; - private/internal symbol; - extension EGL được driver quảng bá; -
tính năng chỉ được xác nhận qua prototype độc lập.

Không được suy luận rằng import DMA-BUF vào EGL context độc lập đồng
nghĩa import được vào context Cogl của GNOME Shell.

**Cần làm:** kiểm tra header, GIR, linker symbols, runtime extensions và
context ownership trên đúng GNOME 51. Ghi rõ API/symbol nào dùng, nguồn
header, version và rủi ro ABI.

### 3. Build/test baseline chưa được chứng minh đầy đủ

CMake có hardcode đường dẫn Mutter như `/usr/lib/mutter-51`; điều này có
thể đúng trên máy hiện tại nhưng không phải cách phát hiện dependency
bền vững. Cần kiểm tra CTest có thực sự chạy tất cả test cần thiết;
`daemon_integration_test` hiện chưa được đăng ký theo review trước.

**Cần làm:** - dùng `pkg-config`/CMake package discovery ở nơi có thể; -
kiểm tra configure, build và test từ thư mục build sạch; - cung cấp
preset Debug và Release; - đăng ký mọi test vào CTest; - lưu log
build/test làm bằng chứng.

## Hướng hoàn thiện

1.  Tạo `environment-report.md` chuẩn và script thu thập.
2.  Tạo bảng compatibility GNOME 51/Mutter 51: API, symbol, header,
    version, trạng thái public/private.
3.  Chuẩn hóa CMake dependency discovery; chỉ giữ version-specific path
    ở adapter có kiểm tra rõ.
4.  Chạy clean configure/build/test trên máy đích.
5.  Đồng bộ các tài liệu cũ, loại bỏ mâu thuẫn.

## Acceptance criteria --- chỉ đóng Phase 0 khi

-   [ ] Có một báo cáo môi trường duy nhất, ghi đúng driver GPU đang
    hoạt động.
-   [ ] Có thể clone repo và build từ thư mục build mới theo hướng dẫn.
-   [ ] CTest chạy được toàn bộ unit/integration test đã khai báo.
-   [ ] Tài liệu GIR/g-ir-scanner phản ánh đúng trạng thái hiện tại.
-   [ ] Mọi API private hoặc version-sensitive đều được đánh dấu rõ.
-   [ ] Có compatibility decision cho đường import DMA-BUF vào GNOME
    Shell 51, bao gồm phương án dự phòng nếu API private không dùng
    được.

## Không làm ở phase này

Không cần benchmark FPS, tối ưu pipeline, viết abstraction đa phiên bản
quá sớm hoặc cam kết zero-copy. Mục tiêu là biết chính xác môi trường và
tính khả thi kỹ thuật.
