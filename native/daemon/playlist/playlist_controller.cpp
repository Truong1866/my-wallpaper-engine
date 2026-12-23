#include "playlist_controller.hpp"

#include <algorithm>

namespace gwe::daemon {

PlaylistController::PlaylistController(ClockMs clock) : clock_(std::move(clock)) {}

void PlaylistController::set_clock(ClockMs clock) {
    clock_ = std::move(clock);
}

void PlaylistController::set_config(const PlaylistConfig& config) {
    config_ = config;
}

void PlaylistController::set_videos(std::vector<std::string> videos) {
    videos_ = std::move(videos);
    current_index_ = 0;
    pending_switch_ = false;
    window_armed_ = false;
    started_ = false;
    shuffle_prev_valid_ = false;
}

bool PlaylistController::has_video() const noexcept {
    return !videos_.empty() && current_index_ < videos_.size();
}

const std::string* PlaylistController::current_video() const noexcept {
    if (!has_video()) return nullptr;
    return &videos_[current_index_];
}

bool PlaylistController::start() {
    if (videos_.empty()) {
        started_ = false;
        return false;
    }
    if (current_index_ >= videos_.size()) {
        current_index_ = 0;
    }
    started_ = true;
    pending_switch_ = false;
    window_armed_ = false;
    arm_window_if_needed();
    return true;
}

void PlaylistController::stop() {
    started_ = false;
    pending_switch_ = false;
    window_armed_ = false;
}

void PlaylistController::on_video_started() {
    if (!started_) return;
    arm_window_if_needed();
}

void PlaylistController::tick() {
    if (!started_ || !window_armed_ || pending_switch_) return;
    if (interval_elapsed()) {
        pending_switch_ = true;
    }
}

PlaylistAction PlaylistController::on_eos() {
    if (!started_ || !has_video()) return PlaylistAction::None;

    // A zero interval means switch on every EOS.
    if (config_.interval_seconds == 0) {
        pending_switch_ = true;
    } else {
        tick();
    }

    if (pending_switch_) {
        const bool advanced = advance_index();
        pending_switch_ = false;
        window_armed_ = false;
        if (!advanced) {
            // No next item (e.g. non-looping playlist at end).
            started_ = false;
            return PlaylistAction::None;
        }
        arm_window_if_needed();
        return PlaylistAction::Advance;
    }

    // Interval not reached: repeat the same video.
    return PlaylistAction::RepeatCurrent;
}

PlaylistAction PlaylistController::on_error() {
    if (!started_ || !has_video()) return PlaylistAction::None;

    // Skip broken item; keep playlist moving.
    const bool advanced = advance_index();
    pending_switch_ = false;
    window_armed_ = false;
    if (!advanced) {
        started_ = false;
        return PlaylistAction::None;
    }
    arm_window_if_needed();
    return PlaylistAction::Advance;
}

void PlaylistController::arm_window_if_needed() {
    if (!started_ || window_armed_) return;
    const int64_t now = clock_ ? clock_() : 0;
    const int64_t interval_ms = static_cast<int64_t>(config_.interval_seconds) * 1000;
    window_deadline_ms_ = now + interval_ms;
    window_armed_ = true;
    pending_switch_ = (interval_ms <= 0);
}

bool PlaylistController::interval_elapsed() const {
    if (!window_armed_) return false;
    const int64_t now = clock_ ? clock_() : 0;
    return now >= window_deadline_ms_;
}

bool PlaylistController::advance_index() {
    if (videos_.empty()) return false;

    if (config_.shuffle && videos_.size() > 1) {
        current_index_ = pick_next_shuffle_index();
        shuffle_prev_index_ = current_index_;
        shuffle_prev_valid_ = true;
        return true;
    }

    const std::size_t next = current_index_ + 1;
    if (next < videos_.size()) {
        current_index_ = next;
        return true;
    }
    if (config_.loop_playlist && !videos_.empty()) {
        current_index_ = 0;
        return true;
    }
    return false;
}

std::size_t PlaylistController::pick_next_shuffle_index() {
    if (videos_.size() <= 1) return 0;
    // Avoid immediate repetition when possible.
    if (videos_.size() == 2) {
        if (shuffle_prev_valid_ && shuffle_prev_index_ < videos_.size()) {
            return 1 - shuffle_prev_index_;
        }
        return (current_index_ == 0) ? 1 : 0;
    }

    std::uniform_int_distribution<std::size_t> dist(0, videos_.size() - 1);
    std::size_t candidate = current_index_;
    for (int attempts = 0; attempts < 16; ++attempts) {
        candidate = dist(rng_);
        if (candidate != current_index_) {
            return candidate;
        }
    }
    // Fallback (should be rare): pick the next index.
    return (current_index_ + 1) % videos_.size();
}

}  // namespace gwe::daemon
