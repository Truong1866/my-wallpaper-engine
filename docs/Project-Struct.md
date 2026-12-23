# Project Structure Specification

## 1. Design Philosophy

Use the GNOME Wallpaper Engine repository as the organizational reference.

Preserve the separation between:
- Extension entry point.
- Functional modules.
- Preferences UI.
- GSettings schemas.
- Assets.
- Build and release scripts.

Extend the structure to support:
- Native C++ components.
- GStreamer daemon.
- DMA-BUF integration.
- IPC.
- Unit and integration tests.
- Technical documentation.

Do not put all implementation files into a single modules directory.

---

## 2. Proposed Repository Tree

```text
live-wallpaper-engine/
│
├── extension.js
├── indicator.js
├── prefs.js
├── metadata.json
├── stylesheet.css
│
├── modules/
│   │
│   ├── core/
│   │   ├── wallpaperManager.js
│   │   ├── lifecycleManager.js
│   │   ├── stateManager.js
│   │   └── configManager.js
│   │
│   ├── renderer/
│   │   ├── backgroundManager.js
│   │   ├── backgroundActor.js
│   │   ├── monitorManager.js
│   │   ├── viewportManager.js
│   │   └── nativeRendererBridge.js
│   │
│   ├── playback/
│   │   ├── playbackManager.js
│   │   ├── playbackController.js
│   │   ├── playbackState.js
│   │   └── playbackEvents.js
│   │
│   ├── daemon/
│   │   ├── daemonManager.js
│   │   ├── ipcClient.js
│   │   └── protocol.js
│   │
│   ├── playlist/
│   │   ├── playlistManager.js
│   │   ├── playlistModel.js
│   │   └── switchScheduler.js
│   │
│   ├── settings/
│   │   └── settingsManager.js
│   │
│   └── utils/
│       ├── logger.js
│       ├── fileUtils.js
│       └── cleanup.js
│
├── prefs/
│   ├── preferences.js
│   ├── pages/
│   │   ├── generalPage.js
│   │   ├── playlistPage.js
│   │   └── displayPage.js
│   └── widgets/
│
├── schemas/
│   └── org.gnome.shell.extensions.live-wallpaper.gschema.xml
│
├── assets/
│   ├── icons/
│   ├── images/
│   └── thumbnails/
│
├── native/
│   │
│   ├── daemon/
│   │   ├── main.cpp
│   │   │
│   │   ├── core/
│   │   │   ├── application.cpp
│   │   │   └── application.hpp
│   │   │
│   │   ├── playback/
│   │   │   ├── playback_engine.cpp
│   │   │   ├── playback_engine.hpp
│   │   │   └── pipeline_manager.cpp
│   │   │
│   │   ├── decoder/
│   │   │   ├── decoder_manager.cpp
│   │   │   └── decoder_manager.hpp
│   │   │
│   │   ├── dmabuf/
│   │   │   ├── dmabuf_exporter.cpp
│   │   │   ├── dmabuf_metadata.hpp
│   │   │   ├── buffer_pool.cpp
│   │   │   └── buffer_pool.hpp
│   │   │
│   │   ├── playlist/
│   │   │   ├── playlist_manager.cpp
│   │   │   └── switch_scheduler.cpp
│   │   │
│   │   └── ipc/
│   │       ├── ipc_server.cpp
│   │       ├── ipc_protocol.hpp
│   │       └── fd_transport.cpp
│   │
│   ├── renderer/
│   │   ├── core/
│   │   ├── egl/
│   │   │   ├── egl_context.cpp
│   │   │   └── egl_image_importer.cpp
│   │   │
│   │   ├── gpu/
│   │   │   ├── texture_manager.cpp
│   │   │   └── frame_sync.cpp
│   │   │
│   │   └── gnome/
│   │       ├── clutter_renderer.cpp
│   │       └── actor_integration.cpp
│   │
│   └── common/
│       ├── types/
│       ├── protocol/
│       └── logging/
│
├── tests/
│   ├── unit/
│   │   ├── playlist/
│   │   ├── ipc/
│   │   ├── metadata/
│   │   └── monitor/
│   │
│   ├── integration/
│   │   ├── gstreamer/
│   │   ├── dmabuf/
│   │   ├── egl/
│   │   └── renderer/
│   │
│   └── scripts/
│       ├── test_environment.sh
│       ├── test_vaapi.sh
│       ├── test_gstreamer.sh
│       └── test_multimonitor.sh
│
├── docs/
│   ├── architecture/
│   │   ├── overview.md
│   │   ├── rendering.md
│   │   ├── memory-management.md
│   │   ├── multimonitor.md
│   │   └── ipc.md
│   │
│   ├── development/
│   │   ├── setup.md
│   │   ├── build.md
│   │   └── testing.md
│   │
│   ├── research/
│   │   ├── environment-report.md
│   │   ├── dmabuf-import-report.md
│   │   └── gnome-api-compatibility.md
│   │
│   └── adr/
│       ├── 0001-gstreamer-backend.md
│       ├── 0002-dmabuf-transport.md
│       └── 0003-shared-multimonitor-rendering.md
│
├── scripts/
│   ├── build.sh
│   ├── test.sh
│   ├── install-local.sh
│   ├── uninstall-local.sh
│   └── package.sh
│
├── CMakeLists.txt
├── CMakePresets.json
├── .gitignore
├── README.md
└── CONTRIBUTING.md
```

