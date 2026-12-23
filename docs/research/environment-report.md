# Phase 0: Environment Discovery & GNOME Shell 51 Research Gate Report

Generated from non-destructive CLI inspection on **2026-12-23**.

---

## 1. Repository State

- **Path:** `/home/truong/Documents/projects/gnome-wallpaper-engine`
- **Branch:** `main` (tracking `origin/main`)
- **Existing codebase:** A working GJS GNOME Shell extension (`gnome-wallpaper-engine@gjs.com`, v9 / `1.3.0`, targeting GNOME Shell `45`–`51`) that currently uses `mpv` + `ffmpeg`.
  - On GNOME Shell `>= 50`, `modules/wallpaper50.js` spawns `mpv` via `Meta.WaylandClient.new_subprocess(...)`, reparents its `windowActor` into `Main.layoutManager._backgroundGroup`, attaches a `NoCullEffect`, and creates `Clutter.Clone` actors per monitor.
- **Uncommitted user changes preserved (untouched):**
  - Staged & modified: `docs/API-Reference.md`, `docs/Develop-principle.md`, `docs/Project-Context.md`, `docs/Project-Struct.md`, `docs/Technical-Specification.md`, `docs/Roadmap.md` (staged new).
  - Untracked: `.idea/`
- **Documentation path note:** The prompt referenced `docs/architecture/overview.md`, `docs/development/*.md`. On disk, the equivalent specifications reside directly under `docs/` (`Project-Context.md`, `Technical-Specification.md`, `Roadmap.md`, `Develop-principle.md`, `API-Reference.md`, `Project-Struct.md`).

---

## 2. OS, Kernel, Session & Build Toolchain

| Component | Detected Value |
|---|---|
| OS | CachyOS Linux (`ID=cachyos`, `ID_LIKE=arch`, rolling) |
| Kernel | `Linux 6.18.68-1-cachyos-lts #1 SMP PREEMPT_DYNAMIC x86_64` |
| Desktop | GNOME Shell `51.2` (`XDG_CURRENT_DESKTOP=GNOME`) |
| GJS | `1.90.2` |
| Session Protocol | Wayland (`XDG_SESSION_TYPE=wayland`, `WAYLAND_DISPLAY=wayland-0`) |
| CMake | `4.5.2` |
| Ninja | `1.13.2` |
| Compiler | `g++ (GCC) 16.2.1 20261122` |
| CTest | `4.5.2` |
| pkg-config | `3.0.11` |

---

## 3. GPU, Kernel Driver & VA-API

| Component | Detected Value |
|---|---|
| GPU | `Intel Corporation Raptor Lake-P [Iris Xe Graphics] [8086:a7a1] (rev 04)` |
| Subsystem | HP `[103c:8bb6]` |
| **Active Kernel Driver** | **`xe`** (both `i915` and `xe` modules are available; **`xe` is in use**) |
| DRM Nodes | `/dev/dri/card0`, `/dev/dri/renderD128` (`crw-rw-rw-`) |
| VA-API Version | `1.24` (`libva 2.24.0`) |
| VA-API Driver | `Intel iHD driver for Intel(R) Gen Graphics - 26.3.5` |
| `vainfo` (DRM display) | **Succeeded** |

> **Important correction vs. `docs/Project-Context.md`:** The target documentation assumed the active kernel driver is `i915`. On this machine the active driver is **`xe`**. All VA-API, DRM modifier, and DMA-BUF tests must be validated against `xe`.

> **Environment note:** `vainfo --display wayland` reported `XDG_RUNTIME_DIR` unset in the inspection sandbox shell, so it fell back to DRM (`/dev/dri/renderD128`), which succeeded cleanly.

### Supported VA-API Decode Profiles (`VAEntrypointVLD`)

- **H.264:** Constrained Baseline, Main, High
- **H.265 / HEVC:** Main, Main10, Main12, Main422_10, Main422_12, Main444, Main444_10, Main444_12, SccMain, SccMain10, SccMain444, SccMain444_10
- **VP8:** Version 0_3
- **VP9:** Profile 0, 1, 2, 3
- **AV1:** Profile 0
- **JPEG:** Baseline
- **MPEG-2:** Simple, Main
- **VC-1:** Simple, Main, Advanced
- **Video Processing:** `VAProfileNone : VAEntrypointVideoProc`

