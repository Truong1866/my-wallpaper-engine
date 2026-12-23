# Implementation Roadmap and Testing Specification

## Development Policy

All implementation tasks must be completed in order.

Every milestone must include:
1. Implementation.
2. CLI verification.
3. Test evidence.
4. A short implementation report.
5. Known limitations.

Do not continue to the next milestone if the current milestone has failed its acceptance criteria.

---

## Phase 0 – Environment Discovery

### Tasks

- Inspect OS and kernel.
- Inspect GNOME Shell version.
- Verify Wayland session.
- Inspect GPU and active kernel driver.
- Inspect VA-API driver.
- Inspect installed GStreamer plugins.
- Inspect available Mutter, Clutter and Cogl development interfaces.
- Check whether the required DMA-BUF and EGL extensions are available.

### CLI Tests

```bash
cat /etc/os-release
uname -a

gnome-shell --version

echo "$XDG_SESSION_TYPE"

lspci -nnk | grep -A4 -E 'VGA|Display|3D'

vainfo

gst-inspect-1.0 --version
gst-inspect-1.0 va
gst-inspect-1.0 vah264dec

pkg-config --list-all | grep -E 'mutter|clutter|cogl|gstreamer|egl'
```

Check relevant development packages:

```bash
pkg-config --modversion gstreamer-1.0
pkg-config --modversion gstreamer-video-1.0
pkg-config --modversion gstreamer-gl-1.0
pkg-config --modversion egl
pkg-config --modversion gl
```

Some package names or pkg-config modules may differ by distribution and GNOME build.

### Acceptance Criteria

- GNOME version is identified.
- Session type is Wayland.
- Active Intel driver is identified.
- VA-API initialization succeeds.
- Available video decoder plugins are identified.
- Relevant development headers and libraries are identified.

Deliverable: `docs/environment-report.md`.

---

## Phase 1 – GStreamer Hardware Decoding Prototype

### Tasks

1. Create a minimal GStreamer application.
2. Open a local video.
3. Inspect the selected decoder.
4. Verify hardware decoding.
5. Inspect negotiated output caps.
6. Determine whether the decoder exports DMA-BUF memory.
7. Inspect DRM format and modifier.
8. Inspect plane metadata.
9. Measure CPU and memory usage.

Do not implement GNOME integration in this phase.

### CLI Tests

Inspect available elements:

```bash
gst-inspect-1.0 va
gst-inspect-1.0 vah264dec
gst-inspect-1.0 vadecodebin
gst-inspect-1.0 appsink
gst-inspect-1.0 glupload
```

Test VA-API decoding:

```bash
GST_DEBUG=2 \
gst-launch-1.0 -v \
  filesrc location=sample.mp4 ! \
  qtdemux ! h264parse ! \
  vah264dec ! \
  fakesink
```

The example assumes an H.264 MP4 source and an available H.264 VA decoder. Select the appropriate parser and decoder for other codecs.

Inspect the negotiated caps and memory features:

```bash
GST_DEBUG="GST_CAPS:6,GST_MEMORY:6" \
gst-launch-1.0 -v \
  filesrc location=sample.mp4 ! \
  decodebin ! \
  fakesink
```

This is a diagnostic test, not proof that DMA-BUF export works.

### Acceptance Criteria

- Video decoding succeeds.
- Hardware decoder selection is verified.
- Output memory type is identified.
- DMA-BUF availability is explicitly verified.
- DRM FourCC and modifier are recorded if available.
- Unsupported formats are documented.
- No assumption that all codecs produce the same DMA-BUF format.

Deliverable: `docs/gstreamer-prototype-report.md`.

---

## Phase 2 – DMA-BUF Import and GPU Rendering Prototype

### Tasks

1. Implement a minimal native rendering test.
2. Receive a DMA-BUF from a producer.
3. Import the buffer through a verified EGL or graphics integration path.
4. Handle multi-plane formats.
5. Handle DRM modifiers.
6. Create a GPU texture.
7. Render the texture.
8. Verify synchronization.
9. Verify correct cleanup and FD ownership.

First build an independent EGL/OpenGL prototype.

Do not integrate with GNOME Shell until the independent prototype works.

### Important Constraints

- Never assume NV12 is the only supported format.
- Never assume one FD per frame.
- Never assume one FD per plane.
- Never assume stride equals width.
- Never ignore DRM modifiers.
- Never read non-linear DMA-BUF memory as ordinary linear pixels.
- Never reuse a buffer while the GPU is still reading it.
- Never close an FD before ownership has been transferred or retained correctly.

### CLI Tests

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug

cmake --build build

