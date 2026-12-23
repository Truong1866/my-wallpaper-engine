# Phase 3 – Native GNOME Rendering Integration Report

Generated on **2026-12-23**.

---

## 1. Selected Architecture

Per [ADR 0001](file:///home/truong/Documents/projects/gnome-wallpaper-engine/docs/adr/0001-option-a-cogl-dmabuf-adapter.md), **Option A** was selected: an isolated, minimal C11 GObject adapter (`libgwe-renderer-gnome.so`) linking `mutter-clutter-51` and `mutter-cogl-51`, exposed to GJS via `GweRenderer-0.1.typelib`.

## 2. Implementation Summary

- **Header:** [dmabuf_content.h](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/renderer/gnome/dmabuf_content.h)
- **Implementation:** [dmabuf_content.c](file:///home/truong/Documents/projects/gnome-wallpaper-engine/native/renderer/gnome/dmabuf_content.c)
- **Build Targets:**
  - `gwe-renderer-gnome` (`libgwe-renderer-gnome.so`, `SHARED`)
  - `gwe-renderer-gnome-typelib` (`GweRenderer-0.1.gir` + `GweRenderer-0.1.typelib`)

### Key API Verified Against Mutter 51.2
- `cogl_context_get_display` → `cogl_display_get_renderer` → `COGL_IS_RENDERER_EGL` / `COGL_RENDERER_EGL`
- `cogl_renderer_egl_create_dmabuf_image(...)`
- `cogl_renderer_egl_destroy_image(...)`
- `cogl_texture_2d_new_from_egl_image(..., COGL_EGL_IMAGE_FLAG_NO_GET_DATA, &error)` (requires `HAVE_EGL=1`)
- `clutter_texture_node_new(texture, NULL, CLUTTER_SCALING_FILTER_LINEAR, CLUTTER_SCALING_FILTER_LINEAR)`
- Single-plane format mapping: `XB24` → `COGL_PIXEL_FORMAT_RGBX_8888`, `AB24` → `COGL_PIXEL_FORMAT_RGBA_8888_PRE`, `AR24` → `COGL_PIXEL_FORMAT_BGRA_8888_PRE`, `XR24` → `COGL_PIXEL_FORMAT_BGRX_8888`

## 3. Build & Verification Results

- `cmake --preset debug && cmake --build --preset debug` → **exit code `0`**, 0 warnings
- `GweRenderer-0.1.gir` (`7.3K`) and `GweRenderer-0.1.typelib` (`1.2K`) generated with `g-ir-scanner 1.86.0` / `g-ir-compiler 1.86.0`
- GJS `1.90.2` import verified:
  - `GweRenderer.DmaBufContent` (`GType: GweDmaBufContent`)
  - Methods: `get_preferred_size`, `invalidate`, `invalidate_size`, `clear`, `has_frame`, `update_dmabuf`, `constructor`
- `ldd build/debug/libgwe-renderer-gnome.so` resolves `libmutter-clutter-51.so.0`, `libmutter-cogl-51.so.0`, and `libmutter-mtk-51.so.0` from `/usr/lib/mutter-51/`

## 4. Remaining Runtime Verification

- **In-Shell rendering test pending:** Attaching `GweDmaBufContent` to a `Clutter.Actor` in `Main.layoutManager._backgroundGroup` inside the live GNOME Shell 51 session and running repeated enable/disable cycles still requires installing the extension/library into `~/.local/share/gnome-shell/extensions/...` and reloading/testing inside the desktop session.