---

## 4. GStreamer Version & Plugins

- **GStreamer:** `1.28.10` (`Arch Linux GStreamer 1.28.10-2`)
- **VA Plugin (`va`):** `/usr/lib/gstreamer-1.0/libgstva.so` — **18 elements**
  - Decoders (all `primary + 1 (257)`):
    - `vah264dec`
    - `vah265dec`
    - `vavp9dec`
    - `vaav1dec`
    - `vavp8dec`
    - `vajpegdec`
    - `vampeg2dec`
    - `vavp8alphadecodebin`, `vavp9alphadecodebin`
  - Post-processing / composition:
    - `vapostproc`, `vadeinterlace`, `vacompositor`
  - Encoders: `vah264enc`, `vah264lpenc`, `vah265enc`, `vah265lpenc`, `vajpegenc`, `vavp9lpenc`
- **Absent plugins (expected on GStreamer 1.28):**
  - `vaapi` (legacy plugin — superseded by `va`)
  - `vadecodebin` (not present in this build)
- **Other required elements (all OK):**
  - Demuxers/parsers: `qtdemux`, `matroskademux`, `h264parse`, `h265parse`, `vp9parse`, `av1parse`
  - Sinks/GL/util: `appsink`, `glupload`, `glcolorconvert`, `gldownload`, `glimagesink`, `waylandsink`, `fakesink`, `libav`

---

## 5. Development Packages (`pkg-config`)

| Module | Version | Status |
|---|---|---|
| `gstreamer-1.0` | `1.28.10` | Installed |
| `gstreamer-video-1.0` | `1.28.10` | Installed |
| `gstreamer-gl-1.0` | `1.28.10` | Installed |
| `gstreamer-app-1.0` | `1.28.10` | Installed |
| `gstreamer-allocators-1.0` | `1.28.10` | Installed |
| `gstreamer-va-1.0` | `1.28.10` | Installed |
| `egl` | `1.5` | Installed |
| `gl` | `1.2` | Installed |
| `glesv2` | `3.2` | Installed |
| `libdrm` | `2.4.134` | Installed |
| `gbm` | `26.3.2-arch3.3` | Installed |
| `wayland-client` | `1.26.0` | Installed |
| `wayland-egl` | `18.1.0` | Installed |
| `libva` | `1.24.0` | Installed |
| `libva-drm` | `1.24.0` | Installed |
| `json-glib-1.0` | `1.10.8` | Installed |
| `libmutter-51` | `51.2` | Installed |
| `mutter-clutter-51` | `51.2` | Installed |
| `mutter-cogl-51` | `51.2` | Installed |
| `mutter-mtk-51` | Installed | Installed |
| `wayland-protocols` | — | **NOT FOUND** |
| `mutter-cogl-pango-51` | — | **NOT FOUND** (likely not needed) |

### CLI Tools Status

| Tool | Status |
|---|---|
| `glxinfo`, `eglinfo`, `intel_gpu_top`, `mpv`, `ffmpeg`, `vainfo` | Installed |
| `g-ir-scanner`, `g-ir-compiler` | **MISSING** |

---

## 6. EGL Extensions Relevant to DMA-BUF (`eglinfo`)

- **EGL Vendor / Version:** `Mesa Project`, `1.5` (`OpenGL OpenGL_ES`)
- **Client extensions:** `EGL_MESA_platform_gbm`, `EGL_MESA_platform_surfaceless`
- **Verified on GBM, Surfaceless, and Device platforms:**
  - `EGL_EXT_image_dma_buf_import`
  - `EGL_EXT_image_dma_buf_import_modifiers`
  - `EGL_MESA_image_dma_buf_export`
  - `EGL_KHR_image_base`
  - `EGL_KHR_gl_texture_2D_image`
  - `EGL_KHR_fence_sync`
  - `EGL_KHR_wait_sync`
  - `EGL_ANDROID_native_fence_sync`
  - `EGL_KHR_surfaceless_context`
  - `EGL_MESA_query_driver`
  - `EGL_KHR_gl_colorspace`

