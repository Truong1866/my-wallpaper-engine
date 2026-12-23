# Official API References and Research Sources

## 1. GNOME Shell and GJS

### Primary references

- GNOME JavaScript Extensions Guide:
  https://gjs.guide/extensions/

- Extension Development:
  https://gjs.guide/extensions/development/creating.html

- GNOME Shell Architecture:
  https://gjs.guide/extensions/overview/architecture.html

- Extension Review Guidelines:
  https://gjs.guide/extensions/review-guidelines/review-guidelines.html

- GNOME Shell 51 Porting Guide:
  https://gjs.guide/extensions/upgrading/gnome-shell-50.html

### APIs to investigate

- GJS ES Modules.
- Extension lifecycle.
- Gio.Subprocess.
- Gio.DBusProxy.
- Gio.UnixSocketAddress.
- Gio.SocketClient.
- GObject Introspection.
- Clutter.Actor.
- Clutter.Content.
- Meta.Display.
- Monitor geometry.
- Shell background integration.

### Rules

- Follow the GNOME 45+ ES module architecture.
- Use supported extension APIs where possible.
- Do not assume internal Shell objects are stable.
- Clean up all signals, timers and resources in disable().
- Do not perform blocking operations in the Shell main thread.

---

## 2. Mutter, Clutter and Cogl

### Primary references

- Mutter API documentation:
  https://mutter.gnome.org/

- Clutter 51:
  https://mutter.gnome.org/clutter/

- Cogl 51:
  https://mutter.gnome.org/cogl/

- Cogl Texture:
  https://mutter.gnome.org/cogl/class.Texture.html

- Cogl Renderer:
  https://mutter.gnome.org/cogl/class.Renderer.html

- Mutter source:
  https://gitlab.gnome.org/GNOME/mutter

- Clutter rendering model:
  https://github.com/GNOME/mutter/blob/main/doc/clutter-rendering-model.md

### APIs to investigate

- Clutter.Actor.
- Clutter.Content.
- Clutter.Actor paint lifecycle.
- Clutter.Stage.
- Cogl.Context.
- Cogl.Texture.
- Cogl.Texture2D.
- Cogl.Renderer.
- Cogl.DmaBufHandle.
- Cogl.Renderer.query_drm_modifiers().
- Cogl.Renderer.is_dma_buf_supported().
- Cogl.Renderer.create_dma_buf().
- EGLImage import extensions.

### Critical research requirement

Determine whether GNOME 51 exposes a supported way to import external DMA-BUF memory into a Cogl texture.

Do not assume that:
- Cogl DMA-BUF export implies DMA-BUF import.
- An EGLImage created in an independent EGL context can be used by the GNOME Shell context.
- An OpenGL texture ID can be passed between unrelated contexts.
- A GdkTexture can be used directly as a Clutter texture.
- An internal Mutter implementation detail is a supported extension API.

Record the exact API, header, version and ownership rules.

If private Mutter APIs are necessary, isolate them behind an adapter and document their GNOME version dependency.

---

## 3. GStreamer

### Primary references

- GStreamer Documentation:
  https://gstreamer.freedesktop.org/documentation/

- GStreamer Application Manual:
  https://gstreamer.freedesktop.org/documentation/application-development/

- GStreamer DMA-BUF Design:
  https://gstreamer.freedesktop.org/documentation/additional/design/dmabuf.html

- GStreamer Video Library:
  https://gstreamer.freedesktop.org/documentation/video/

- GStreamer VA Plugin:
  https://gstreamer.freedesktop.org/documentation/va/

- GStreamer AppSink:
  https://gstreamer.freedesktop.org/documentation/app/appsink.html

- GStreamer GL:
  https://gstreamer.freedesktop.org/documentation/opengl/

- GStreamer Plugin Development:
  https://gstreamer.freedesktop.org/documentation/plugin-development/

### APIs to investigate

- GstPipeline.
- GstElement.
- GstBus.
- GstBuffer.
- GstMemory.
- GstCaps.
- GstCapsFeatures.
- GstVideoInfo.
- GstVideoMeta.
- GstVideoFrame.
- GstDmaBufAllocator.
- GstGLMemory.
- GstAppSink.
- EOS and ERROR messages.
- VA decoder elements.

### Important requirements

- Prefer native DMA-BUF negotiation.
- Inspect caps features.
- Inspect DRM format and modifier.
- Preserve all plane metadata.
- Avoid unnecessary CPU mapping.
- Bound all queues.
- Implement correct GstBuffer reference management.
- Verify actual decoder selection.

---

## 4. Linux DMA-BUF and DRM

### Primary references

- Linux DMA-BUF documentation:
  https://docs.kernel.org/driver-api/dma-buf.html

- DRM format definitions:
  https://github.com/torvalds/linux/blob/master/include/uapi/drm/drm_fourcc.h

- DRM PRIME documentation:
  https://docs.kernel.org/gpu/drm-mm.html

- Linux DRM documentation:
  https://docs.kernel.org/gpu/

### APIs and concepts

- DMA-BUF file descriptors.
- DMA-BUF exporters and importers.
- DRM FourCC.
- DRM format modifiers.
- PRIME.
- Plane count.
- Stride.
- Offset.
- Synchronization fences.
- Explicit and implicit synchronization.
- FD ownership and lifetime.

---

## 5. EGL and OpenGL

### Primary references

- EGL Registry:
  https://registry.khronos.org/EGL/

- OpenGL Registry:
  https://registry.khronos.org/OpenGL/

- EGL_EXT_image_dma_buf_import:
  https://registry.khronos.org/EGL/extensions/EXT/EGL_EXT_image_dma_buf_import.txt

- EGL_EXT_image_dma_buf_import_modifiers:
  https://registry.khronos.org/EGL/extensions/EXT/EGL_EXT_image_dma_buf_import_modifiers.txt

- EGL_KHR_image_base:
  https://registry.khronos.org/EGL/extensions/KHR/EGL_KHR_image_base.txt

### Concepts

- EGLDisplay.
- EGLContext.
- EGLImageKHR.
- GL texture import.
- Context sharing.
- DRM format mapping.
- Multi-plane texture import.
- GPU synchronization.

---

## 6. GTK4 DMA-BUF Reference

- Gdk.DmabufTextureBuilder:
  https://docs.gtk.org/gdk4/class.DmabufTextureBuilder.html

- Gdk.DmabufTexture:
  https://docs.gtk.org/gdk4/class.DmabufTexture.html

Use these APIs as reference material for DMA-BUF metadata and ownership concepts.

They are GTK/GDK APIs, not direct Clutter integration APIs.

---

## 7. System and Build APIs

- CMake:
  https://cmake.org/cmake/help/latest/

- Ninja:
  https://ninja-build.org/manual.html

- GLib:
  https://docs.gtk.org/glib/

- GObject:
  https://docs.gtk.org/gobject/

- GIO:
  https://docs.gtk.org/gio/

- Linux Unix Domain Sockets:
  https://man7.org/linux/man-pages/man7/unix.7.html

- SCM_RIGHTS:
  https://man7.org/linux/man-pages/man3/cmsg.3.html

## Documentation Priority

When sources disagree, use this order:

1. Exact installed GNOME 51 headers and GIR metadata.
2. Official GNOME 51 API documentation.
3. Official GStreamer documentation.
4. Linux kernel and Khronos specifications.
5. Official upstream source code.
6. Community examples and third-party projects.

Do not copy code from an older GNOME version without verifying API compatibility.
