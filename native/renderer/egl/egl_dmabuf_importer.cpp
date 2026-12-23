#include "egl_dmabuf_importer.hpp"

#include <fcntl.h>
#include <gbm.h>

#include <array>
#include <cstring>
#include <sstream>
#include <vector>

namespace gwe {

namespace {

bool has_extension(const char* ext_str, const char* target) {
    if (!ext_str || !target) {
        return false;
    }
    const std::size_t target_len = std::strlen(target);
    const char* p = ext_str;
    while ((p = std::strstr(p, target)) != nullptr) {
        const bool start_ok = (p == ext_str) || (p[-1] == ' ');
        const bool end_ok = (p[target_len] == '\0') || (p[target_len] == ' ');
        if (start_ok && end_ok) {
            return true;
        }
        p += target_len;
    }
    return false;
}

GLuint compile_shader(GLenum type, const char* src, std::string& error) {
    GLuint shader = glCreateShader(type);
    if (!shader) {
        error = "glCreateShader failed";
        return 0;
    }
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512]{};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        error = std::string("shader compile error: ") + log;
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

constexpr const char* kVertSrc = R"(
attribute vec2 a_pos;
attribute vec2 a_uv;
varying vec2 v_uv;
void main() {
    v_uv = a_uv;
    gl_Position = vec4(a_pos, 0.0, 1.0);
}
)";

constexpr const char* kFrag2DSrc = R"(
precision mediump float;
varying vec2 v_uv;
uniform sampler2D u_tex;
void main() {
    gl_FragColor = texture2D(u_tex, v_uv);
}
)";

constexpr const char* kFragOesSrc = R"(
#extension GL_OES_EGL_image_external : require
precision mediump float;
varying vec2 v_uv;
uniform samplerExternalOES u_tex;
void main() {
    gl_FragColor = texture2D(u_tex, v_uv);
}
)";

std::string egl_err_hex() {
    std::ostringstream oss;
    oss << "0x" << std::hex << eglGetError();
    return oss.str();
}

}  // namespace

EglDmaBufImporter::~EglDmaBufImporter() {
    shutdown();
}

bool EglDmaBufImporter::init(const std::string& render_node, std::string& error) {
    shutdown();

    const char* client_exts = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    auto get_platform_display = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
        eglGetProcAddress("eglGetPlatformDisplayEXT"));

    if (has_extension(client_exts, "EGL_MESA_platform_gbm") && get_platform_display) {
        const int fd = ::open(render_node.c_str(), O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            drm_fd_.reset(fd);
            gbm_ = gbm_create_device(drm_fd_.get());
            if (gbm_) {
                display_ = get_platform_display(EGL_PLATFORM_GBM_KHR, gbm_, nullptr);
                if (display_ != EGL_NO_DISPLAY) {
                    platform_name_ = "GBM (" + render_node + ")";
                }
            }
        }
    }

    if (display_ == EGL_NO_DISPLAY &&
        has_extension(client_exts, "EGL_MESA_platform_surfaceless") &&
        get_platform_display) {
        display_ = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (display_ != EGL_NO_DISPLAY) {
            platform_name_ = "Surfaceless";
        }
    }

    if (display_ == EGL_NO_DISPLAY) {
        error = "failed to obtain EGLDisplay (GBM and surfaceless both failed)";
        shutdown();
        return false;
    }

    EGLint major = 0;
    EGLint minor = 0;
    if (!eglInitialize(display_, &major, &minor)) {
        error = "eglInitialize failed: " + egl_err_hex();
        shutdown();
        return false;
    }

    const char* v = eglQueryString(display_, EGL_VENDOR);
    const char* ver = eglQueryString(display_, EGL_VERSION);
    const char* exts = eglQueryString(display_, EGL_EXTENSIONS);
    egl_vendor_ = v ? v : "(unknown)";
    egl_version_ = ver ? ver : "(unknown)";

    has_dmabuf_import_ = has_extension(exts, "EGL_EXT_image_dma_buf_import");
    has_dmabuf_modifiers_ = has_extension(exts, "EGL_EXT_image_dma_buf_import_modifiers");
    has_fence_sync_ = has_extension(exts, "EGL_KHR_fence_sync");

    if (!has_dmabuf_import_) {
        error = "missing EGL_EXT_image_dma_buf_import extension";
        shutdown();
        return false;
    }

    eglCreateImageKHR_ = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    eglDestroyImageKHR_ = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    glEGLImageTargetTexture2DOES_ = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
        eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    eglQueryDmaBufFormatsEXT_ = reinterpret_cast<PFNEGLQUERYDMABUFFORMATSEXTPROC>(
        eglGetProcAddress("eglQueryDmaBufFormatsEXT"));
    eglQueryDmaBufModifiersEXT_ = reinterpret_cast<PFNEGLQUERYDMABUFMODIFIERSEXTPROC>(
        eglGetProcAddress("eglQueryDmaBufModifiersEXT"));
    eglCreateSyncKHR_ = reinterpret_cast<PFNEGLCREATESYNCKHRPROC>(eglGetProcAddress("eglCreateSyncKHR"));
    eglClientWaitSyncKHR_ = reinterpret_cast<PFNEGLCLIENTWAITSYNCKHRPROC>(eglGetProcAddress("eglClientWaitSyncKHR"));
    eglDestroySyncKHR_ = reinterpret_cast<PFNEGLDESTROYSYNCKHRPROC>(eglGetProcAddress("eglDestroySyncKHR"));

    if (!eglCreateImageKHR_ || !eglDestroyImageKHR_ || !glEGLImageTargetTexture2DOES_) {
        error = "failed to resolve required EGLImage/GL extension entrypoints";
        shutdown();
        return false;
    }

    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        error = "eglBindAPI(EGL_OPENGL_ES_API) failed: " + egl_err_hex();
        shutdown();
        return false;
    }

    constexpr EGLint config_attribs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_NONE,
    };
    EGLConfig config = nullptr;
    EGLint num_configs = 0;
    if (!eglChooseConfig(display_, config_attribs, &config, 1, &num_configs) || num_configs < 1) {
        error = "eglChooseConfig failed: " + egl_err_hex();
        shutdown();
        return false;
    }

    constexpr EGLint ctx_attribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 2,
        EGL_NONE,
    };
    context_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, ctx_attribs);
    if (context_ == EGL_NO_CONTEXT) {
        error = "eglCreateContext failed: " + egl_err_hex();
        shutdown();
        return false;
    }

    if (!eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, context_)) {
        error = "eglMakeCurrent(surfaceless) failed: " + egl_err_hex();
        shutdown();
        return false;
    }

    const char* gl_ren = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    gl_renderer_ = gl_ren ? gl_ren : "(unknown)";

    if (!init_gl_resources(error)) {
        shutdown();
        return false;
    }
    return true;
}