Headers verified present:
- `/usr/include/EGL/eglext.h`
- `/usr/include/drm/drm_fourcc.h`
- `/usr/include/libdrm/drm_fourcc.h`

---

## 7. Research Gate: GNOME Shell 51 DMA-BUF Import & Actor Integration

### 7.1 Installed Libraries & GIR Metadata

- Shared libraries & headers: `libmutter-cogl-51.so` (`/usr/lib/mutter-51/`), `libmutter-clutter-51.so`, headers in `/usr/include/mutter-51/cogl/` and `/usr/include/mutter-51/clutter/`.
- GIR / Typelib files present in `/usr/lib/mutter-51/`:
  - `Cogl-51.gir` / `Cogl-51.typelib`
  - `Clutter-51.gir` / `Clutter-51.typelib`
  - `Meta-51.gir` / `Meta-51.typelib`
  - `Mtk-51.gir` / `Mtk-51.typelib`

### 7.2 Public GJS-Introspected API vs. C Library ABI

**Critical finding:** There is **NO** GJS-introspected public DMA-BUF import API in `Cogl-51.gir`!
Every import and modifier-query function is explicitly annotated `(skip)` in the headers.

| Function | Header | In `libmutter-cogl-51.so`? | Introspected to GJS? | Role |
|---|---|---|---|---|
| `cogl_renderer_egl_create_dmabuf_image` | `cogl/cogl-renderer-egl.h:356` | **Yes** (`0xac540`) | **No (`skip`)** | **Import** DMA-BUF FDs → `EGLImageKHR` |
| `cogl_renderer_egl_destroy_image` | `cogl/cogl-renderer-egl.h:348` | **Yes** (`0xa9440`) | **No (`skip`)** | Destroy `EGLImageKHR` |
| `cogl_renderer_egl_query_dma_buf_formats` | `cogl/cogl-renderer-egl.h:389` | **Yes** (`0xacc60`) | **No (`skip`)** | Query supported DRM FourCC formats |
| `cogl_renderer_egl_query_dma_buf_modifiers` | `cogl/cogl-renderer-egl.h:399` | **Yes** (`0xacdb0`) | **No (`skip`)** | Query supported modifiers + `external_only` |
| `cogl_texture_2d_new_from_egl_image` | `cogl/cogl-texture-2d.h:204` | **Yes** (`0x1fd40`) | **No (`skip`)** | Wrap `EGLImageKHR` → `CoglTexture2D` |
| `cogl_renderer_create_dma_buf` | `cogl/cogl-renderer.h:225` | **Yes** (`0x9ac60`) | **No (`skip`)** | **Export/allocate** new framebuffer DMA-BUF (NOT import) |
| `cogl_renderer_is_dma_buf_supported` | `cogl/cogl-renderer.h:240` | **Yes** (`0x9acc0`) | **Yes** | Checks if DMA-BUF **allocation** is supported |
| `cogl_renderer_create_dma_buf_framebuffer` | `cogl/cogl-renderer.h:246` | **Yes** (`0x9ace0`) | **No (`skip`)** | Create `CoglFramebuffer` from DMA-BUF |
| `cogl_context_get_display` | `cogl/cogl-context.h` | **Yes** (`0x78af0`) | Yes | Retrieve `CoglDisplay *` from `CoglContext *` |
| `cogl_display_get_renderer` | `cogl/cogl-display.h` | **Yes** (`0x75bf0`) | Yes | Retrieve `CoglRenderer *` from `CoglDisplay *` |
| `clutter_backend_get_cogl_context` | `clutter/clutter-backend.h:53` | **Yes** | Yes | Retrieve GNOME Shell's active `CoglContext *` |

### 7.3 Exact Signatures for Native C/C++ Import Path

