#include "playlist_controller.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

using gwe::daemon::PlaylistAction;
using gwe::daemon::PlaylistConfig;
using gwe::daemon::PlaylistController;

struct FakeClock {
    int64_t now_ms = 0;
    int64_t operator()() const { return now_ms; }
};

std::size_t count_plays_until_switch(const std::string& video,
                                     int video_seconds,
                                     int interval_seconds) {
    FakeClock clock;
    PlaylistController ctrl([&]() { return clock.now_ms; });
    PlaylistConfig cfg;
    cfg.interval_seconds = static_cast<uint32_t>(interval_seconds);
    cfg.shuffle = false;
    cfg.loop_playlist = true;
    ctrl.set_config(cfg);
    ctrl.set_videos({video});

    bool started = ctrl.start();
    assert(started);
    ctrl.on_video_started();

    std::size_t plays = 0;
    for (int safety = 0; safety < 1000; ++safety) {
        clock.now_ms += static_cast<int64_t>(video_seconds) * 1000;
        ctrl.tick();  // timer may expire during playback (no interruption)
        const PlaylistAction action = ctrl.on_eos();
        ++plays;
        if (action == PlaylistAction::Advance) {
            return plays;
        }
        assert(action == PlaylistAction::RepeatCurrent);
        ctrl.on_video_started();
    }
    assert(false && "switch did not happen");
    return 0;
}

void test_roadmap_timing_cases() {
    // | Video length | Switch interval | Expected |
    // | 20s | 60s | Switch after 3 complete plays |
    // | 90s | 60s | Switch after 90s (1 play) |
    // | 120s | 60s | Switch after 120s (1 play) |
    // | 15s | 60s | Switch after 4 complete plays |
    assert(count_plays_until_switch("a.mp4", 20, 60) == 3);
    assert(count_plays_until_switch("a.mp4", 90, 60) == 1);
    assert(count_plays_until_switch("a.mp4", 120, 60) == 1);
    assert(count_plays_until_switch("a.mp4", 15, 60) == 4);
}

void test_timer_expiration_during_playback_does_not_interrupt() {
    FakeClock clock;
    PlaylistController ctrl([&]() { return clock.now_ms; });
    PlaylistConfig cfg;
    cfg.interval_seconds = 60;
    cfg.loop_playlist = true;
    ctrl.set_config(cfg);
    ctrl.set_videos({"long.mp4", "next.mp4"});
    assert(ctrl.start());
    ctrl.on_video_started();

    // Timer expires mid-playback.
    clock.now_ms = 61 * 1000;
    ctrl.tick();
    assert(ctrl.pending_switch());
    assert(*ctrl.current_video() == "long.mp4");

    // EOS happens later; only then we advance.
    clock.now_ms = 90 * 1000;
    const PlaylistAction action = ctrl.on_eos();
    assert(action == PlaylistAction::Advance);
    assert(*ctrl.current_video() == "next.mp4");
    assert(!ctrl.pending_switch());
}

void test_eos_before_timer_expiration_repeats() {
    FakeClock clock;
    PlaylistController ctrl([&]() { return clock.now_ms; });
    PlaylistConfig cfg;
    cfg.interval_seconds = 60;
    cfg.loop_playlist = true;
    ctrl.set_config(cfg);
    ctrl.set_videos({"short.mp4", "next.mp4"});
    assert(ctrl.start());
    ctrl.on_video_started();

    clock.now_ms = 20 * 1000;
    ctrl.tick();
    assert(!ctrl.pending_switch());
    const PlaylistAction action = ctrl.on_eos();
    assert(action == PlaylistAction::RepeatCurrent);
    assert(*ctrl.current_video() == "short.mp4");
}

void test_empty_playlist() {
    FakeClock clock;
    PlaylistController ctrl([&]() { return clock.now_ms; });
    ctrl.set_videos({});
    assert(!ctrl.start());
    assert(ctrl.current_video() == nullptr);
    assert(ctrl.on_eos() == PlaylistAction::None);
}

void test_one_item_playlist() {
    FakeClock clock;
    PlaylistController ctrl([&]() { return clock.now_ms; });
    PlaylistConfig cfg;
    cfg.interval_seconds = 10;
    cfg.loop_playlist = true;
    ctrl.set_config(cfg);
    ctrl.set_videos({"only.mp4"});
    assert(ctrl.start());
    ctrl.on_video_started();

    clock.now_ms = 5 * 1000;
    assert(ctrl.on_eos() == PlaylistAction::RepeatCurrent);
    ctrl.on_video_started();

    clock.now_ms = 11 * 1000;
    ctrl.tick();
    // With one item, advancing wraps to same item when looping.
    const PlaylistAction action = ctrl.on_eos();
    assert(action == PlaylistAction::Advance);
    assert(*ctrl.current_video() == "only.mp4");
}

