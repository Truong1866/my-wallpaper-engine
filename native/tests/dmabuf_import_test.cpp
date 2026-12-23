#include "dmabuf_frame.hpp"
#include "egl_dmabuf_importer.hpp"

#include <gst/allocators/gstdmabuf.h>
#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <gst/video/video-info-dma.h>
#include <gst/video/video.h>

#include <dirent.h>

#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>

namespace {

template <typename T, auto Unref>
struct GstDeleter {
    void operator()(T* ptr) const noexcept {
        if (ptr != nullptr) {
            Unref(ptr);
        }
    }
};

using GstElementPtr = std::unique_ptr<GstElement, GstDeleter<GstElement, gst_object_unref>>;
using GstSamplePtr = std::unique_ptr<GstSample, GstDeleter<GstSample, gst_sample_unref>>;
using GstBusPtr = std::unique_ptr<GstBus, GstDeleter<GstBus, gst_object_unref>>;
using GstMessagePtr = std::unique_ptr<GstMessage, GstDeleter<GstMessage, gst_message_unref>>;

std::size_t count_open_fds() {
    DIR* dir = ::opendir("/proc/self/fd");
    if (!dir) {
        return 0;
    }
    std::size_t count = 0;
    while (dirent* ent = ::readdir(dir)) {
        if (ent->d_name[0] != '.') {
            ++count;
        }
    }
    ::closedir(dir);
    return count;
}

GstPadProbeReturn on_sink_query_probe(GstPad* /*pad*/, GstPadProbeInfo* info, gpointer /*user_data*/) {
    if ((GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM) == 0) {
        return GST_PAD_PROBE_OK;
    }
    GstQuery* query = GST_PAD_PROBE_INFO_QUERY(info);
    if (query && GST_QUERY_TYPE(query) == GST_QUERY_ALLOCATION) {
        gst_query_add_allocation_meta(query, GST_VIDEO_META_API_TYPE, nullptr);
    }
    return GST_PAD_PROBE_OK;
}

bool extract_dmabuf_frame(GstSample* sample, gwe::DmaBufFrame& out, std::string& error) {
    GstBuffer* buffer = gst_sample_get_buffer(sample);
    GstCaps* caps = gst_sample_get_caps(sample);
    if (!buffer || !caps) {
        error = "sample missing buffer or caps";
        return false;
    }

    GstVideoInfoDmaDrm drm_info;
    gst_video_info_dma_drm_init(&drm_info);
    if (!gst_video_info_dma_drm_from_caps(&drm_info, caps)) {
        error = "failed to parse GstVideoInfoDmaDrm from caps";
        return false;
    }

    GstVideoMeta* vmeta = gst_buffer_get_video_meta(buffer);
    if (!vmeta) {
        error = "buffer missing required GstVideoMeta";
        return false;
    }

    const guint n_mem = gst_buffer_n_memory(buffer);
    if (n_mem == 0) {
        error = "buffer has 0 memory blocks";
        return false;
    }

    out = gwe::DmaBufFrame{};
    out.width = vmeta->width;
    out.height = vmeta->height;
    out.drm_fourcc = drm_info.drm_fourcc;
    out.drm_modifier = drm_info.drm_modifier;
    out.has_modifier = true;
    out.n_planes = vmeta->n_planes;

    for (guint p = 0; p < vmeta->n_planes && p < gwe::kMaxDmaBufPlanes; ++p) {
        const guint mem_idx = (p < n_mem) ? p : 0;
        GstMemory* mem = gst_buffer_peek_memory(buffer, mem_idx);
        if (!mem || !gst_is_dmabuf_memory(mem)) {
            error = "memory block " + std::to_string(mem_idx) + " is not DMA-BUF";
            return false;
        }
        out.planes[p].fd = gst_dmabuf_memory_get_fd(mem);
        out.planes[p].stride = static_cast<uint32_t>(vmeta->stride[p]);
        out.planes[p].offset = static_cast<uint32_t>(vmeta->offset[p]);
    }
    return true;
}

void print_usage(const char* argv0) {
    std::cout << "Usage: " << argv0 << " <video-path> [options]\n"
              << "  --decoder <name>       (default: vah264dec)\n"
              << "  --drm-format <fmt>     e.g. NV12:0x0100000000000002 or XB24:0x0100000000000002\n"
              << "  --postproc             Insert vapostproc before appsink\n"
              << "  --external-oes         Force GL_TEXTURE_EXTERNAL_OES sampling\n"
              << "  --max-frames <N>       Default: 30\n"
              << "  --render-node <path>   Default: /dev/dri/renderD128\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::string input_path;
    std::string decoder = "vah264dec";
    std::string drm_format;
    std::string render_node = "/dev/dri/renderD128";
    bool use_postproc = false;
    bool force_oes = false;
    std::size_t max_frames = 30;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        }
        if (arg == "--decoder" && i + 1 < argc) {
            decoder = argv[++i];
        } else if (arg == "--drm-format" && i + 1 < argc) {
            drm_format = argv[++i];
        } else if (arg == "--render-node" && i + 1 < argc) {
            render_node = argv[++i];
        } else if (arg == "--postproc") {
            use_postproc = true;
        } else if (arg == "--external-oes") {
            force_oes = true;
        } else if (arg == "--max-frames" && i + 1 < argc) {
            max_frames = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (!arg.starts_with("--") && input_path.empty()) {
            input_path = std::string(arg);
        } else {
            std::cerr << "Unknown argument: " << arg << "\n";
            return 2;
        }
    }