bool EglDmaBufImporter::create_program(GLenum /*tex_target*/, GLuint& out_program, std::string& error) {
    const char* frag_src = (out_program == 1) ? kFragOesSrc : kFrag2DSrc;
    GLuint vs = compile_shader(GL_VERTEX_SHADER, kVertSrc, error);
    if (!vs) return false;
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, frag_src, error);
    if (!fs) {
        glDeleteShader(vs);
        return false;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, 0, "a_pos");
    glBindAttribLocation(prog, 1, "a_uv");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512]{};
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        error = std::string("program link error: ") + log;
        glDeleteProgram(prog);
        return false;
    }

    out_program = prog;
    return true;
}

bool EglDmaBufImporter::init_gl_resources(std::string& error) {
    prog_2d_ = 0;
    if (!create_program(GL_TEXTURE_2D, prog_2d_, error)) {
        return false;
    }
    prog_oes_ = 1;
    std::string oes_err;
    if (!create_program(GL_TEXTURE_EXTERNAL_OES, prog_oes_, oes_err)) {
        prog_oes_ = 0;
    }

    // Interleaved quad: x, y, u, v
    constexpr float kQuad[] = {
        -1.0f, -1.0f, 0.0f, 0.0f,
         1.0f, -1.0f, 1.0f, 0.0f,
        -1.0f,  1.0f, 0.0f, 1.0f,
         1.0f,  1.0f, 1.0f, 1.0f,
    };
    glGenBuffers(1, &vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);

    glGenTextures(1, &fbo_tex_);
    glBindTexture(GL_TEXTURE_2D, fbo_tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kFboSize, kFboSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fbo_tex_, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        error = "offscreen FBO is incomplete";
        return false;
    }
    return true;
}

