# Phase 6 – Playlist and Automatic Video Switching Report

Generated on **2026-12-23**.

---

## 1. Implementation

- **Native C++ Controller:** [playlist_controller.hpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/daemon/playlist/playlist_controller.hpp) / [playlist_controller.cpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/daemon/playlist/playlist_controller.cpp) (`gwe-playlist`)
- **Extension UI & Auto-Switch:** [autoSwitch.js](file:///home/truong/Documents/projects/gnome-wallpaper-engine/modules/autoSwitch.js), [indicator.js](file:///home/truong/Documents/projects/gnome-wallpaper-engine/indicator.js), [general.js](file:///home/truong/Documents/projects/gnome-wallpaper-engine/prefs/general.js), [org.gnome.shell.extensions.gnome-wallpaper-engine.gschema.xml](file:///home/truong/Documents/projects/gnome-wallpaper-engine/schemas/org.gnome.shell.extensions.gnome-wallpaper-engine.gschema.xml)

## 2. Fixes Applied from `docs/issue/phase-06-playlist.md`

1. **Timer armed at `ItemStarted` (`on_video_started()`):** Removed premature timer arming from `start()`, `on_eos()`, and `on_error()` so decoder initialization / startup latency never eats into the switch interval.
2. **Startup failure vs. mid-playback failure separation:** Added `on_startup_error()` and `consecutive_start_failures_` (reset only on `on_video_started()`), halting playback if all items fail startup consecutively.

## 3. Unit Test Results (`gwe-playlist-unit-test`)

`ctest --preset debug` → `playlist_unit_test` **Passed (`0.00 sec`)**:
- Roadmap timing table (`20s/60s → 3 plays`, `90s/60s → 1 play`, `120s/60s → 1 play`, `15s/60s → 4 plays`)
- Timer expiration mid-playback marks `pending_switch` without interrupting; switches at EOS
- EOS before timer expiration repeats current video
- Startup delay before `on_video_started()` does not consume switch interval
- Empty playlist, single-item playlist, non-looping playlist end
- Missing/corrupted item startup failure advances and caps consecutive failures at `videos_.size()`
- Shuffle avoids immediate repetition
