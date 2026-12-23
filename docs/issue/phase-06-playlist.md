# Phase 6 --- Playlist & Automatic Switching

**Trạng thái:** Có `PlaylistController` và unit tests cho logic; cần sửa
semantics timer và kiểm thử với playback thật.

## Mục tiêu cần đạt

Playlist hỗ trợ sequential/shuffle, loop, interval, EOS và chuyển video
có quy tắc nhất quán, không phụ thuộc thời điểm timer được tạo sớm hay
muộn.

## Những gì đã có

-   `PlaylistController` tách khỏi daemon.
-   Có logic sequential/shuffle/loop/interval/EOS/pending switch.
-   Có fake clock/unit tests.
-   Có xử lý số lần start failure liên tiếp.

## Thiếu sót cần khắc phục

### 1. Timer có thể bắt đầu trước khi video thực sự phát

Theo review, `start()` arm timer trước khi video bắt đầu;
`on_video_started()` không reset timer nếu timer đã active. Điều này
khiến interval có thể bị tính cả thời gian startup/decoder
initialization.

**Cần làm:** định nghĩa interval bắt đầu từ sự kiện `PlaybackStarted`
(hoặc thời điểm frame đầu tiên được chấp nhận, tùy đặc tả). Tránh dùng
lẫn lộn request start, pipeline state PLAYING và first-frame time.

### 2. Timer video kế tiếp có thể được arm trước khi video kế tiếp bắt đầu

Khi EOS/pending switch, nếu timer mới được arm trước khi playback item
kế tiếp thực sự chạy thì thời lượng hiển thị thực tế bị sai.

**Cần làm:** state transition tách rõ `SwitchRequested`, `ItemStarting`,
`ItemStarted`. Bắt đầu interval mới tại `ItemStarted`.

### 3. Quy tắc interval/EOS cần được viết thành bảng quyết định

Yêu cầu sản phẩm: - interval ngắn hơn duration: không cắt video; chờ EOS
rồi chuyển; - interval dài hơn duration: lặp video hiện tại cho đến khi
interval hết, sau đó hoàn tất vòng phát hiện tại rồi mới chuyển.

Cần làm rõ trường hợp video không có duration, stream lỗi, video rất
ngắn, interval đổi giữa chừng, pause/resume và startup thất bại.

### 4. Error counter có thể reset quá sớm

Nếu `consecutive_start_failures_` được reset khi nhận bất kỳ frame nào,
video phát được một frame rồi lỗi có thể làm bộ đếm trở về 0 liên tục.
Cần phân biệt: - startup failure trước frame đầu; - playback failure sau
khi đã chạy; - EOS bình thường.

### 5. Unit test chưa thay thế integration test

Fake clock test tốt cho policy, nhưng cần test kết hợp controller với
GStreamer event thật/fake playback adapter để xác minh thứ tự event và
timer.

## Hướng hoàn thiện

1.  Viết bảng state transition và timing contract.
2.  Bắt đầu interval tại `ItemStarted` theo một định nghĩa duy nhất.
3.  Xử lý pending switch chỉ sau EOS khi policy yêu cầu.
4.  Tách startup failure và mid-playback failure.
5.  Quy định retry/backoff và giới hạn lỗi liên tiếp.
6.  Thêm test interval ngắn/dài hơn duration, EOS, loop, pause/resume,
    item hỏng và playlist rỗng.
7.  Tạo integration test với nhiều media file để kiểm tra thời điểm
    chuyển thực tế.

## Acceptance criteria

-   [ ] Interval được tính từ thời điểm playback bắt đầu theo định nghĩa
    đã chọn.
-   [ ] Interval ngắn hơn duration không cắt ngang clip.
-   [ ] Interval dài hơn duration lặp clip đúng số vòng/thời điểm rồi
    chuyển sau EOS.
-   [ ] Không bắt đầu timer item mới trước `ItemStarted`.
-   [ ] EOS được phân biệt với playback error.
-   [ ] Startup failure và mid-playback failure không làm retry vô hạn.
-   [ ] Pause/resume có semantics timer được tài liệu hóa và test.
-   [ ] Shuffle không lặp/skip ngoài policy đã định.
-   [ ] Có integration test trên nhiều file media thực.

## Chưa cần tối ưu

Chưa cần thuật toán shuffle phức tạp hoặc playlist lớn. Ưu tiên timing
đúng, chuyển trạng thái xác định và xử lý file lỗi.