ctest --test-dir build --output-on-failure
```

Use a test producer to generate or export frames.

Record:
- Imported format.
- Modifier.
- Plane count.
- Import success/failure.
- CPU mapping count.
- Texture creation count.
- Buffer allocation count.
- Synchronization errors.

### Acceptance Criteria

- GPU rendering works.
- The source DMA-BUF is imported without copying its pixel payload to CPU memory.
- Format and modifier handling are verified.
- Buffer lifetime is correct.
- No unbounded memory growth occurs.

Deliverable: `docs/dmabuf-import-report.md`.

---

## Phase 3 – Native GNOME Rendering Integration

### Tasks

1. Investigate GNOME Shell 51 Clutter/Cogl APIs.
2. Identify a supported actor/content integration method.
3. Build a minimal native integration component if required.
4. Expose only the necessary operations to GJS.
5. Display a test texture in GNOME Shell.
6. Verify rendering and cleanup.
7. Verify compatibility with the Shell's graphics context.

Do not expose a large native API to GJS.

Keep the interface small and version-aware.

### CLI Tests

```bash
gjs --version
gnome-shell --version

journalctl --user -f
```

Use GNOME Shell extension tooling:

```bash
gnome-extensions list
gnome-extensions info <extension-uuid>
gnome-extensions enable <extension-uuid>
gnome-extensions disable <extension-uuid>
```

On Wayland, restarting GNOME Shell may require logging out and logging back in.

### Acceptance Criteria

- A native test texture is visible in the desktop background.
- No separate video-player window is used.
- Shell does not crash during enable/disable.
- Native resources are released correctly.
- GNOME 51 compatibility is demonstrated.

Deliverable: `docs/gnome-rendering-report.md`.

---

## Phase 4 – Multi-monitor Shared Rendering

### Tasks

1. Query monitor geometry.
2. Build the virtual desktop bounds.
3. Create a shared rendering resource.
4. Attach one logical background renderer.
5. Render the correct viewport on each monitor.
6. Test different resolutions.
7. Test fractional scaling.
8. Test monitor hotplug.
9. Test primary monitor changes.

### Required Scenarios

- One 1920x1080 monitor.
- Two 1920x1080 monitors.
- Two monitors with different resolutions.
- Two monitors with different scaling.
- Monitors arranged horizontally.
- Monitors arranged vertically.
- One monitor disconnected during playback.

### Acceptance Criteria

- One decoder instance.
- One playback source.
- Shared texture where supported.
- No duplicate CPU frame buffers per monitor.
- Correct geometry and crop.
- No stale actors after monitor changes.

Deliverable: `docs/multimonitor-report.md`.

---

## Phase 5 – Playback Controller and IPC

### Tasks

- Implement the playback daemon.
- Implement Unix domain socket IPC.
- Implement process lifecycle management.
- Implement playback state reporting.
- Implement start and stop.
- Implement error reporting.
- Implement FD transfer using SCM_RIGHTS if required by the rendering transport.

### Commands

```text
START
STOP
SET_VIDEO
SET_PLAYLIST
GET_STATE
FRAME_READY
EOS
ERROR
```

The protocol must be versioned.

### Acceptance Criteria

- Extension can start and stop playback.
- Daemon crashes do not crash GNOME Shell.
- IPC disconnects are handled.
- File descriptors do not leak.
- Invalid commands are rejected safely.

Deliverable: `docs/ipc-report.md`.

---

## Phase 6 – Playlist and Automatic Video Switching

### Tasks

- Implement sequential playback.
- Implement shuffle.
- Implement playlist looping.
- Implement switch interval.
- Implement pending-switch state.
- Implement EOS-driven switching.

### Required Tests

Test these cases:

| Video length | Switch interval | Expected |
|---:|---:|---|
| 20s | 60s | Switch after 3 complete plays |
| 90s | 60s | Switch after 90s |
| 120s | 60s | Switch after 120s |
| 15s | 60s | Switch after 4 complete plays |

Also test:
- Empty playlist.
- One-item playlist.
- Missing video.
- Corrupted video.
- EOS received before timer expiration.
- Timer expiration during playback.
- Shuffle without immediate repetition where possible.

Use a fake clock in unit tests instead of waiting real minutes.

### Acceptance Criteria

- No video is interrupted by the switch timer.
- The next video starts only after EOS when switching is pending.
- Timer resets correctly.
- Playlist state remains consistent after errors.

Deliverable: `docs/playlist-report.md`.

---

## Phase 7 – Initial Pause and Restart

### Tasks

- Stop playback by terminating the playback process.
- Remove or invalidate the current renderer resource.
- Reinitialize playback when requested.
- Ensure that no stale frame is displayed.
- Ensure that no orphan processes remain.

Advanced pause/resume is explicitly deferred.

### Acceptance Criteria

- Playback process terminates.
- GPU resources are released.
- Restart works repeatedly.
- Extension disable always cleans up resources.

---

## Phase 8 – Future Enhancements (Not Initial Scope)

Do not implement these features before the previous phases are stable:

- Adaptive FPS.
- Dynamic video resolution.
- Pause/resume without process restart.
- Advanced power policies.
- Advanced frame scheduling.
- Per-monitor independent crop and scaling settings.
- Audio support.

---

## Testing and Reporting Rules

Every phase must provide:
- Commands executed.
- Exit codes.
- Relevant logs.
- Test results.
- Known limitations.
- Files changed.
- Remaining tasks.

Never report a feature as working based only on successful compilation.
