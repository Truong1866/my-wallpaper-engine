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
    item_running_ = false;
    started_ = false;
    consecutive_start_failures_ = 0;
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
    item_running_ = false;
    pending_switch_ = false;
    window_armed_ = false;
    consecutive_start_failures_ = 0;
    return true;
}

void PlaylistController::stop() {
    started_ = false;
    item_running_ = false;
    pending_switch_ = false;
    window_armed_ = false;
}

void PlaylistController::on_video_started() {
    if (!started_) return;
    item_running_ = true;
    consecutive_start_failures_ = 0;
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

    if (config_.interval_seconds == 0) {
        pending_switch_ = true;
    } else {
        tick();
    }

    if (pending_switch_) {
        const bool advanced = advance_index();
        pending_switch_ = false;
        window_armed_ = false;
        item_running_ = false;
        if (!advanced) {
            started_ = false;
            return PlaylistAction::None;
        }
        // Do NOT arm the timer here; wait until on_video_started() for the new item.
        return PlaylistAction::Advance;
    }

    return PlaylistAction::RepeatCurrent;
}

PlaylistAction PlaylistController::on_startup_error() {
    if (!started_ || !has_video()) return PlaylistAction::None;

    ++consecutive_start_failures_;
    pending_switch_ = false;
    window_armed_ = false;
    item_running_ = false;

    if (consecutive_start_failures_ >= videos_.size()) {
        started_ = false;
        return PlaylistAction::None;
    }

    const bool advanced = advance_index();
    if (!advanced) {
        started_ = false;
        return PlaylistAction::None;
    }
    return PlaylistAction::Advance;
}

PlaylistAction PlaylistController::on_error() {
    if (!started_ || !has_video()) return PlaylistAction::None;

    if (!item_running_) {
        return on_startup_error();
    }

    const bool advanced = advance_index();
    pending_switch_ = false;
    window_armed_ = false;
    item_running_ = false;
    if (!advanced) {
        started_ = false;
        return PlaylistAction::None;
    }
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
    return (current_index_ + 1) % videos_.size();
}

}  // namespace gwe::daemon
