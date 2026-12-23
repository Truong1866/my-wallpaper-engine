#include "dmabuf_content.h"

#include <drm/drm_fourcc.h>
#include <gio/gio.h>

struct _GweDmaBufContent {
    GObject parent_instance;

    CoglContext *context;            /* owned ref */
    CoglRendererEGL *renderer_egl;   /* borrowed from context -> display -> renderer */
    CoglTexture *texture;            /* owned ref */
    EGLImageKHR egl_image;           /* owned EGLImageKHR */

    uint32_t width;
    uint32_t height;
};

static void gwe_dmabuf_content_iface_init (ClutterContentInterface *iface);

G_DEFINE_TYPE_WITH_CODE (GweDmaBufContent,
                         gwe_dmabuf_content,
                         G_TYPE_OBJECT,
                         G_IMPLEMENT_INTERFACE (CLUTTER_TYPE_CONTENT,
                                                gwe_dmabuf_content_iface_init))

static gboolean drm_fourcc_to_cogl_format (uint32_t fourcc, CoglPixelFormat *out_format) {
    if (!out_format) {
        return FALSE;
    }
    switch (fourcc) {
        case DRM_FORMAT_XBGR8888:  /* 'XB24' -> R, G, B, X in memory (little-endian) */
            *out_format = COGL_PIXEL_FORMAT_RGBX_8888;
            return TRUE;
        case DRM_FORMAT_ABGR8888:  /* 'AB24' -> R, G, B, A in memory */
            *out_format = COGL_PIXEL_FORMAT_RGBA_8888_PRE;
            return TRUE;
        case DRM_FORMAT_ARGB8888:  /* 'AR24' -> B, G, R, A in memory */
            *out_format = COGL_PIXEL_FORMAT_BGRA_8888_PRE;
            return TRUE;
        case DRM_FORMAT_XRGB8888:  /* 'XR24' -> B, G, R, X in memory */
            *out_format = COGL_PIXEL_FORMAT_BGRX_8888;
            return TRUE;
        default:
            return FALSE;
    }
}

static void release_frame_resources (GweDmaBufContent *self) {
    g_clear_object (&self->texture);
    if (self->egl_image != EGL_NO_IMAGE_KHR && self->renderer_egl != NULL) {
        GError *destroy_err = NULL;
        if (!cogl_renderer_egl_destroy_image (self->renderer_egl, self->egl_image, &destroy_err)) {
            if (destroy_err) {
                g_warning ("GweDmaBufContent: failed to destroy EGLImage: %s", destroy_err->message);
                g_error_free (destroy_err);
            }
        }
        self->egl_image = EGL_NO_IMAGE_KHR;
    }
    self->width = 0;
    self->height = 0;
}

static gboolean gwe_dmabuf_content_get_preferred_size (ClutterContent *content,
                                                       gfloat         *width,
                                                       gfloat         *height) {
    GweDmaBufContent *self = GWE_DMABUF_CONTENT (content);
    if (!self->texture || self->width == 0 || self->height == 0) {
        return FALSE;
    }
    if (width) {
        *width = (gfloat) self->width;
    }
    if (height) {
        *height = (gfloat) self->height;
    }
    return TRUE;
}

static void gwe_dmabuf_content_paint_content (ClutterContent      *content,
                                              ClutterActor        *actor,
                                              ClutterPaintNode    *root,
                                              ClutterPaintContext *paint_context) {
    GweDmaBufContent *self = GWE_DMABUF_CONTENT (content);
    (void) paint_context;

    if (!self->texture) {
        return;
    }

    ClutterActorBox box;
    clutter_actor_get_allocation_box (actor, &box);

    const float alloc_w = box.x2 - box.x1;
    const float alloc_h = box.y2 - box.y1;
    if (alloc_w <= 0.0f || alloc_h <= 0.0f) {
        return;
    }

    ClutterActorBox rect = {
        0.0f,
        0.0f,
        alloc_w,
        alloc_h,
    };

    /* Aspect-fill (cover) UV crop so one shared texture fits monitors with different aspect ratios. */
    float u1 = 0.0f;
    float v1 = 0.0f;
    float u2 = 1.0f;
    float v2 = 1.0f;
    if (self->width > 0 && self->height > 0) {
        const float tex_aspect = (float) self->width / (float) self->height;
        const float actor_aspect = alloc_w / alloc_h;
        if (tex_aspect > actor_aspect) {
            const float visible_u = actor_aspect / tex_aspect;
            const float margin = (1.0f - visible_u) * 0.5f;
            u1 = margin;
            u2 = 1.0f - margin;
        } else if (actor_aspect > tex_aspect) {
            const float visible_v = tex_aspect / actor_aspect;
            const float margin = (1.0f - visible_v) * 0.5f;
            v1 = margin;
            v2 = 1.0f - margin;
        }
    }

    g_autoptr (ClutterPaintNode) node = clutter_texture_node_new (
        self->texture,
        NULL,
        CLUTTER_SCALING_FILTER_LINEAR,
        CLUTTER_SCALING_FILTER_LINEAR);
    clutter_paint_node_add_texture_rectangle (node, &rect, u1, v1, u2, v2);
    clutter_paint_node_add_child (root, node);
}

