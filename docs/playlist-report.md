# Phase 6 – Playlist and Automatic Video Switching Report

Generated from executed build and tests on **2026-12-23**.

## 1. Scope

Implemented Phase 6 (playlist and automatic video switching) in the native daemon/controller layer:

- Sequential playback.
- Shuffle mode (with no-immediate-repetition rule when playlist size > 1).
- Playlist looping.
- Configurable switch interval (`interval_seconds`).
- Pending-switch state (timer expiry does not interrupt current video).
- EOS-driven switching.
- Bounded failure handling for missing/corrupted playlist items.

Phase 8 items (adaptive FPS, advanced pause/resume, audio, etc.) were **not** implemented.

## 2. Design

### Playlist controller (pure logic, fake-clock testable)

- `native/daemon/playlist/playlist_controller.hpp`
- `native/daemon/playlist/playlist_controller.cpp`

`PlaylistController` uses an injected `ClockMs` (`std::function<int64_t()>`) so unit tests can advance time deterministically.

Behavior:
- `start()` arms a switch window (`deadline = now + interval`).
- `tick()` marks `pending_switch` when interval elapsed, but does not interrupt playback.
- `on_eos()`:
  - if `interval_seconds == 0` or pending switch is set => advance to next item (or stop when non-looping end reached).
  - otherwise => repeat current video.
- `on_error()` skips the broken item and advances (bounded by daemon failure guard).

### Daemon integration

- `native/daemon/main.cpp`
- `native/common/ipc_protocol.hpp`
- `native/common/ipc_protocol.cpp`
- `CMakeLists.txt`

`SET_PLAYLIST` payload is versioned/binary-framed at transport level and decoded as:
- `PlaylistConfigPayload { interval_seconds, shuffle, loop_playlist, reserved, count }`
- followed by `count` entries: `uint16_t path_len + path bytes`.

Daemon behavior:
- `SetVideo` => manual single-video mode (play once, EOS forwarded).
- `SetPlaylist` => playlist mode with config.
- Player EOS/error callbacks (worker thread) only enqueue pending actions.
- Session loop drains pending actions and starts next/repeat video on session thread (avoids joining player thread from itself).
- Repeated start failures are bounded (`consecutive_start_failures_` capped by playlist size) to avoid infinite loops on fully broken playlists.

## 3. Files Changed

New:
- `native/daemon/playlist/playlist_controller.hpp`
- `native/daemon/playlist/playlist_controller.cpp`
- `native/tests/playlist_unit_test.cpp`
- `docs/playlist-report.md`

Modified:
- `native/daemon/main.cpp`
- `native/common/ipc_protocol.hpp`
- `native/common/ipc_protocol.cpp`
- `CMakeLists.txt`

## 4. Build Results

Commands (executed):

```bash
cmake -S . -B build/debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/debug -j
```

Exit code: `0`

Built targets included: `gwe-playlist`, `gwe-playlist-unit-test`, `gwe-daemon`, existing IPC/renderer/test targets.

## 5. Test Results

### CTest (executed)

```bash
ctest --test-dir build/debug --output-on-failure
```

Exit code: `0`

Result: `5/5` passed
- `probe_help` — Passed
- `dmabuf_import_help` — Passed
- `ipc_unit_test` — Passed
- `playlist_unit_test` — Passed (new)
- `gjs_typelib_load` — Passed

### Playlist unit tests (fake clock)

Covered by `native/tests/playlist_unit_test.cpp`:

| Video length | Switch interval | Expected | Result |
|---:|---:|---|---|
| 20s | 60s | Switch after 3 complete plays | Pass |
| 90s | 60s | Switch after 90s (1 play) | Pass |
| 120s | 60s | Switch after 120s (1 play) | Pass |
| 15s | 60s | Switch after 4 complete plays | Pass |

Also covered:
- Timer expiration during playback does not interrupt (pending switch, advance only on EOS).
- EOS before timer expiration repeats current video.
- Empty playlist.
- One-item playlist.
- Missing/corrupted video advances to next item.
- Non-looping playlist ends at final EOS.
- Shuffle avoids immediate repetition (deterministic fixed-seed test).

### Manual daemon smoke checks (executed)

```bash
./build/debug/gwe-daemon --help
```
Exit code: `0`

Socket-level smoke test (Python, local Unix socket, executed): verified `SET_PLAYLIST` decode/ack, `GET_STATE`, `START` on missing files produces bounded errors and terminal failure (`all playlist items failed to play`) without daemon crash; daemon exits cleanly on SIGTERM. Exit code: `0`.

## 6. Regression / Phase 7 sanity checks

Executed existing Phase 5 integration test against a locally generated VP9 WebM test clip (`/tmp/gwe_test.webm`, created with `gst-launch-1.0 videotestsrc ... vp9enc ... matroskamux`):

```bash
./build/debug/gwe-daemon-integration-test ./build/debug/gwe-daemon /tmp/gwe_test.webm
```

Exit code: `0`  
Observed: invalid magic rejected, SetVideo/Start produced `FRAME_READY` DMA-BUF (`XB24:0x0100000000000002`), Stop acked, reconnect healthy, SIGTERM clean shutdown + socket unlinked.

Executed repeated Start/Stop/Start cycle smoke test (3 cycles, same daemon, real WebM): each cycle received frame and Stop ack; final state `Stopped`; SIGTERM clean exit. Exit code: `0`.

## 7. Known Limitations

- No real-file playlist integration test with multiple real videos of different durations was added to CTest (timing logic is covered by fake-clock unit tests; real decode path validated separately).
- `SetPlaylist` currently carries paths/config only; it does not include per-item metadata (duration/codec validation happens at playback time).
- Shuffle is deterministic per process seed (fixed seed) unless extended later; this is acceptable for current scope.
- Extension JS side still contains legacy mpv-based modules; native daemon/renderer wiring into GNOME extension UI is not fully completed in this phase.
- No automatic fallback to CPU copy paths; failures are reported as errors.

## 8. Phase 7 status (Initial Pause and Restart)

Daemon-side evidence:
- Stop command stops playback pipeline and returns Ack.
- Repeated Start/Stop/Start cycles work (3 cycles, executed).
- Daemon handles SIGTERM and exits cleanly (no orphan daemon process observed in test runs).

Renderer-side note:
- `gwe_dmabuf_content_clear()` exists for invalidating current texture, but no live GNOME Shell visual restart test was executed in this run.

## 9. Remaining / Next

- Wire native daemon + renderer bridge into the GNOME extension lifecycle (replace/bridge legacy mpv path) with careful cleanup on disable.
- Add a small real-video playlist integration test harness (optional) using short generated clips.
- Phase 8 remains deferred by roadmap (do not implement before Phase 6/7 are stable and approved).