    if (input_path.empty()) {
        std::cerr << "Missing <video-path>\n";
        print_usage(argv[0]);
        return 2;
    }

    gst_init(&argc, &argv);

    gwe::EglDmaBufImporter importer;
    std::string error;
    if (!importer.init(render_node, error)) {
        std::cerr << "EGL importer init failed: " << error << "\n";
        return 1;
    }

    const std::size_t fds_before = count_open_fds();

    std::string desc = "filesrc location=\"" + input_path + "\" ! ";
    if (decoder == "vah264dec") {
        desc += "qtdemux ! h264parse ! vah264dec ! ";
    } else if (decoder == "vah265dec") {
        desc += "qtdemux ! h265parse ! vah265dec ! ";
    } else if (decoder == "vavp9dec") {
        desc += "matroskademux ! vp9parse ! vavp9dec ! ";
    } else {
        desc += "parsebin ! " + decoder + " ! ";
    }
    if (use_postproc) {
        desc += "vapostproc ! ";
    }
    desc += "capsfilter caps=\"video/x-raw(memory:DMABuf),format=DMA_DRM";
    if (!drm_format.empty()) {
        desc += ",drm-format=" + drm_format;
    }
    desc += "\" ! appsink name=sink sync=false max-buffers=4 drop=false";

    GError* gerr = nullptr;
    GstElementPtr pipeline(gst_parse_launch(desc.c_str(), &gerr));
    if (!pipeline || gerr) {
        std::cerr << "Failed to create pipeline: " << (gerr ? gerr->message : "unknown") << "\n";
        if (gerr) g_error_free(gerr);
        return 1;
    }

    GstElementPtr sink(gst_bin_get_by_name(GST_BIN(pipeline.get()), "sink"));
    if (GstPad* sink_pad = gst_element_get_static_pad(sink.get(), "sink")) {
        gst_pad_add_probe(sink_pad, GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM, on_sink_query_probe, nullptr, nullptr);
        gst_object_unref(sink_pad);
    }

