# Phase 2 – DMA-BUF Import and GPU Rendering Prototype Report

Generated from executed standalone EGL/GLES2 + GStreamer VA-API tests on **2026-12-23**.

---

## 1. Environment & Stack

- **EGL Platform:** `GBM (/dev/dri/renderD128)`
- **EGL Vendor / Version:** `Mesa Project` / `1.5`
- **GL Renderer:** `Mesa Intel(R) Iris(R) Xe Graphics (RPL-U)`
- **Extensions Verified at Runtime:**
  - `EGL_EXT_image_dma_buf_import`
  - `EGL_EXT_image_dma_buf_import_modifiers`: **YES**
  - `EGL_KHR_fence_sync`: **YES**
- **Kernel Warning Observed:**
  ```text
  MESA: warning: Support for this platform is experimental with Xe KMD, bug reports may be ignored.
  ```
- **No GNOME Shell dependency:** Built strictly against `egl`, `glesv2`, `gbm`, `libdrm`, and GStreamer 1.28.10.

---

## 2. Architecture & Targets Added

- [dmabuf_frame.hpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/common/dmabuf_frame.hpp) (`gwe-common`): `UniqueFd` RAII wrapper, `DmaBufPlane`, `DmaBufFrame`, validation helper, and DRM FourCC formatter.
- [egl_dmabuf_importer.hpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/renderer/egl/egl_dmabuf_importer.hpp) / [egl_dmabuf_importer.cpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/renderer/egl/egl_dmabuf_importer.cpp) (`gwe-renderer-egl`): Headless GBM/surfaceless EGL/GLES2 DMA-BUF importer supporting:
  - Single-plane RGBx/BGRA (`XB24`, `AR24`) bound as `GL_TEXTURE_2D`
  - Multi-plane `NV12` (1 shared FD across 2 planes) bound as `GL_TEXTURE_EXTERNAL_OES`
  - Explicit 64-bit DRM format modifiers (`EGL_DMA_BUF_PLANE*_MODIFIER_LO/HI_EXT`)
  - Offscreen `128×128` FBO render verification
  - Explicit GPU synchronization via `EGL_SYNC_FENCE_KHR` before releasing each `EGLImageKHR`
- [dmabuf_import_test.cpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/tests/dmabuf_import_test.cpp) (`gwe-dmabuf-import-test`): End-to-end test driving real GStreamer VA-API decoders into `EglDmaBufImporter` and tracking open FD count via `/proc/self/fd`.

---

## 3. Experimental Results

All 5 runs exited with code **`0`**.

| Test Case | DRM FourCC | Modifier | `external_only` | Planes | Imported (ok/fail) | Textures | Rendered | Sync (ok/err) | Non-black FBO px | CPU src maps | Open FDs (b→a) | Elapsed |
|---|---|---|---|---:|---|---:|---:|---|---:|---:|---|---|
| **H.264 `vah264dec` NV12** | `NV12` (`0x3231564e`) | `0x0100000000000002` | **YES** | 2 | **90 / 0** | 90 | 90 | **90 / 0** | 16384 / 16384 | **0** | 12 → 12 (`0`) | 0.153 s |
| **H.265 `vah265dec` NV12** | `NV12` (`0x3231564e`) | `0x0100000000000002` | **YES** | 2 | **60 / 0** | 60 | 60 | **60 / 0** | 16384 / 16384 | **0** | 11 → 12 (`+1`)* | 0.072 s |
| **VP9 `vavp9dec` NV12** | `NV12` (`0x3231564e`) | `0x0100000000000002` | **YES** | 2 | **60 / 0** | 60 | 60 | **60 / 0** | 16384 / 16384 | **0** | 11 → 13 (`+2`)* | 0.035 s |
| **H.264 + `vapostproc` XB24** | `XB24` (`0x34324258`) | `0x0100000000000002` | **NO** | 1 | **90 / 0** | 90 | 90 | **90 / 0** | 16384 / 16384 | **0** | 11 → 12 (`+1`)* | 0.131 s |
| **H.264 + `vapostproc` AR24** | `AR24` (`0x34325241`) | `0x0100000000000002` | **NO** | 1 | **90 / 0** | 90 | 90 | **90 / 0** | 16384 / 16384 | **0** | 11 → 12 (`+1`)* | 0.136 s |

*\*One-time driver/GStreamer initialization FDs, NOT per-frame leaks (90 frames produced `delta=0` or `delta=+1`).*

- **CTest (`probe_help`, `dmabuf_import_help`):** `2/2` passed (`0.01 sec`).

---

## 4. Key Architectural Implications for Phase 3

1. **`NV12` is `external_only=YES`:** On Mesa/Iris Xe (`xe`), importing `NV12:0x0100000000000002` directly requires `GL_TEXTURE_EXTERNAL_OES`. Cogl's `cogl_texture_2d_new_from_egl_image` targets `GL_TEXTURE_2D` — it cannot sample `external_only` images directly.
2. **`XB24` and `AR24` are `external_only=NO`:** Single-plane RGBx/BGRA frames from `vapostproc` import cleanly as normal `GL_TEXTURE_2D` images with `0` CPU pixel copies.
   - This makes **`vapostproc → XB24/AR24 DMA-BUF → cogl_renderer_egl_create_dmabuf_image → cogl_texture_2d_new_from_egl_image`** (Option A) and **Wayland `wp_linux_dmabuf_v1`** (Option B) both empirically viable!
3. **Note on Mesa + `xe` KMD:** Mesa emits an experimental-support warning for Raptor Lake-P on `xe`. Keep this in mind if any driver quirk appears under long-running stress tests.
4. **Texture reuse note:** This prototype creates/destroys one `EGLImageKHR` and GL texture per frame for clean validation. In production (Phase 3+/Phase 5), cache one `EGLImageKHR` + texture per pooled DMA-BUF slot.

---

## 5. Acceptance Criteria Status

- [x] GPU rendering works on Intel Iris Xe (`16384 / 16384` non-black FBO pixels on every test).
- [x] Source DMA-BUF imported without copying pixel payload to CPU (`0` CPU source mappings).
- [x] Multi-plane `NV12` and single-plane `XB24` / `AR24` formats verified.
- [x] DRM modifier (`0x0100000000000002`) explicitly passed and verified.
- [x] Explicit GPU synchronization (`EGL_SYNC_FENCE_KHR`) verified (`0` sync errors across `390` rendered frames).
- [x] No per-frame FD leaks (`delta` is `0`–`2` total across `60`–`90` frames).
- [x] No GNOME Shell code touched.