void test_missing_or_corrupted_video_advances() {
    FakeClock clock;
    PlaylistController ctrl([&]() { return clock.now_ms; });
    PlaylistConfig cfg;
    cfg.interval_seconds = 60;
    cfg.loop_playlist = true;
    ctrl.set_config(cfg);
    ctrl.set_videos({"missing.mp4", "ok.mp4"});
    assert(ctrl.start());
    assert(*ctrl.current_video() == "missing.mp4");
    assert(!ctrl.window_armed());

    const PlaylistAction action = ctrl.on_startup_error();
    assert(action == PlaylistAction::Advance);
    assert(*ctrl.current_video() == "ok.mp4");
    assert(ctrl.consecutive_start_failures() == 1);
    assert(!ctrl.window_armed());

    ctrl.on_video_started();
    assert(ctrl.consecutive_start_failures() == 0);
    assert(ctrl.window_armed());
}

void test_startup_delay_does_not_consume_interval() {
    FakeClock clock;
    PlaylistController ctrl([&]() { return clock.now_ms; });
    PlaylistConfig cfg;
    cfg.interval_seconds = 60;
    cfg.loop_playlist = true;
    ctrl.set_config(cfg);
    ctrl.set_videos({"a.mp4", "b.mp4"});

    assert(ctrl.start());
    assert(!ctrl.window_armed());

    // 5 seconds spent initializing decoder before ItemStarted.
    clock.now_ms = 5 * 1000;
    ctrl.tick();
    assert(!ctrl.pending_switch());

    ctrl.on_video_started();
    assert(ctrl.window_armed());

    // 59 seconds after ItemStarted (t=64s): still not expired!
    clock.now_ms = 64 * 1000;
    ctrl.tick();
    assert(!ctrl.pending_switch());

    // 60 seconds after ItemStarted (t=65s): now expired.
    clock.now_ms = 65 * 1000;
    ctrl.tick();
    assert(ctrl.pending_switch());
    assert(ctrl.on_eos() == PlaylistAction::Advance);
    assert(!ctrl.window_armed());
}

void test_all_items_failing_startup_halts_playlist() {
    FakeClock clock;
    PlaylistController ctrl([&]() { return clock.now_ms; });
    PlaylistConfig cfg;
    cfg.interval_seconds = 60;
    cfg.loop_playlist = true;
    ctrl.set_config(cfg);
    ctrl.set_videos({"bad1.mp4", "bad2.mp4"});
    assert(ctrl.start());

    assert(ctrl.on_startup_error() == PlaylistAction::Advance);
    assert(ctrl.on_startup_error() == PlaylistAction::None);
}

void test_non_looping_playlist_ends() {
    FakeClock clock;
    PlaylistController ctrl([&]() { return clock.now_ms; });
    PlaylistConfig cfg;
    cfg.interval_seconds = 0;  // switch on every EOS
    cfg.loop_playlist = false;
    ctrl.set_config(cfg);
    ctrl.set_videos({"a.mp4", "b.mp4"});
    assert(ctrl.start());
    ctrl.on_video_started();

    assert(ctrl.on_eos() == PlaylistAction::Advance);
    assert(*ctrl.current_video() == "b.mp4");
    ctrl.on_video_started();

    // Last item, no loop => no advance.
    assert(ctrl.on_eos() == PlaylistAction::None);
}

void test_shuffle_avoids_immediate_repetition() {
    FakeClock clock;
    PlaylistController ctrl([&]() { return clock.now_ms; });
    PlaylistConfig cfg;
    cfg.interval_seconds = 0;  // advance every EOS
    cfg.shuffle = true;
    cfg.loop_playlist = true;
    ctrl.set_config(cfg);
    ctrl.set_videos({"a.mp4", "b.mp4", "c.mp4"});
    assert(ctrl.start());
    ctrl.on_video_started();

    std::string prev = *ctrl.current_video();
    for (int i = 0; i < 20; ++i) {
        const PlaylistAction action = ctrl.on_eos();
        assert(action == PlaylistAction::Advance);
        const std::string cur = *ctrl.current_video();
        assert(cur != prev);
        prev = cur;
        ctrl.on_video_started();
    }
}

}  // namespace

int main() {
    test_roadmap_timing_cases();
    test_timer_expiration_during_playback_does_not_interrupt();
    test_eos_before_timer_expiration_repeats();
    test_empty_playlist();
    test_one_item_playlist();
    test_missing_or_corrupted_video_advances();
    test_startup_delay_does_not_consume_interval();
    test_all_items_failing_startup_halts_playlist();
    test_non_looping_playlist_ends();
    test_shuffle_avoids_immediate_repetition();
    std::cout << "playlist_unit_test: all tests passed\n";
    return 0;
}