From `/usr/include/mutter-51/cogl/cogl/cogl-renderer-egl.h`:
```c
EGLImageKHR cogl_renderer_egl_create_dmabuf_image (CoglRendererEGL  *renderer_egl,
                                                   unsigned int      width,
                                                   unsigned int      height,
                                                   uint32_t          drm_format,
                                                   uint32_t          n_planes,
                                                   const int        *fds,
                                                   const uint32_t   *strides,
                                                   const uint32_t   *offsets,
                                                   const uint64_t   *modifiers,
                                                   GError          **error);

gboolean cogl_renderer_egl_destroy_image (CoglRendererEGL  *renderer_egl,
                                          EGLImageKHR       image,
                                          GError          **error);
```

From `/usr/include/mutter-51/cogl/cogl/cogl-texture-2d.h`:
```c
typedef enum _CoglEglImageFlags {
  COGL_EGL_IMAGE_FLAG_NONE = 0,
  COGL_EGL_IMAGE_FLAG_NO_GET_DATA = 1 << 0,
} CoglEglImageFlags;

CoglTexture *cogl_texture_2d_new_from_egl_image (CoglContext        *ctx,
                                                 int                 width,
                                                 int                 height,
                                                 CoglPixelFormat     format,
                                                 EGLImageKHR         image,
                                                 CoglEglImageFlags   flags,
                                                 GError            **error);
```

### 7.4 Pixel Format Finding (`COGL_PIXEL_FORMAT_YUV`)

From `/usr/include/mutter-51/cogl/cogl/cogl-pixel-format.h`:
- `COGL_PIXEL_FORMAT_YUV` is explicitly documented as **"Not currently supported"**.
- Supported formats suitable for zero-copy video import:
  - Single-plane RGB/BGR: `COGL_PIXEL_FORMAT_RGBA_8888`, `BGRX_8888`, `BGRA_8888`, `RGBX_8888`, `XRGB_8888`, `XBGR_8888`, `RGBA_1010102`, etc.
  - Planar luminance/chroma (for NV12 / P010 shader conversion): `COGL_PIXEL_FORMAT_R_8`, `RG_88`, `R_16`, `RG_1616`.

### 7.5 Context Ownership & Synchronization Requirements

- **Context ownership:** The `EGLImageKHR` and `CoglTexture2D` **must** be created using GNOME Shell's own `CoglContext *` (from `clutter_backend_get_cogl_context`) and its `CoglRendererEGL *` (`cogl_display_get_renderer(cogl_context_get_display(ctx))`). An OpenGL texture ID or `EGLImage` from a separate daemon EGL context cannot be used directly in the Shell's context.
- **DMA-BUF FD lifetime:** The caller must retain valid FDs during `cogl_renderer_egl_create_dmabuf_image`, keep the imported `EGLImageKHR` alive while the `CoglTexture` is sampled by the GPU, and never close/reuse a buffer while the GPU is still reading it.
- **Synchronization:** `EGL_KHR_fence_sync`, `EGL_KHR_wait_sync`, and `EGL_ANDROID_native_fence_sync` are all present on this Mesa driver. Explicit fence or release-callback semantics over the IPC channel are required before the daemon recycles a buffer slot.
- **Color conversion / format handling:** Because `COGL_PIXEL_FORMAT_YUV` is unsupported, either:
  1. **Two-plane import + Cogl fragment shader snippet** (import Y as `R_8`/`R_16` and UV as `RG_88`/`RG_1616`, convert YUV→RGB in the `CoglPipeline`), **or**
  2. **VA-API VPP (`vapostproc`)** converts decoded frames to `BGRx`/`RGBA` DMA-BUF in GPU memory inside the daemon, then single-plane import directly as `CoglPixelFormat` RGBx/RGBA.
- **ABI / version risk:** `libmutter-cogl-51` and `mutter-clutter-51` are Mutter **private** ABI tied to major version `51`. Any native plugin loaded into GNOME Shell must be isolated behind a thin version-aware adapter, compiled against the exact installed Mutter version, and cannot ship as a pure-JS extension on `extensions.gnome.org`.

