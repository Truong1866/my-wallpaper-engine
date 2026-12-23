# Phase 7 – Initial Pause and Restart Report

Generated: **2026-12-23**

## Scope

Phase 7 goal: stop playback by terminating playback activity/process context, invalidate renderer resource, reinitialize playback when requested, ensure no stale frame/orphan processes.

This pass implements/verifies daemon-side pause/restart behavior. No Phase 8 features were added.

## Implementation / Existing Behavior Used

- `STOP` command (`native/daemon/main.cpp`) stops `GStreamerPlayer` (requests stop, joins worker thread, sets pipeline to NULL) and resets playlist state.
- `START` reinitializes playback (manual or playlist mode) and starts a fresh player worker.
- Daemon handles `SIGTERM`/`SIGINT` and unlinks Unix socket on exit.
- Renderer-side texture invalidation API exists: `gwe_dmabuf_content_clear()` in `native/renderer/gnome/dmabuf_content.c` (from Phase 3).

## Files Changed

No new code changes required specifically for Phase 7 in this pass beyond Phase 6 daemon wiring; this report documents executed verification.

Relevant files:
- `native/daemon/main.cpp`
- `native/daemon/playback/gstreamer_player.cpp`
- `native/renderer/gnome/dmabuf_content.c`

## Tests Executed

### Repeated restart smoke test (real decode)

Command (Python socket client, executed): 3 cycles of `SetVideo(/tmp/gwe_test.webm) -> Start -> wait FrameReady -> Stop (drain Ack)` against `./build/debug/gwe-daemon`.

Result:
- Cycle 0: SetVideo Ack, Start Ack, FrameReady received, Stop Ack
- Cycle 1: SetVideo Ack, Start Ack, FrameReady received, Stop Ack
- Cycle 2: SetVideo Ack, Start Ack, FrameReady received, Stop Ack
- Final `GET_STATE`: `Stopped` (state=0)
- SIGTERM: daemon exited cleanly (`exit 0`)

Exit code: `0`

### Existing daemon integration regression

```bash
./build/debug/gwe-daemon-integration-test ./build/debug/gwe-daemon /tmp/gwe_test.webm
```

Exit code: `0`

Observed: Start/Stop works, reconnect after disconnect works, SIGTERM clean shutdown and socket unlinked.

## Acceptance Criteria Status

- [x] Playback activity terminates on Stop (pipeline stopped, worker joined).
- [x] Daemon process terminates cleanly on SIGTERM.
- [x] Restart works repeatedly (3 Start/Stop cycles executed).
- [x] No orphan daemon process observed in executed test runs.
- [ ] Live GNOME Shell visual "no stale frame" validation not executed in this CLI-only pass (renderer clear API exists; needs live session test).

## Known Limitations

- "Pause" is implemented as stop/restart (process/pipeline teardown), not advanced pause/resume (deferred by roadmap).
- Extension-side native lifecycle wiring (disable/enable cleanup in real GNOME Shell session) still needs live validation.