bool EglDmaBufImporter::is_format_supported(uint32_t fourcc, uint64_t modifier, bool& external_only) const {
    external_only = false;
    if (!has_dmabuf_modifiers_ || !eglQueryDmaBufModifiersEXT_) {
        return false;
    }
    EGLint num_mods = 0;
    if (!eglQueryDmaBufModifiersEXT_(display_, static_cast<EGLint>(fourcc), 0, nullptr, nullptr, &num_mods) ||
        num_mods <= 0) {
        return false;
    }
    std::vector<EGLuint64KHR> mods(static_cast<std::size_t>(num_mods));
    std::vector<EGLBoolean> ext_only(static_cast<std::size_t>(num_mods));
    if (!eglQueryDmaBufModifiersEXT_(
            display_, static_cast<EGLint>(fourcc), num_mods, mods.data(), ext_only.data(), &num_mods)) {
        return false;
    }
    for (EGLint i = 0; i < num_mods; ++i) {
        if (mods[static_cast<std::size_t>(i)] == modifier) {
            external_only = (ext_only[static_cast<std::size_t>(i)] == EGL_TRUE);
            return true;
        }
    }
    return false;
}

bool EglDmaBufImporter::import_and_render(const DmaBufFrame& frame, bool force_external_oes, std::string& error) {
    if (!validate_dmabuf_frame(frame, error)) {
        ++stats_.import_fail;
        return false;
    }

    if (frame.has_modifier && !has_dmabuf_modifiers_) {
        error = "frame requires DRM modifier but EGL_EXT_image_dma_buf_import_modifiers is unavailable";
        ++stats_.import_fail;
        return false;
    }

    static constexpr std::array<EGLint, kMaxDmaBufPlanes> kFdAttr = {
        EGL_DMA_BUF_PLANE0_FD_EXT,
        EGL_DMA_BUF_PLANE1_FD_EXT,
        EGL_DMA_BUF_PLANE2_FD_EXT,
        EGL_DMA_BUF_PLANE3_FD_EXT,
    };
    static constexpr std::array<EGLint, kMaxDmaBufPlanes> kOffAttr = {
        EGL_DMA_BUF_PLANE0_OFFSET_EXT,
        EGL_DMA_BUF_PLANE1_OFFSET_EXT,
        EGL_DMA_BUF_PLANE2_OFFSET_EXT,
        EGL_DMA_BUF_PLANE3_OFFSET_EXT,
    };
    static constexpr std::array<EGLint, kMaxDmaBufPlanes> kPitchAttr = {
        EGL_DMA_BUF_PLANE0_PITCH_EXT,
        EGL_DMA_BUF_PLANE1_PITCH_EXT,
        EGL_DMA_BUF_PLANE2_PITCH_EXT,
        EGL_DMA_BUF_PLANE3_PITCH_EXT,
    };
    static constexpr std::array<EGLint, kMaxDmaBufPlanes> kModLoAttr = {
        EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
        EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
        EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT,
        EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT,
    };
    static constexpr std::array<EGLint, kMaxDmaBufPlanes> kModHiAttr = {
        EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,
        EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT,
        EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT,
        EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT,
    };

    std::vector<EGLint> attribs;
    attribs.reserve(32);
    attribs.push_back(EGL_WIDTH);
    attribs.push_back(static_cast<EGLint>(frame.width));
    attribs.push_back(EGL_HEIGHT);
    attribs.push_back(static_cast<EGLint>(frame.height));
    attribs.push_back(EGL_LINUX_DRM_FOURCC_EXT);
    attribs.push_back(static_cast<EGLint>(frame.drm_fourcc));

    for (uint32_t p = 0; p < frame.n_planes; ++p) {
        attribs.push_back(kFdAttr[p]);
        attribs.push_back(frame.planes[p].fd);
        attribs.push_back(kOffAttr[p]);
        attribs.push_back(static_cast<EGLint>(frame.planes[p].offset));
        attribs.push_back(kPitchAttr[p]);
        attribs.push_back(static_cast<EGLint>(frame.planes[p].stride));
        if (frame.has_modifier) {
            attribs.push_back(kModLoAttr[p]);
            attribs.push_back(static_cast<EGLint>(frame.drm_modifier & 0xFFFFFFFFull));
            attribs.push_back(kModHiAttr[p]);
            attribs.push_back(static_cast<EGLint>((frame.drm_modifier >> 32) & 0xFFFFFFFFull));
        }
    }
    attribs.push_back(EGL_NONE);

    EGLImageKHR image = eglCreateImageKHR_(
        display_,
        EGL_NO_CONTEXT,
        EGL_LINUX_DMA_BUF_EXT,
        nullptr,
        attribs.data());
    if (image == EGL_NO_IMAGE_KHR) {
        error = "eglCreateImageKHR failed for " + fourcc_to_string(frame.drm_fourcc) +
                ": " + egl_err_hex();
        ++stats_.import_fail;
        return false;
    }
    ++stats_.import_ok;

    bool external_only = false;
    if (frame.has_modifier) {
        is_format_supported(frame.drm_fourcc, frame.drm_modifier, external_only);
    }
    const bool use_oes = (force_external_oes || external_only || frame.n_planes > 1) && (prog_oes_ != 0);
    const GLenum target = use_oes ? GL_TEXTURE_EXTERNAL_OES : GL_TEXTURE_2D;
    const GLuint prog = use_oes ? prog_oes_ : prog_2d_;

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(target, tex);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glEGLImageTargetTexture2DOES_(target, image);
    const GLenum tex_err = glGetError();
    if (tex_err != GL_NO_ERROR) {
        std::ostringstream oss;
        oss << "glEGLImageTargetTexture2DOES failed: GL error 0x" << std::hex << tex_err;
        error = oss.str();
        glDeleteTextures(1, &tex);
        eglDestroyImageKHR_(display_, image);
        ++stats_.import_fail;
        return false;
    }
    ++stats_.textures_created;

    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, kFboSize, kFboSize);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glUseProgram(prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(target, tex);
    const GLint loc = glGetUniformLocation(prog, "u_tex");
    if (loc >= 0) {
        glUniform1i(loc, 0);
    }

    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          reinterpret_cast<const void*>(2 * sizeof(float)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);

    // Explicit GPU sync before releasing the EGLImage and returning DMA-BUF to producer.
    if (has_fence_sync_ && eglCreateSyncKHR_ && eglClientWaitSyncKHR_ && eglDestroySyncKHR_) {
        EGLSyncKHR sync = eglCreateSyncKHR_(display_, EGL_SYNC_FENCE_KHR, nullptr);
        if (sync != EGL_NO_SYNC_KHR) {
            const EGLint wait_rc = eglClientWaitSyncKHR_(
                display_, sync, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, 2'000'000'000ull);
            eglDestroySyncKHR_(display_, sync);
            if (wait_rc == EGL_CONDITION_SATISFIED_KHR) {
                ++stats_.sync_ok;
            } else {
                ++stats_.sync_errors;
            }
        } else {
            glFinish();
            ++stats_.sync_errors;
        }
    } else {
        glFinish();
        ++stats_.sync_ok;
    }

    const GLenum draw_err = glGetError();
    if (draw_err != GL_NO_ERROR) {
        std::ostringstream oss;
        oss << "GL render error: 0x" << std::hex << draw_err;
        error = oss.str();
        glDeleteTextures(1, &tex);
        eglDestroyImageKHR_(display_, image);
        return false;
    }

    // Verify rendered output in the FBO (reads tiny 128x128 FBO, never maps the source DMA-BUF).
    if (stats_.render_ok == 0) {
        std::vector<uint8_t> pixels(static_cast<std::size_t>(kFboSize * kFboSize * 4), 0);
        glReadPixels(0, 0, kFboSize, kFboSize, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        uint32_t non_black = 0;
        for (std::size_t i = 0; i < pixels.size(); i += 4) {
            if (pixels[i] > 5 || pixels[i + 1] > 5 || pixels[i + 2] > 5) {
                ++non_black;
            }
        }
        stats_.last_non_black_pixels = non_black;
    }
    ++stats_.render_ok;

    glDeleteTextures(1, &tex);
    eglDestroyImageKHR_(display_, image);
    return true;
}

void EglDmaBufImporter::shutdown() noexcept {
    if (display_ != EGL_NO_DISPLAY && context_ != EGL_NO_CONTEXT) {
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, context_);
        if (fbo_) {
            glDeleteFramebuffers(1, &fbo_);
            fbo_ = 0;
        }
        if (fbo_tex_) {
            glDeleteTextures(1, &fbo_tex_);
            fbo_tex_ = 0;
        }
        if (vbo_) {
            glDeleteBuffers(1, &vbo_);
            vbo_ = 0;
        }
        if (prog_2d_) {
            glDeleteProgram(prog_2d_);
            prog_2d_ = 0;
        }
        if (prog_oes_) {
            glDeleteProgram(prog_oes_);
            prog_oes_ = 0;
        }
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display_, context_);
        context_ = EGL_NO_CONTEXT;
    }
    if (display_ != EGL_NO_DISPLAY) {
        eglTerminate(display_);
        display_ = EGL_NO_DISPLAY;
    }
    if (gbm_) {
        gbm_device_destroy(gbm_);
        gbm_ = nullptr;
    }
    drm_fd_.reset();
}

}  // namespace gwe
