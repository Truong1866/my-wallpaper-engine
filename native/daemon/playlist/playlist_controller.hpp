#pragma once

#include <cstdint>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace gwe::daemon {

enum class PlaylistAction {
    None,
    RepeatCurrent,
    Advance,
};

struct PlaylistConfig {
    uint32_t interval_seconds = 0;
    bool shuffle = false;
    bool loop_playlist = true;
};

class PlaylistController {
public:
    using ClockMs = std::function<int64_t()>;

    explicit PlaylistController(ClockMs clock);

    void set_clock(ClockMs clock);
    void set_config(const PlaylistConfig& config);
    void set_videos(std::vector<std::string> videos);

    const PlaylistConfig& config() const noexcept { return config_; }
    const std::vector<std::string>& videos() const noexcept { return videos_; }
    std::size_t current_index() const noexcept { return current_index_; }
    bool pending_switch() const noexcept { return pending_switch_; }
    bool window_armed() const noexcept { return window_armed_; }
    std::size_t consecutive_start_failures() const noexcept { return consecutive_start_failures_; }
    bool has_video() const noexcept;
    const std::string* current_video() const noexcept;

    // Marks playlist active without arming the switch timer; the timer starts at on_video_started().
    bool start();
    void stop();

    // ItemStarted event: resets startup failure counter and arms the switch interval timer.
    void on_video_started();

    // Timer check. Marks pending switch when interval elapsed, but never interrupts playback.
    void tick();

    // Called on natural EOS. Returns the action to take.
    PlaylistAction on_eos();

    // Called when startup fails before ItemStarted (missing/corrupted). Halts after all items fail.
    PlaylistAction on_startup_error();

    // Called when an already-started item fails mid-playback. Advances without tripping startup cap.
    PlaylistAction on_error();

private:
    void arm_window_if_needed();
    bool interval_elapsed() const;
    bool advance_index();
    std::size_t pick_next_shuffle_index();

    ClockMs clock_;
    PlaylistConfig config_{};
    std::vector<std::string> videos_;
    std::size_t current_index_ = 0;
    bool started_ = false;
    bool item_running_ = false;
    bool window_armed_ = false;
    bool pending_switch_ = false;
    int64_t window_deadline_ms_ = 0;
    std::size_t consecutive_start_failures_ = 0;
    std::size_t shuffle_prev_index_ = 0;
    bool shuffle_prev_valid_ = false;
    std::mt19937 rng_{0x47574531u};
};

}  // namespace gwe::daemon
