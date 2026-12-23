#pragma once

#include "dmabuf_frame.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

namespace gwe::daemon {

enum class PlayerState {
    Idle,
    Starting,
    Playing,
    Stopping,
    Stopped,
    Ended,
    Error,
};

struct FrameCallbacks {
    // Called on the player thread with borrowed DMA-BUF FD valid for the duration of the call.
    std::function<void(const DmaBufFrame& frame, uint64_t frame_id)> on_frame_ready;
    std::function<void()> on_eos;
    std::function<void(const std::string& message)> on_error;
};

class GStreamerPlayer {
public:
    GStreamerPlayer() = default;
    ~GStreamerPlayer();

    GStreamerPlayer(const GStreamerPlayer&) = delete;
    GStreamerPlayer& operator=(const GStreamerPlayer&) = delete;

    void set_callbacks(FrameCallbacks callbacks);

    bool start(const std::string& video_path, std::string& error);
    void stop() noexcept;

    PlayerState state() const noexcept { return state_.load(); }
    bool is_playing() const noexcept {
        const auto s = state_.load();
        return s == PlayerState::Starting || s == PlayerState::Playing;
    }
    uint64_t frames_sent() const noexcept { return frames_sent_.load(); }

private:
    void run_loop(std::string video_path);

    FrameCallbacks callbacks_;
    std::thread worker_;
    std::atomic<bool> stop_requested_{false};
    std::atomic<PlayerState> state_{PlayerState::Idle};
    std::atomic<uint64_t> frames_sent_{0};
};

}  // namespace gwe::daemon