static void gwe_dmabuf_content_iface_init (ClutterContentInterface *iface) {
    iface->get_preferred_size = gwe_dmabuf_content_get_preferred_size;
    iface->paint_content = gwe_dmabuf_content_paint_content;
}

static void gwe_dmabuf_content_finalize (GObject *object) {
    GweDmaBufContent *self = GWE_DMABUF_CONTENT (object);
    release_frame_resources (self);
    self->renderer_egl = NULL;
    g_clear_object (&self->context);
    G_OBJECT_CLASS (gwe_dmabuf_content_parent_class)->finalize (object);
}

static void gwe_dmabuf_content_class_init (GweDmaBufContentClass *klass) {
    GObjectClass *object_class = G_OBJECT_CLASS (klass);
    object_class->finalize = gwe_dmabuf_content_finalize;
}

static void gwe_dmabuf_content_init (GweDmaBufContent *self) {
    self->context = NULL;
    self->renderer_egl = NULL;
    self->texture = NULL;
    self->egl_image = EGL_NO_IMAGE_KHR;
    self->width = 0;
    self->height = 0;
}

GweDmaBufContent *gwe_dmabuf_content_new (CoglContext *context) {
    g_return_val_if_fail (context != NULL, NULL);

    CoglDisplay *display = cogl_context_get_display (context);
    CoglRenderer *renderer = display ? cogl_display_get_renderer (display) : NULL;
    g_return_val_if_fail (renderer != NULL && COGL_IS_RENDERER_EGL (renderer), NULL);

    GweDmaBufContent *self = GWE_DMABUF_CONTENT (g_object_new (GWE_TYPE_DMABUF_CONTENT, NULL));
    self->context = g_object_ref (context);
    self->renderer_egl = COGL_RENDERER_EGL (renderer);
    return self;
}

gboolean gwe_dmabuf_content_update_dmabuf (GweDmaBufContent  *self,
                                           uint32_t           width,
                                           uint32_t           height,
                                           uint32_t           drm_fourcc,
                                           uint64_t           modifier,
                                           int                fd,
                                           uint32_t           stride,
                                           uint32_t           offset,
                                           GError           **error) {
    g_return_val_if_fail (GWE_IS_DMABUF_CONTENT (self), FALSE);
    g_return_val_if_fail (self->context != NULL && self->renderer_egl != NULL, FALSE);

    if (width == 0 || height == 0 || fd < 0 || stride == 0) {
        g_set_error (error,
                     G_IO_ERROR,
                     G_IO_ERROR_INVALID_ARGUMENT,
                     "Invalid DMA-BUF parameters (size=%ux%u, fd=%d, stride=%u)",
                     width, height, fd, stride);
        return FALSE;
    }

    CoglPixelFormat cogl_format = COGL_PIXEL_FORMAT_ANY;
    if (!drm_fourcc_to_cogl_format (drm_fourcc, &cogl_format)) {
        g_set_error (error,
                     G_IO_ERROR,
                     G_IO_ERROR_NOT_SUPPORTED,
                     "Unsupported DRM FourCC 0x%08x (use vapostproc to export XB24/AR24/AB24/XR24)",
                     drm_fourcc);
        return FALSE;
    }

    const int fds[1] = { fd };
    const uint32_t strides[1] = { stride };
    const uint32_t offsets[1] = { offset };
    const uint64_t modifiers[1] = { modifier };

    EGLImageKHR new_image = cogl_renderer_egl_create_dmabuf_image (
        self->renderer_egl,
        width,
        height,
        drm_fourcc,
        1,
        fds,
        strides,
        offsets,
        modifiers,
        error);
    if (new_image == EGL_NO_IMAGE_KHR) {
        return FALSE;
    }

    CoglTexture *new_texture = cogl_texture_2d_new_from_egl_image (
        self->context,
        (int) width,
        (int) height,
        cogl_format,
        new_image,
        COGL_EGL_IMAGE_FLAG_NO_GET_DATA,
        error);
    if (!new_texture) {
        GError *destroy_err = NULL;
        cogl_renderer_egl_destroy_image (self->renderer_egl, new_image, &destroy_err);
        if (destroy_err) {
            g_error_free (destroy_err);
        }
        return FALSE;
    }

    /* Swap only after both EGLImage and CoglTexture succeed. */
    release_frame_resources (self);
    self->egl_image = new_image;
    self->texture = new_texture;
    self->width = width;
    self->height = height;

    clutter_content_invalidate (CLUTTER_CONTENT (self));
    return TRUE;
}

void gwe_dmabuf_content_clear (GweDmaBufContent *self) {
    g_return_if_fail (GWE_IS_DMABUF_CONTENT (self));
    release_frame_resources (self);
    clutter_content_invalidate (CLUTTER_CONTENT (self));
}

gboolean gwe_dmabuf_content_has_frame (GweDmaBufContent *self) {
    g_return_val_if_fail (GWE_IS_DMABUF_CONTENT (self), FALSE);
    return self->texture != NULL;
}
