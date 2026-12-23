#pragma once

#include "dmabuf_frame.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <cstdint>
#include <string>

struct gbm_device;

namespace gwe {

struct ImportStats {
    std::size_t import_ok = 0;
    std::size_t import_fail = 0;
    std::size_t textures_created = 0;
    std::size_t render_ok = 0;
    std::size_t sync_ok = 0;
    std::size_t sync_errors = 0;
    std::size_t cpu_mappings = 0;
    uint32_t last_non_black_pixels = 0;
};

class EglDmaBufImporter {
public:
    EglDmaBufImporter() = default;
    ~EglDmaBufImporter();

    EglDmaBufImporter(const EglDmaBufImporter&) = delete;
    EglDmaBufImporter& operator=(const EglDmaBufImporter&) = delete;

    bool init(const std::string& render_node, std::string& error);
    void shutdown() noexcept;

    bool is_format_supported(uint32_t fourcc, uint64_t modifier, bool& external_only) const;

    // Imports frame -> EGLImageKHR -> GL texture, renders to offscreen FBO, waits on EGL fence sync.
    // Releases EGLImage and texture before returning so the caller can safely recycle the DMA-BUF.
    bool import_and_render(const DmaBufFrame& frame, bool force_external_oes, std::string& error);

    const ImportStats& stats() const noexcept { return stats_; }
    const std::string& platform_name() const noexcept { return platform_name_; }
    const std::string& egl_vendor() const noexcept { return egl_vendor_; }
    const std::string& egl_version() const noexcept { return egl_version_; }
    const std::string& gl_renderer() const noexcept { return gl_renderer_; }
    bool has_modifier_ext() const noexcept { return has_dmabuf_modifiers_; }
    bool has_fence_sync_ext() const noexcept { return has_fence_sync_; }

private:
    bool init_gl_resources(std::string& error);
    bool create_program(GLenum tex_target, GLuint& out_program, std::string& error);

    UniqueFd drm_fd_;
    gbm_device* gbm_ = nullptr;
    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLContext context_ = EGL_NO_CONTEXT;

    PFNEGLCREATEIMAGEKHRPROC eglCreateImageKHR_ = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC eglDestroyImageKHR_ = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC glEGLImageTargetTexture2DOES_ = nullptr;
    PFNEGLQUERYDMABUFFORMATSEXTPROC eglQueryDmaBufFormatsEXT_ = nullptr;
    PFNEGLQUERYDMABUFMODIFIERSEXTPROC eglQueryDmaBufModifiersEXT_ = nullptr;
    PFNEGLCREATESYNCKHRPROC eglCreateSyncKHR_ = nullptr;
    PFNEGLCLIENTWAITSYNCKHRPROC eglClientWaitSyncKHR_ = nullptr;
    PFNEGLDESTROYSYNCKHRPROC eglDestroySyncKHR_ = nullptr;

    bool has_dmabuf_import_ = false;
    bool has_dmabuf_modifiers_ = false;
    bool has_fence_sync_ = false;

    GLuint fbo_ = 0;
    GLuint fbo_tex_ = 0;
    GLuint vbo_ = 0;
    GLuint prog_2d_ = 0;
    GLuint prog_oes_ = 0;

    static constexpr GLsizei kFboSize = 128;

    std::string platform_name_;
    std::string egl_vendor_;
    std::string egl_version_;
    std::string gl_renderer_;
    ImportStats stats_;
};

}  // namespace gwe
