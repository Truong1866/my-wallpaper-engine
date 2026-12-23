# Development Principles and Engineering Rules

## 1. Research Before Implementation

Never implement an unverified graphics integration technique.

Before introducing a new API:
- Read its official documentation.
- Inspect the installed headers.
- Check its GNOME/Mutter version.
- Verify its availability at runtime.
- Create a minimal prototype.
- Record the result.

Do not build multiple modules around an unverified assumption.

## 2. Separation of Responsibilities

The project has three main execution domains.

### GNOME Extension

Responsible for:
- GNOME Shell lifecycle.
- Background actor management.
- Monitor geometry.
- User interface.
- Preferences.
- Playback commands.

Must not:
- Decode video.
- Perform blocking I/O.
- Map video frames to CPU memory.
- Run expensive video processing.

### Playback Daemon

Responsible for:
- GStreamer pipeline.
- Video decoding.
- Playlist management.
- Playback lifecycle.
- DMA-BUF export.
- Frame metadata.
- IPC.

Must not:
- Depend on GNOME Shell internal objects.
- Directly manipulate GNOME scene graph.

### Native Rendering Integration

Responsible for:
- DMA-BUF import.
- GPU texture management.
- Clutter/Cogl integration.
- Frame synchronization.
- Resource lifecycle.

Keep this component minimal.

## 3. Memory Management

- Prefer reference-counted buffer ownership.
- Never leak file descriptors.
- Do not close an FD while another component still owns it.
- Use bounded buffer pools.
- Avoid unnecessary allocation per frame.
- Avoid CPU mapping of GPU-oriented DMA-BUF memory.
- Never overwrite a buffer before the GPU has finished using it.
- Document synchronization assumptions.

## 4. Shared Rendering

- One decoder for all monitors.
- One source pipeline.
- Reuse GPU resources.
- Avoid duplicated texture allocation.
- Avoid Clutter.Clone unless a tested rendering limitation requires it.
- Prefer shared actor/content when supported.
- Do not assume multi-monitor composition is automatically zero-copy.

## 5. GNOME Shell Stability

- No decoder inside GNOME Shell.
- No blocking operations on the Shell main loop.
- No unbounded timers.
- Disconnect signals during disable().
- Destroy actors during cleanup.
- Handle extension enable/disable repeatedly.
- Handle daemon termination.
- Avoid monkey-patching internal GNOME functions.
- Isolate private API dependencies.

## 6. Coding Standards

### C++

- Use modern C++20.
- Prefer RAII.
- Use smart pointers where appropriate.
- Avoid raw owning pointers.
- Separate interfaces from implementations.
- Use explicit error handling.
- Avoid exceptions crossing C/GObject boundaries.
- Keep GStreamer callbacks safe with respect to thread ownership.

### GJS

- Use ES modules.
- Use classes for lifecycle-managed components.
- Use async operations for I/O.
- Avoid synchronous subprocess operations.
- Maintain clear signal and timer ownership.
- Avoid excessive coupling to Main internals.

### CMake

- Use modular CMake targets.
- Avoid global include_directories().
- Use target_include_directories().
- Link explicit dependencies.
- Keep tests independent from the GNOME Shell runtime where possible.
- Provide Debug and Release configurations.

## 7. Testing Policy

Every module must have a test strategy.

Unit tests:
- Playlist timing.
- EOS switching.
- IPC message parsing.
- Buffer metadata validation.
- Monitor geometry.
- Resource ownership.

Integration tests:
- GStreamer hardware decoding.
- DMA-BUF import.
- EGL rendering.
- GNOME actor rendering.
- Multi-monitor behavior.

Stress tests:
- Repeated start/stop.
- Repeated extension enable/disable.
- Repeated video switching.
- Monitor hotplug.
- Long-running playback.
- Daemon crash and restart.

## 8. Performance Measurement

Do not optimize based only on subjective observations.

Measure:
- CPU usage.
- GPU activity.
- Memory usage.
- Decoder count.
- Texture count.
- DMA-BUF allocation count.
- Frame queue length.
- Number of CPU mappings.
- Process count.
- File descriptor count.

Compare:
1. Software decoding.
2. Hardware decoding.
3. DMA-BUF transport.
4. Fallback memory-copy rendering.

Document test conditions and video characteristics.

## 9. Error Handling

All external boundaries must handle failure.

Examples:
- Missing video file.
- Unsupported codec.
- Decoder unavailable.
- DMA-BUF import failure.
- Unsupported DRM modifier.
- Invalid frame metadata.
- IPC disconnect.
- Daemon crash.
- Monitor removed.
- GNOME Shell extension disabled.

Provide useful error messages.

Never silently switch to an expensive CPU-copy path without reporting the fallback.

## 10. Scope Protection

Initial scope excludes:
- Adaptive FPS.
- Advanced pause/resume.
- Audio playback.
- Video effects.
- Per-monitor independent video sources.
- Advanced power optimization.

Do not implement deferred features unless explicitly requested.

## 11. AI Agent Working Rules

Before changing code:
1. Inspect the repository.
2. Read the relevant documentation.
3. Inspect current environment.
4. Check existing tests.
5. Identify the smallest task.

When implementing:
1. Change only necessary files.
2. Build.
3. Run relevant tests.
4. Inspect logs.
5. Report failures honestly.

Never:
- Delete user files without permission.
- Overwrite configuration without backup.
- Install system packages without approval.
- Change kernel parameters.
- Change the active graphics driver.
- Restart the graphical session without approval.
- Claim a test passed without executing it.

Keep a development log and update task status.

## 12. Decision Records

Important architectural changes must be documented as Architecture Decision Records (ADR).

Each ADR contains:
- Context.
- Problem.
- Options considered.
- Decision.
- Technical reasoning.
- Consequences.
- Verification evidence.

Do not silently replace the selected rendering architecture.
