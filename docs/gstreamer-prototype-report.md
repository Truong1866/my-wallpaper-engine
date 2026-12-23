# Phase 1 – GStreamer Hardware Decoding Prototype Report

Generated from executed C++20 prototype tests on **2026-12-23**.

---

## 1. Test Environment

- **GPU / Driver:** Intel Raptor Lake-P Iris Xe (`8086:a7a1`), kernel driver `xe`
- **VA-API:** `1.24` (`libva 2.24.0`), `Intel iHD driver 26.3.5`
- **GStreamer:** `1.28.10` (`va` plugin: `vah264dec`, `vah265dec`, `vavp9dec`, `vapostproc`)
- **Build:** CMake `4.5.2`, Ninja `1.13.2`, GCC `16.2.1`, C++20 (`-Wall -Wextra -Wpedantic`, 0 warnings)
- **Prototype target:** `gwe-decode-probe` ([main.cpp](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/daemon/probe/main.cpp))

---

## 2. Key Technical Discovery: Mandatory `VideoMeta` Allocation Query

When negotiating `video/x-raw(memory:DMABuf), format=DMA_DRM` with `appsink` or `fakesink`, VA-API elements fail allocation with:

```text
ERROR vah264dec gstvabasedec.c:506:gst_va_base_dec_decide_allocation:<vah264dec0>
DMABuf caps negotiated without the mandatory support of VideoMeta
```

`appsink` does not advertise `GST_VIDEO_META_API_TYPE` in its `GST_QUERY_ALLOCATION` response by default. Installing a downstream query pad probe on `appsink`'s sink pad that calls:

```cpp
gst_query_add_allocation_meta(query, GST_VIDEO_META_API_TYPE, nullptr);
```

completely resolves DMA-BUF negotiation for `vah264dec`, `vah265dec`, `vavp9dec`, and `vapostproc`.

Additionally, `decodebin3` alone did not negotiate `memory:DMABuf` caps with `appsink` (`not-negotiated (-4)`); using explicit codec-specific VA decoder elements (`vah264dec`, `vah265dec`, `vavp9dec`) succeeded immediately.

---

## 3. Experimental Results

All test clips were generated in the conversation scratch directory with `ffmpeg` (`testsrc2`, 30 fps, `yuv420p`):
- `sample_h264.mp4`: 1920x1080, 90 frames (3s)
- `sample_h265.mp4`: 1920x1080, 60 frames (2s)
- `sample_vp9.webm`: 1280x720, 60 frames (2s)

| Test Case | Decoder (rank) | DMA-BUF | DRM Format | Modifier | FDs | Planes | Stride(s) (bytes) | Offset(s) (bytes) | Allocator | Throughput | CPU (u+s) | Peak RSS |
|---|---|---|---|---|---:|---:|---|---|---|---|---|---|
| H.264 default caps (sysmem baseline) | auto | NO (0/90) | none | `0x0` | 0 | 2 | 1920, 1920 | 0, 2073600 | `allocatorsysmem0` | 204.6 fps | 0.193 s | 44.5 MiB |
| **H.264 `vah264dec` DMABuf** | `vah264dec` (257) | **YES (90/90)** | `NV12` (`0x3231564e`) | `0x0100000000000002` | **1** | 2 | 1920, 1920 | 0, **2088960** | `vadmabufallocator0` | **699.4 fps** | **0.033 s** | **32.1 MiB** |
| **H.265 `vah265dec` DMABuf** | `vah265dec` (257) | **YES (60/60)** | `NV12` (`0x3231564e`) | `0x0100000000000002` | **1** | 2 | 1920, 1920 | 0, **2088960** | `vadmabufallocator0` | **1371.2 fps** | **0.025 s** | **31.5 MiB** |
| **VP9 `vavp9dec` DMABuf** | `vavp9dec` (257) | **YES (60/60)** | `NV12` (`0x3231564e`) | `0x0100000000000002` | **1** | 2 | 1280, 1280 | 0, **942080** | `vadmabufallocator0` | **3175.7 fps** | **0.015 s** | **31.4 MiB** |
| **H.264 + `vapostproc` (`XB24`)** | `vah264dec` (257) | **YES (90/90)** | `XB24` (`0x34324258`) | `0x0100000000000002` | **1** | 1 | 7680 | 0 | `vadmabufallocator0` | **760.4 fps** | **0.053 s** | **36.8 MiB** |
| **H.264 + `vapostproc` (`AR24`)** | `vah264dec` (257) | **YES (90/90)** | `AR24` (`0x34325241`) | `0x0100000000000002` | **1** | 1 | 7680 | 0 | `vadmabufallocator0` | **806.5 fps** | **0.045 s** | 161.1 MiB* |

