# ADR 0001: Native GNOME Shell 51 Rendering via In-Process `mutter-cogl-51` DMA-BUF Adapter (Option A)

- **Status:** Accepted
- **Date:** 2026-12-23
- **Decision Makers:** User + Primary Engineering Agent

## Context

GNOME Shell 51.2 does not expose any GJS-introspected DMA-BUF import API in `Cogl-51.gir`. All import functions (`cogl_renderer_egl_create_dmabuf_image`, `cogl_texture_2d_new_from_egl_image`, etc.) are marked `(skip)` in the headers, and `COGL_PIXEL_FORMAT_YUV` is explicitly marked unsupported.

## Problem

We need to display hardware-decoded video frames from our separate GStreamer VA-API playback daemon inside the GNOME Shell scene graph without CPU pixel copies and without creating one decoder per monitor.

## Options Considered

1. **Option A — In-process C/C++ adapter linking `libmutter-cogl-51.so` + `libmutter-clutter-51.so`:**
   - Playback daemon converts decoded frames via `vapostproc` to single-plane `XB24` / `AR24` DMA-BUF (`external_only=NO`, verified in Phase 2).
   - Thin adapter imports the DMA-BUF directly into GNOME Shell's own `CoglContext` using `cogl_renderer_egl_create_dmabuf_image` + `cogl_texture_2d_new_from_egl_image`, exposing a `ClutterContent` subclass (`GweDmaBufContent`).
2. **Option B — Out-of-process Wayland `wp_linux_dmabuf_v1` client daemon:**
   - Daemon submits buffers as a Wayland client via `Meta.WaylandClient.new_subprocess`.

## Decision

Selected **Option A**.

## Technical Reasoning

- **Verified in Phase 1:** `vah264dec ! vapostproc` exports single-plane `XB24:0x0100000000000002` and `AR24:0x0100000000000002` DMA-BUFs at 760–806 fps with 0 CPU mappings.
- **Verified in Phase 2:** `XB24` and `AR24` report `external_only=NO` on Mesa Intel Iris Xe (`xe`), so they bind directly to `GL_TEXTURE_2D` as required by `cogl_texture_2d_new_from_egl_image`.
- **Scene-graph integration:** Direct `ClutterContent` integration gives full control over single-texture multi-monitor viewport rendering without reparenting a hidden compositor window.

## Consequences & Risks

- Links against private Mutter ABI (`libmutter-cogl-51`, `mutter-clutter-51`); must be isolated in `native/renderer/gnome` and rebuilt on each Mutter major version bump.
- Bugs in in-process native code can crash GNOME Shell; therefore the adapter must remain minimal, RAII-managed, and exception-free across C/GObject boundaries.
- Generating a `.typelib` for direct GJS loading requires `gobject-introspection` (`g-ir-scanner`, `g-ir-compiler`), which is not currently installed.

## Verification Evidence

- [environment-report.md](file:///home/truong/Documents/projects/gnome-wallpaper-engine/docs/research/environment-report.md)
- [gstreamer-prototype-report.md](file:///home/truong/Documents/projects/gnome-wallpaper-engine/docs/gstreamer-prototype-report.md)
- [dmabuf-import-report.md](file:///home/truong/Documents/projects/gnome-wallpaper-engine/docs/dmabuf-import-report.md)