### 7.6 Viable Architectural Options

1. **Option A — In-process C/C++ native importer adapter (Mutter-51 ABI):**
   - Separate playback daemon (`native/daemon`) decodes via GStreamer `va` plugins and sends DMA-BUF FDs + metadata over Unix domain socket (`SCM_RIGHTS`).
   - Minimal native adapter (`native/renderer/gnome`, built as a GObject library + `.typelib` loaded by GJS) calls `cogl_renderer_egl_create_dmabuf_image` + `cogl_texture_2d_new_from_egl_image` on Shell's `CoglContext`, paints via a custom `ClutterContent` inside a single background actor covering the virtual desktop.
   - Pros: True direct scene-graph texture integration, full control over shader/crop/multi-monitor viewport.
   - Cons: Links against private `mutter-cogl-51` ABI; requires `gobject-introspection` (`g-ir-scanner`/`g-ir-compiler`) if exposed via GIR, and rebuilds on each Mutter major version bump.
2. **Option B — Wayland `wp_linux_dmabuf_v1` client daemon (no private Mutter C ABI):**
   - Playback daemon connects as a sandboxed Wayland client via `Meta.WaylandClient.new_subprocess` (already proven in `modules/wallpaper50.js`), attaches decoded VA-API DMA-BUF frames via `wp_linux_dmabuf_v1` directly to Mutter.
   - Pros: Zero private Mutter C library loaded inside GNOME Shell; crashes stay completely isolated in the daemon; no `mutter-cogl-51` ABI dependency; Mutter natively handles NV12/P010 YUV planes and modifiers.
   - Cons: Requires `wayland-protocols` to generate protocol bindings; relies on Mutter's compositor window actor reparenting (`backgroundGroup`).

### 7.7 Minimal Test Plan (Next Phases)

1. **Phase 1 (GStreamer VA-API prototype):** Run `vah264dec` / `vah265dec` / `vavp9dec` with a local test clip; confirm hardware decoding on `xe` driver, verify whether output caps include `memory:DMABuf`, record exact DRM FourCC, modifiers, plane count, stride, and offset.
2. **Phase 2 (Standalone EGL DMA-BUF import prototype):** Receive DMA-BUF FD(s) in an independent EGL/OpenGL test binary (no GNOME Shell), import via `EGL_EXT_image_dma_buf_import` / `EGL_EXT_image_dma_buf_import_modifiers`, render and verify zero CPU pixel copies and clean fence sync.
3. **Phase 3 (GNOME Shell 51 integration spike):** Choose Option A or Option B via an ADR, display a single test frame in the desktop background across enable/disable cycles without crashes or leaks.

---

## 8. Missing Dependencies & Technical Risks

### Missing Dependencies (no packages installed without approval)

- `gobject-introspection` (`g-ir-scanner`, `g-ir-compiler`) — required only if exposing a custom C/C++ native renderer library to GJS via GIR/typelib (Option A).
- `wayland-protocols` — required only if implementing a direct Wayland `wp_linux_dmabuf_v1` client in the daemon (Option B).

### Key Technical Risks

1. **Kernel driver mismatch (`xe` vs `i915`):** System runs `xe`. Verify DRM modifiers and VA-API DMA-BUF export behavior specifically on `xe`.
2. **Private Mutter-51 ABI:** `cogl_renderer_egl_create_dmabuf_image` and `cogl_texture_2d_new_from_egl_image` are `(skip)` in GIR and tied to `libmutter-51`. Upgrading to GNOME 52 will require rebuilding/updating Option A.
3. **No native `COGL_PIXEL_FORMAT_YUV`:** NV12/P010 frames require either two-plane `R_8`/`RG_88` import with a shader snippet or `vapostproc` conversion to RGBx/RGBA.
4. **No `vadecodebin`:** Pipeline builder must select codec-specific elements (`vah264dec`, `vah265dec`, `vavp9dec`, `vaav1dec`, etc.) or configure `decodebin3`.
5. **Shell stability on in-process native code:** Any bug in Option A's native library can crash GNOME Shell.