*\*Peak RSS on process exit includes GStreamer/driver memory pool high-water mark when run without explicit buffer pool sizing.*

- **CPU pixel mappings in all DMA-BUF runs:** `0`
- **CTest (`probe_help`):** Passed (`0.00 sec`)

---

## 4. Notable Findings for Phase 2 (DMA-BUF Import)

1. **Modifier:** Every VA-API DMA-BUF output on Intel Iris Xe (`xe` driver) uses **`0x0100000000000002` (`I915_FORMAT_MOD_Y_TILED`)**. It is **non-linear** tiled memory — importers **must** pass the modifier to EGL (`EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT` / `HI_EXT`) or Cogl (`cogl_renderer_egl_create_dmabuf_image`).
2. **One FD shared across two planes:** Both `NV12` planes share a **single** DMA-BUF file descriptor (`n_memories == 1`, `n_planes == 2`). Importers must not assume one FD per plane.
3. **Aligned plane offsets (never compute tightly packed offsets):**
   - At 1920x1080 `NV12`, plane 1 offset is **`2088960`** (`1920 × 1088`), **not** `2073600` (`1920 × 1080`).
   - At 1280x720 `NV12`, plane 1 offset is **`942080`** (`1280 × 736`), **not** `921600` (`1280 × 720`).
   - Always read exact `stride[]` and `offset[]` from `GstVideoMeta`.
4. **Hardware YUV → RGB DMA-BUF via `vapostproc`:**
   - `vapostproc` exports single-plane `XB24` (RGBX8888), `AR24` (BGRA8888), and `AB24` (RGBA8888) DMA-BUFs with modifier `0x0100000000000002` at ~760–806 fps with minimal CPU cost (`0.045–0.053 s` for 90 frames).
   - This directly bridges the GNOME Shell 51 limitation that `COGL_PIXEL_FORMAT_YUV` is unsupported.
5. **CPU efficiency vs sysmem baseline:**
   - H.264 1080p `vah264dec` DMABuf was **3.4× faster** (`699.4` vs `204.6` fps) and used **5.8× less CPU time** (`0.033 s` vs `0.193 s`) than the default sysmem negotiation.

---

## 5. Unsupported / Untested Formats

- **AV1 (`vaav1dec`):** Plugin installed and VA-API `VAProfileAV1Profile0` supported, not yet tested with a sample AV1 clip.
- **10-bit HEVC (`P010`):** Supported by hardware (`VAProfileHEVCMain10`) and `vapostproc` (`P010:0x0100000000000002`), not yet tested with a 10-bit clip.
- **Cross-process FD lifetime & GPU sync:** Not yet tested (Phase 2).

---

## 6. Acceptance Criteria Status

- [x] Video decoding succeeds (H.264, H.265, VP9).
- [x] Hardware decoder selection is verified (`vah264dec`, `vah265dec`, `vavp9dec`, rank `257`, `Codec/Decoder/Video/Hardware`).
- [x] Output memory type is identified (`vadmabufallocator0`, `gst_is_dmabuf_memory() == true`).
- [x] DMA-BUF availability is explicitly verified (`90/90` and `60/60` frames).
- [x] DRM FourCC and modifier are recorded (`NV12`, `XB24`, `AR24`; modifier `0x0100000000000002`).
- [x] Plane metadata recorded (`stride`, `offset`, shared single FD).
- [x] CPU and memory usage measured.
- [x] No GNOME Shell integration added in Phase 1.
