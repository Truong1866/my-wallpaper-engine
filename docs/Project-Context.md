# GNOME Native Live Wallpaper Engine
## 1. Project Context

### 1.1. Project Overview

Develop a GNOME Shell Extension that provides animated video wallpapers on GNOME Wayland.

The project aims to provide an efficient native rendering architecture instead of relying on a conventional video player window placed behind desktop windows.

The implementation must prioritize:
- Hardware-accelerated video decoding.
- GPU-native frame transport.
- Minimal CPU/GPU memory copies.
- Shared video source across multiple monitors.
- Low resource consumption.
- Separation between GNOME Shell and video playback processes.
- Extensibility for future playback and power-management features.

This is a research-first engineering project. Technical feasibility must be verified before committing to complex implementation.

### 1.2. Target Environment

Primary target:
- OS: CachyOS / Arch Linux based.
- Desktop: GNOME Shell 51.x.
- Display protocol: Wayland.
- GPU: Intel Iris Xe Graphics.
- CPU: Intel Core i7-1355U.
- Graphics stack: Mesa, i915.
- Media acceleration: Intel Media Driver (iHD), VA-API.

The application must not assume that other GPU vendors or display servers behave identically.

### 1.3. Main Objective

Create a native GNOME background rendering system that receives decoded video frames and presents them through the GNOME scene graph.

The target pipeline is:

Video File
→ GStreamer Demuxer
→ Hardware Decoder (VA-API)
→ DMA-BUF Frame
→ Native GPU Importer
→ Shared GPU Texture
→ GNOME Background Rendering
→ Multiple Monitors

The target is zero-copy or near-zero-copy frame transport.

Do not claim zero-copy unless it is verified experimentally.

### 1.4. Multi-monitor Requirements

The system must use:
- One video source.
- One playback pipeline.
- One decoder instance.
- One shared frame pool.
- One shared GPU texture resource where technically possible.

Do not create one decoder per monitor.

Do not copy complete pixel buffers to CPU memory for each monitor.

Do not create independent frame buffers for each monitor unless required by a verified API limitation.

The initial implementation should investigate a single shared actor or shared rendering resource covering the virtual desktop area.

Each monitor must display the appropriate portion of the shared source.

Support:
- Different monitor resolutions.
- Different monitor positions.
- Different monitor scaling factors.
- Monitor hotplug and removal.
- Primary monitor changes.

The system must distinguish logical monitor coordinates from physical pixel dimensions.

### 1.5. Playback Requirements

Initial features:
- Play one video.
- Loop video.
- Stop playback.
- Restart playback.
- Start automatically when the extension is enabled.

Pause policy:
- Initially stop and terminate the playback process.
- Recreate the playback process when playback resumes.
- Do not implement sophisticated pause/resume state preservation in the first version.

FPS management:
- Do not implement adaptive FPS in the initial version.
- Use the source video's native playback timing.
- Keep the architecture extensible for future FPS policies.

### 1.6. Playlist Requirements

The application must support a video playlist.

Initial playlist modes:
- Sequential.
- Shuffle.
- Loop playlist.

A configurable switch interval determines when the application becomes eligible to change videos.

Important switching semantics:

1. Start a monotonic timer when a video starts.
2. If the switch interval expires before the current video reaches EOS, mark switching as pending.
3. Do not interrupt the current video.
4. If the video reaches EOS before the interval expires, loop it.
5. If the interval has expired, wait until the current playback reaches EOS.
6. Start the next video only at EOS.
7. Reset the timer after switching.

Example:

Video duration: 20 seconds.
Switch interval: 60 seconds.
Expected playback: 3 complete plays, then switch.

Video duration: 90 seconds.
Switch interval: 60 seconds.
Expected playback: one complete 90-second play, then switch.

Use `std::chrono::steady_clock` for timer calculations.

### 1.7. Architectural Constraints

- GJS must manage GNOME Shell integration.
- Video decoding must not run inside GNOME Shell.
- Native rendering integration must be isolated.
- GStreamer must run outside the Shell process.
- IPC must use a local Unix domain socket.
- DMA-BUF file descriptors must be transferred using SCM_RIGHTS where applicable.
- Frame metadata must include DRM FourCC, modifier, plane count, stride, offset, width and height.
- Buffer lifetime and GPU synchronization must be explicitly managed.
- No unbounded frame queues.
- No per-frame JSON or Base64 transfer.
- No unnecessary CPU mapping of DMA-BUF memory.

### 1.8. Important Technical Feasibility Gate

Do not assume that GJS or public Cogl APIs provide a direct, supported way to import arbitrary DMA-BUF frames into a Clutter Actor.

Investigate the exact GNOME 51 APIs and available integration mechanisms first.

In particular:
- Verify Cogl DMA-BUF import capabilities.
- Distinguish DMA-BUF export APIs from import APIs.
- Investigate EGL_EXT_image_dma_buf_import.
- Investigate whether an imported EGLImage can safely become a Cogl texture in the existing GNOME Shell rendering context.
- Investigate supported actor/content integration.
- Verify context ownership and GPU synchronization.

A native implementation may be required.

Do not use private Mutter APIs without documenting their version dependency and failure risks.

If direct integration is not feasible using supported interfaces, stop and produce a technical feasibility report before implementing an alternative.

### 1.9. Definition of Success

The first release is successful when:
- One video can be decoded through hardware acceleration.
- Frames can be imported into a GPU rendering resource without a CPU pixel-copy path.
- GNOME Shell can display the video as a background.
- Two monitors can use one shared source.
- The second monitor does not require another decoder.
- Playback can be stopped and restarted.
- Playlist switching respects EOS.
- The implementation is stable under repeated enable/disable cycles.
