# My Wallpaper Engine --- Phase Completion Review

**Mục đích:** đánh giá các Phase còn thiếu và xác định công việc cần làm
để hoàn thiện chức năng, độ đúng và độ ổn định trước khi bước sang tối
ưu hiệu năng.

**Phạm vi đánh giá:** dựa trên việc đọc tĩnh repository
`Truong1866/my-wallpaper-engine`, branch `dev`, tại commit
`b7d05a79a38b4e731dedd365ac21536d70047e26` (`update code`, 23/12/2026),
cùng các báo cáo kỹ thuật trong `docs/`. Đây không phải kết quả build
hoặc chạy thử trực tiếp trên máy của bạn. Những tiêu chí cần kiểm chứng
runtime được ghi rõ là acceptance test.

## Cách đọc trạng thái

-   **Chưa hoàn thiện:** thiếu thành phần hoặc luồng chức năng chính.
-   **Có prototype, chưa tích hợp:** đã chứng minh được một phần kỹ
    thuật nhưng chưa đi xuyên suốt trong ứng dụng thật.
-   **Có implementation, cần hardening:** chức năng đã có nhưng còn
    thiếu xử lý lỗi, vòng đời tài nguyên hoặc kiểm thử.
-   **Cần xác nhận:** tài liệu hoặc code hiện có chưa đủ bằng chứng để
    kết luận.

Không xem một prototype chạy độc lập là hoàn thành phase tích hợp. Cũng
không coi benchmark decode là bằng chứng về FPS hiển thị thực tế.

## Kết luận điều hành

  ------------------------------------------------------------------------------
  Phase                     Đánh giá                Điều kiện quan trọng để đóng
                                                    phase
  ------------------------- ----------------------- ----------------------------
  0 --- Environment &       Có nền tảng, tài liệu   Chốt môi trường thực tế,
  feasibility               chưa đồng nhất          ABI/API khả dụng, dependency
                                                    và quy trình build tái lập

  1 --- GStreamer/VA-API    Prototype tốt,          Phát hiện codec/container
                            production path chưa đủ đúng, quản lý lỗi và xác
                            tổng quát               nhận đầu ra DMA-BUF thực tế

  2 --- EGL/DMA-BUF         Prototype độc lập đã có Xác nhận
  importer                                          format/plane/sync/lifetime
                                                    và ranh giới với renderer
                                                    GNOME

  3 --- GNOME native        Có bridge prototype,    Actor nhận frame và cập nhật
  renderer                  chưa chứng minh render  ổn định trong GNOME Shell 51
                            trong Shell liên tục    

  3.5 --- Native rendering  **Thiếu phase tích hợp  Một màn hình chạy từ daemon
  integration               end-to-end**            tới Clutter Actor, không cần
                                                    MPV

  4 --- Multi-monitor       Chưa có bằng chứng hoàn Monitor manager, topology,
                            chỉnh                   scale, hotplug và nhiều màn
                                                    hình được kiểm thử

  5 --- IPC                 Có socket/SCM_RIGHTS cơ Client GJS, framing/FD
                            bản, chưa tích hợp GJS  validation, frame release và
                            và chưa hoàn chỉnh      recovery
                            protocol                

  6 --- Playlist            Logic lõi và unit tests Timer dựa trên thời điểm
                            có, timing/error        playback thực sự bắt đầu;
                            semantics còn điểm cần  test với media thật
                            sửa                     

  7 ---                     Có prototype            Enable/disable/restart không
  Lifecycle/pause/restart   start/stop, semantics   leak, không stale frame,
                            chưa chốt               daemon lifecycle rõ ràng
  ------------------------------------------------------------------------------

## Thứ tự hoàn thiện đề xuất

1.  **Phase 0:** đồng bộ sự thật về môi trường và tạo build/test
    baseline tái lập.
2.  **Phase 1--2:** harden đường decode và frame metadata đủ để renderer
    dùng an toàn.
3.  **Phase 3:** chốt hợp đồng native renderer/Clutter Content và kiểm
    tra ABI GNOME 51.
4.  **Phase 5:** hoàn thiện IPC và protocol frame ownership trước khi
    ghép end-to-end.
5.  **Phase 3.5:** tích hợp một màn hình xuyên suốt; đây là cổng kiểm
    chứng kiến trúc quan trọng nhất.
6.  **Phase 7:** hoàn thiện lifecycle trên đường native mới.
7.  **Phase 6:** ghép playlist với playback thật và kiểm thử các chuyển
    trạng thái.
8.  **Phase 4:** mở rộng từ một màn hình sang nhiều màn hình, hotplug và
    topology.

Có thể làm một số công việc song song, nhưng không nên tuyên bố hệ thống
hoàn chỉnh trước khi Phase 3.5 hoạt động.

## Ranh giới "hoàn thiện" và "tối ưu"

Trong các tài liệu dưới đây, **hoàn thiện** nghĩa là: - chức năng đúng
với đặc tả; - lỗi được phát hiện và xử lý có kiểm soát; -
ownership/lifetime tài nguyên rõ ràng; - không crash, deadlock hoặc treo
trong các tình huống được hỗ trợ; - có test tự động hoặc quy trình
acceptance test tái lập; - có bằng chứng chạy trên GNOME 51/Wayland thực
tế.

Chưa yêu cầu: - zero-copy tuyệt đối; - FPS tối đa; - giảm vài phần trăm
CPU/GPU; - benchmark vi mô; - thay đổi kiến trúc chỉ để giảm số dòng
code.

Tuy nhiên, các yêu cầu an toàn nền tảng như queue có giới hạn, không ghi
đè DMA-BUF đang được GPU sử dụng, không leak FD và không block vô hạn
**không phải tối ưu tùy chọn**. Chúng là điều kiện đúng đắn và ổn định
tối thiểu.

## Tài liệu theo phase

-   [Phase 0 --- Environment &
    feasibility](phase-00-environment-feasibility.md)
-   [Phase 1 --- GStreamer & VA-API](phase-01-gstreamer-vaapi.md)
-   [Phase 2 --- EGL & DMA-BUF importer](phase-02-egl-dmabuf.md)
-   [Phase 3 --- GNOME native renderer](phase-03-gnome-renderer.md)
-   [Phase 3.5 --- End-to-end
    integration](phase-035-end-to-end-integration.md)
-   [Phase 4 --- Multi-monitor](phase-04-multimonitor.md)
-   [Phase 5 --- IPC](phase-05-ipc.md)
-   [Phase 6 --- Playlist](phase-06-playlist.md)
-   [Phase 7 --- Lifecycle & pause/restart](phase-07-lifecycle.md)

## Những vấn đề xuyên phase cần xử lý

1.  Tài liệu có chỗ ghi i915, chỗ ghi xe; cần ghi nhận đúng driver đang
    hoạt động trên máy dùng để kiểm thử.
2.  Trạng thái `g-ir-scanner`/GIR cần thống nhất giữa ADR và báo cáo
    Phase 3.
3.  `docs/agy-context.md` có đường dẫn tham chiếu cũ; cần kiểm tra lại
    toàn bộ link nội bộ.
4.  Cập nhật `Technical-Specification.md` để phản ánh quyết định
    C++-first; GJS là lớp tích hợp GNOME Shell mỏng.
5.  CMake đang có đường dẫn Mutter version-specific và test integration
    chưa được đăng ký đầy đủ trong CTest.
6.  Không để README hoặc hướng dẫn cài đặt mô tả MPV/FFmpeg như runtime
    chính nếu mục tiêu là native engine. Trong giai đoạn chuyển tiếp,
    ghi rõ legacy path và native path.