---

## 3. Module Responsibilities

### Extension Root

`extension.js`
- Extension lifecycle.
- Initialize core managers.
- Connect components.
- Cleanup on disable.

`indicator.js`
- Top panel controls.
- Start/stop playback.
- Open preferences.

`prefs.js`
- Preferences entry point.

`metadata.json`
- UUID.
- Name.
- Description.
- Supported GNOME versions.
- Settings schema.

### modules/core

Contains high-level orchestration.

The core must not implement video decoding or GPU buffer import.

### modules/renderer

Responsible for:
- Background actor lifecycle.
- Monitor geometry.
- Shared rendering resource.
- Native rendering bridge.

Do not create a Clutter.Clone per monitor by default.

### modules/playback

Provides an abstraction independent of the underlying playback implementation.

It must not directly manipulate GNOME Shell objects.

### modules/daemon

Handles:
- Daemon process lifecycle.
- IPC.
- Protocol validation.
- Connection state.

### modules/playlist

Contains playlist-related business logic.

Timer and EOS handling must be testable independently of GStreamer.

### native/daemon

Contains all playback-related native code.

This process must be independent of GNOME Shell.

### native/renderer

Contains GPU rendering integration.

This component must be isolated from the playback daemon.

### native/common

Contains shared data structures and protocol definitions.

Avoid circular dependencies.

---

## 4. Build Organization

Use CMake with modular targets.

Suggested targets:

```text
wallpaper-common
wallpaper-daemon
wallpaper-playback
wallpaper-dmabuf
wallpaper-renderer-core
wallpaper-renderer-egl
wallpaper-renderer-gnome
wallpaper-tests
```

Do not force every target to depend on GNOME Shell development libraries.

The standalone daemon should build and run without loading GNOME Shell libraries.

The GNOME integration target may have stricter Mutter version requirements.

---

## 5. Build Presets

Provide:
- debug
- release
- tests

Suggested commands:

```bash
cmake --preset debug
cmake --build --preset debug

ctest --preset debug
```

The exact preset configuration must match the repository's CMake version.

---

## 6. Installation Layout

The extension should be installable under:

```text
~/.local/share/gnome-shell/extensions/<uuid>/
```

The daemon and native libraries should be installed in an application-owned location, not copied into arbitrary system directories.

Use an explicit runtime path and document how the extension discovers the daemon.

Keep development and production installation modes separate.

---

## 7. Structural Rules

- Keep GNOME-specific code under modules/renderer and native/renderer/gnome.
- Keep GStreamer code under native/daemon.
- Keep shared protocol structures under native/common.
- Do not let playlist logic depend on GStreamer types.
- Do not let renderer logic depend on playlist implementation.
- Do not let GJS access internal GStreamer objects.
- Avoid global state.
- Use dependency injection for testable components.
- Keep native APIs small and explicit.
- Every module must have a clear ownership and cleanup contract.

This structure is a proposed extension of the GNOME Wallpaper Engine organization, not a claim that the upstream repository uses the same architecture.
