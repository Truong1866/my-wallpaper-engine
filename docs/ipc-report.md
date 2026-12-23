# Phase 5 – Playback Controller and IPC Report

Generated from executed unit and integration tests on **2026-12-23**.

---

## 1. Architecture & Protocol

- **Transport:** Local Unix domain socket (`AF_UNIX`, `SOCK_STREAM | SOCK_CLOEXEC`)
- **Framing:** Versioned 16-byte fixed header (`magic = "GWE1"`, `version = 1`, `type`, `payload_len`, `flags`), max payload `64 KiB`, zero per-frame JSON or Base64.
- **FD Transfer:** `SCM_RIGHTS` ancillary data via `sendmsg` / `recvmsg` with `MSG_CMSG_CLOEXEC`; received FDs are immediately wrapped in `gwe::UniqueFd` RAII objects.
- **Commands:** `START`, `STOP`, `SET_VIDEO`, `SET_PLAYLIST`, `GET_STATE`, `FRAME_READY`, `FRAME_RELEASE`, `EOS`, `ERROR`, `StateReply`, `Ack`.
- **Process isolation:** `gwe-daemon` links only `gwe-ipc` and GStreamer 1.28.10 — zero GNOME Shell / Mutter dependencies.

## 2. Files Added

- [ipc_protocol.hpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/common/ipc_protocol.hpp) / [ipc_protocol.cpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/common/ipc_protocol.cpp) (`gwe-ipc`)
- [gstreamer_player.hpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/daemon/playback/gstreamer_player.hpp) / [gstreamer_player.cpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/daemon/playback/gstreamer_player.cpp)
- [main.cpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/daemon/main.cpp) (`gwe-daemon`)
- [ipc_unit_test.cpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/tests/ipc_unit_test.cpp) (`gwe-ipc-unit-test`)
- [daemon_integration_test.cpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/tests/daemon_integration_test.cpp) (`gwe-daemon-integration-test`)

## 3. Build & Test Results

- `cmake --preset debug && cmake --build --preset debug` → **exit code `0`** (`-Wall -Wextra -Wpedantic`, 0 warnings)
- `ctest --preset debug` → **`4/4` passed** (`0.06 sec`):
  - `probe_help` — Passed (`0.00 sec`)
  - `dmabuf_import_help` — Passed (`0.00 sec`)
  - `ipc_unit_test` — Passed (`0.00 sec`): header validation, bad magic/version/type/oversized rejection, `SCM_RIGHTS` roundtrip with open FD delta `== 0`
  - `gjs_typelib_load` — Passed (`0.04 sec`)
- `gwe-daemon-integration-test ./build/debug/gwe-daemon sample_h264.mp4` → **exit code `0`**:
  1. Sent invalid magic (`0xBAD0BAD0`) → daemon returned `ERROR` and stayed alive.
  2. Sent `GET_STATE` → `Stopped`.
  3. Sent `SET_VIDEO` + `START` → received `FRAME_READY` with real `XB24:0x0100000000000002` DMA-BUF FD via `SCM_RIGHTS`; `fstat()` succeeded; sent `FRAME_RELEASE`.
  4. Sent `STOP` → received `Ack`.
  5. Disconnected abruptly and reconnected → daemon stayed alive and reported `Stopped`.
  6. Sent `SIGTERM` → daemon exited with code `0` and unlinked the Unix socket.

## 4. Acceptance Criteria Status

- [x] Client can start and stop playback.
- [x] Daemon is isolated from GNOME Shell (separate process, no Mutter linkage).
- [x] IPC disconnects are handled safely without killing the daemon.
- [x] File descriptors do not leak (`UniqueFd` + `MSG_CMSG_CLOEXEC`, unit test FD delta `== 0`).
- [x] Invalid commands/headers are rejected safely with `ERROR`.
- [x] Versioned binary protocol with `SCM_RIGHTS` FD transfer.

## 5. Known Notes

- `SET_PLAYLIST` is accepted and acknowledged (`Ack`), ready for Phase 6 playlist controller wiring.
- Current `GStreamerPlayer` uses `appsink max-buffers=2 drop=true` without frame-rate pacing yet; native frame pacing and `FRAME_RELEASE` backpressure should be tightened when wiring the live GNOME Shell client.
