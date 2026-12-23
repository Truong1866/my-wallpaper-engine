#pragma once

#include <clutter/clutter.h>
#include <cogl/cogl.h>
#include <glib-object.h>
#include <stdint.h>

G_BEGIN_DECLS

#define GWE_TYPE_DMABUF_CONTENT (gwe_dmabuf_content_get_type ())
G_DECLARE_FINAL_TYPE (GweDmaBufContent, gwe_dmabuf_content, GWE, DMABUF_CONTENT, GObject)

/**
 * gwe_dmabuf_content_new:
 * @context: (transfer none): GNOME Shell's active #CoglContext
 *
 * Creates a #ClutterContent that imports single-plane RGBx/BGRA/RGBA DMA-BUF
 * frames directly into @context via Mutter's Cogl EGL importer.
 *
 * Returns: (transfer full): a new #GweDmaBufContent
 */
GweDmaBufContent *gwe_dmabuf_content_new (CoglContext *context);

/**
 * gwe_dmabuf_content_update_dmabuf:
 * @self: a #GweDmaBufContent
 * @width: frame width in pixels
 * @height: frame height in pixels
 * @drm_fourcc: DRM FourCC code (supported: XB24, AR24, AB24, XR24)
 * @modifier: 64-bit DRM format modifier
 * @fd: borrowed DMA-BUF file descriptor (caller retains ownership)
 * @stride: row stride in bytes
 * @offset: byte offset to plane 0
 * @error: (nullable): return location for a #GError
 *
 * Imports the DMA-BUF into the active #CoglContext, swaps the backing texture,
 * releases the previous image/texture, and invalidates the content.
 *
 * Returns: %TRUE on success, %FALSE with @error set on failure
 */
gboolean gwe_dmabuf_content_update_dmabuf (GweDmaBufContent  *self,
                                           uint32_t           width,
                                           uint32_t           height,
                                           uint32_t           drm_fourcc,
                                           uint64_t           modifier,
                                           int                fd,
                                           uint32_t           stride,
                                           uint32_t           offset,
                                           GError           **error);

/**
 * gwe_dmabuf_content_clear:
 * @self: a #GweDmaBufContent
 *
 * Releases the current #CoglTexture and #EGLImageKHR and invalidates the actor.
 */
void gwe_dmabuf_content_clear (GweDmaBufContent *self);

/**
 * gwe_dmabuf_content_has_frame:
 * @self: a #GweDmaBufContent
 *
 * Returns: %TRUE if a valid texture is currently loaded
 */
gboolean gwe_dmabuf_content_has_frame (GweDmaBufContent *self);

G_END_DECLS
