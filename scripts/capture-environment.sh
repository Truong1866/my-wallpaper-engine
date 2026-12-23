#!/usr/bin/env bash
set -euo pipefail

echo "=== Capture Date ==="
date -Is
git rev-parse --short HEAD 2>/dev/null || true

echo "=== OS & Kernel ==="
cat /etc/os-release
uname -a

echo "=== GNOME & GJS ==="
gnome-shell --version || true
gjs --version || true
echo "XDG_SESSION_TYPE=${XDG_SESSION_TYPE:-}"
echo "WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-}"
echo "XDG_CURRENT_DESKTOP=${XDG_CURRENT_DESKTOP:-}"

echo "=== GPU & Kernel Driver ==="
lspci -nnk | grep -A4 -E 'VGA|Display|3D' || true

echo "=== VA-API ==="
vainfo 2>&1 || true

echo "=== GStreamer ==="
gst-inspect-1.0 --version || true
gst-inspect-1.0 va 2>&1 | head -n 30 || true

echo "=== EGL ==="
eglinfo 2>&1 | grep -iE 'EGL vendor|EGL version|EGL_EXT_image_dma_buf|EGL_KHR_fence_sync' || true

echo "=== Mutter / Build Tools ==="
pkg-config --modversion libmutter-51 mutter-clutter-51 mutter-cogl-51 gstreamer-1.0 egl glesv2 gbm libdrm 2>&1 || true
cmake --version | head -n 1 || true
ninja --version || true