    const auto t0 = std::chrono::steady_clock::now();
    if (gst_element_set_state(pipeline.get(), GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        std::cerr << "Failed to start pipeline\n";
        gst_element_set_state(pipeline.get(), GST_STATE_NULL);
        return 1;
    }

    GstBusPtr bus(gst_element_get_bus(pipeline.get()));
    std::size_t processed = 0;
    bool logged_meta = false;
    bool external_only = false;
    uint32_t logged_fourcc = 0;
    uint64_t logged_mod = 0;
    uint32_t logged_planes = 0;
    bool done = false;
    int exit_code = 0;

    while (!done && processed < max_frames) {
        GstSamplePtr sample(gst_app_sink_try_pull_sample(GST_APP_SINK(sink.get()), 20 * GST_MSECOND));
        if (sample) {
            gwe::DmaBufFrame frame;
            if (!extract_dmabuf_frame(sample.get(), frame, error)) {
                std::cerr << "Frame extract failed: " << error << "\n";
                exit_code = 1;
                break;
            }
            if (!logged_meta) {
                logged_meta = true;
                logged_fourcc = frame.drm_fourcc;
                logged_mod = frame.drm_modifier;
                logged_planes = frame.n_planes;
                importer.is_format_supported(frame.drm_fourcc, frame.drm_modifier, external_only);
            }
            if (!importer.import_and_render(frame, force_oes, error)) {
                std::cerr << "Import/render failed at frame " << processed << ": " << error << "\n";
                exit_code = 1;
                break;
            }
            ++processed;
            continue;
        }

        GstMessagePtr msg(gst_bus_pop_filtered(
            bus.get(), static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS)));
        if (msg) {
            if (GST_MESSAGE_TYPE(msg.get()) == GST_MESSAGE_EOS) {
                done = true;
            } else {
                GError* msg_err = nullptr;
                gchar* dbg = nullptr;
                gst_message_parse_error(msg.get(), &msg_err, &dbg);
                std::cerr << "GStreamer ERROR: " << (msg_err ? msg_err->message : "unknown") << "\n";
                if (dbg) g_free(dbg);
                if (msg_err) g_error_free(msg_err);
                exit_code = 1;
                done = true;
            }
        }
    }

    const auto t1 = std::chrono::steady_clock::now();
    gst_element_set_state(pipeline.get(), GST_STATE_NULL);
    bus.reset();
    sink.reset();
    pipeline.reset();

    const std::size_t fds_after = count_open_fds();
    const auto& st = importer.stats();
    const double elapsed = std::chrono::duration<double>(t1 - t0).count();

    std::cout << "=== EGL DMA-BUF Import & Render Report ===\n"
              << "EGL platform:     " << importer.platform_name() << "\n"
              << "EGL vendor/ver:   " << importer.egl_vendor() << " / " << importer.egl_version() << "\n"
              << "GL renderer:      " << importer.gl_renderer() << "\n"
              << "Modifiers ext:    " << (importer.has_modifier_ext() ? "YES" : "NO") << "\n"
              << "Fence sync ext:   " << (importer.has_fence_sync_ext() ? "YES" : "NO") << "\n"
              << "DRM FourCC:       " << (logged_fourcc ? gwe::fourcc_to_string(logged_fourcc) : "(none)")
              << " (0x" << std::hex << std::setw(8) << std::setfill('0') << logged_fourcc << std::dec << ")\n"
              << "DRM Modifier:     0x" << std::hex << std::setw(16) << std::setfill('0') << logged_mod << std::dec << "\n"
              << "External only:    " << (external_only ? "YES" : "NO") << "\n"
              << "Planes:           " << logged_planes << "\n"
              << "Frames imported:  " << st.import_ok << " ok / " << st.import_fail << " fail\n"
              << "Textures created: " << st.textures_created << "\n"
              << "Frames rendered:  " << st.render_ok << "\n"
              << "Sync ok / errors: " << st.sync_ok << " / " << st.sync_errors << "\n"
              << "Non-black FBO px: " << st.last_non_black_pixels << " / " << (128 * 128) << "\n"
              << "CPU src mappings: " << st.cpu_mappings << "\n"
              << "Open FDs (b/a):   " << fds_before << " -> " << fds_after
              << " (delta=" << (static_cast<long>(fds_after) - static_cast<long>(fds_before)) << ")\n"
              << std::fixed << std::setprecision(3)
              << "Elapsed:          " << elapsed << " s\n";

    if (exit_code == 0 && (st.render_ok == 0 || st.last_non_black_pixels == 0)) {
        std::cerr << "Error: rendered FBO contained no non-black pixels.\n";
        return 1;
    }
    if (exit_code == 0 && fds_after != fds_before) {
        std::cerr << "Warning: open FD count changed by "
                  << (static_cast<long>(fds_after) - static_cast<long>(fds_before)) << "\n";
    }
    return exit_code;
}
