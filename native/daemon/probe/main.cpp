#include <gst/allocators/gstdmabuf.h>
#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <gst/video/video-info-dma.h>
#include <gst/video/video.h>

#include <sys/resource.h>

#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

template <typename T, auto Unref>
struct GstDeleter {
    void operator()(T* ptr) const noexcept {
        if (ptr != nullptr) {
            Unref(ptr);
        }
    }
};

struct GCharDeleter {
    void operator()(gchar* ptr) const noexcept {
        if (ptr != nullptr) {
            g_free(ptr);
        }
    }
};

using GstElementPtr = std::unique_ptr<GstElement, GstDeleter<GstElement, gst_object_unref>>;
using GstBusPtr = std::unique_ptr<GstBus, GstDeleter<GstBus, gst_object_unref>>;
using GstSamplePtr = std::unique_ptr<GstSample, GstDeleter<GstSample, gst_sample_unref>>;
using GstCapsPtr = std::unique_ptr<GstCaps, GstDeleter<GstCaps, gst_caps_unref>>;
using GstMessagePtr = std::unique_ptr<GstMessage, GstDeleter<GstMessage, gst_message_unref>>;
using GCharPtr = std::unique_ptr<gchar, GCharDeleter>;

struct Options {
    std::string input_path;
    std::string decoder = "auto";
    bool force_dmabuf = false;
    bool use_postproc = false;
    std::string postproc_format;
    std::string drm_format;
    bool require_dmabuf = false;
    std::optional<std::size_t> max_frames;
};

struct ProbeStats {
    std::size_t frames = 0;
    std::size_t dmabuf_frames = 0;
    bool caps_logged = false;
    bool is_dmabuf = false;
    std::string caps_str;
    std::string drm_format_str;
    guint32 drm_fourcc = 0;
    guint64 drm_modifier = 0;
    guint n_planes = 0;
    guint n_memories = 0;
    std::vector<int> fds;
    gint width = 0;
    gint height = 0;
    std::vector<gsize> strides;
    std::vector<gsize> offsets;
    std::vector<std::string> allocators;
    std::string selected_decoder_name;
    std::string selected_decoder_klass;
    guint selected_decoder_rank = 0;
    double elapsed_sec = 0.0;
    double user_cpu_sec = 0.0;
    double sys_cpu_sec = 0.0;
    long peak_rss_kb = 0;
};

void print_usage(const char* argv0) {
    std::cout
        << "Usage: " << argv0 << " <video-path> [options]\n"
        << "\n"
        << "Options:\n"
        << "  --decoder <name>          Decoder element (default: auto via decodebin3)\n"
        << "  --force-dmabuf            Force video/x-raw(memory:DMABuf) caps on sink\n"
        << "  --postproc                Insert vapostproc before appsink\n"
        << "  --postproc-format <fmt>   Request format on postproc/sink (e.g. BGRx, RGBA)\n"
        << "  --drm-format <fourcc>     Request drm-format on DMABuf caps (e.g. XB24:0x0100000000000002)\n"
        << "  --require-dmabuf          Exit non-zero if decoded buffers are not DMA-BUF\n"
        << "  --max-frames <N>          Stop after N decoded frames\n"
        << "  --help                    Show this help message\n";
}

bool parse_args(int argc, char** argv, Options& opts, bool& show_help) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            show_help = true;
            return true;
        }
        if (arg == "--decoder" && i + 1 < argc) {
            opts.decoder = argv[++i];
        } else if (arg == "--force-dmabuf") {
            opts.force_dmabuf = true;
        } else if (arg == "--postproc") {
            opts.use_postproc = true;
        } else if (arg == "--postproc-format" && i + 1 < argc) {
            opts.use_postproc = true;
            opts.postproc_format = argv[++i];
        } else if (arg == "--drm-format" && i + 1 < argc) {
            opts.force_dmabuf = true;
            opts.drm_format = argv[++i];
        } else if (arg == "--require-dmabuf") {
            opts.require_dmabuf = true;
        } else if (arg == "--max-frames" && i + 1 < argc) {
            opts.max_frames = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (!arg.starts_with("--") && opts.input_path.empty()) {
            opts.input_path = std::string(arg);
        } else {
            std::cerr << "Unknown or incomplete argument: " << arg << "\n";
            return false;
        }
    }

    if (opts.input_path.empty()) {
        std::cerr << "Error: missing <video-path>.\n";
        return false;
    }
    return true;
}

std::string fourcc_to_string(guint32 fourcc) {
    char buf[5] = {
        static_cast<char>(fourcc & 0xFF),
        static_cast<char>((fourcc >> 8) & 0xFF),
        static_cast<char>((fourcc >> 16) & 0xFF),
        static_cast<char>((fourcc >> 24) & 0xFF),
        '\0',
    };
    return std::string(buf);
}

double timeval_to_sec(const timeval& tv) {
    return static_cast<double>(tv.tv_sec) + static_cast<double>(tv.tv_usec) / 1'000'000.0;
}

void inspect_sample_metadata(GstSample* sample, ProbeStats& stats) {
    GstBuffer* buffer = gst_sample_get_buffer(sample);
    GstCaps* caps = gst_sample_get_caps(sample);
    if (!buffer || !caps) {
        return;
    }

    const guint n_mem = gst_buffer_n_memory(buffer);
    bool all_dmabuf = (n_mem > 0);
    for (guint i = 0; i < n_mem; ++i) {
        GstMemory* mem = gst_buffer_peek_memory(buffer, i);
        if (!mem || !gst_is_dmabuf_memory(mem)) {
            all_dmabuf = false;
        }
    }
    if (all_dmabuf) {
        ++stats.dmabuf_frames;
    }

    if (stats.caps_logged) {
        return;
    }
    stats.caps_logged = true;
    stats.is_dmabuf = all_dmabuf;
    stats.n_memories = n_mem;

    GCharPtr caps_cstr(gst_caps_to_string(caps));
    stats.caps_str = caps_cstr ? caps_cstr.get() : "(null)";

    GstStructure* st = gst_caps_get_structure(caps, 0);
    if (st) {
        const gchar* drm_fmt = gst_structure_get_string(st, "drm-format");
        if (drm_fmt) {
            stats.drm_format_str = drm_fmt;
        }
    }

    GstVideoInfoDmaDrm drm_info;
    gst_video_info_dma_drm_init(&drm_info);
    if (gst_video_info_dma_drm_from_caps(&drm_info, caps)) {
        stats.drm_fourcc = drm_info.drm_fourcc;
        stats.drm_modifier = drm_info.drm_modifier;
        stats.width = GST_VIDEO_INFO_WIDTH(&drm_info.vinfo);
        stats.height = GST_VIDEO_INFO_HEIGHT(&drm_info.vinfo);
        stats.n_planes = GST_VIDEO_INFO_N_PLANES(&drm_info.vinfo);
    } else {
        GstVideoInfo vinfo;
        if (gst_video_info_from_caps(&vinfo, caps)) {
            stats.width = GST_VIDEO_INFO_WIDTH(&vinfo);
            stats.height = GST_VIDEO_INFO_HEIGHT(&vinfo);
            stats.n_planes = GST_VIDEO_INFO_N_PLANES(&vinfo);
            for (guint p = 0; p < stats.n_planes; ++p) {
                stats.strides.push_back(static_cast<gsize>(GST_VIDEO_INFO_PLANE_STRIDE(&vinfo, p)));
                stats.offsets.push_back(GST_VIDEO_INFO_PLANE_OFFSET(&vinfo, p));
            }
        }
    }

    // Prefer GstVideoMeta for exact runtime stride/offset/plane metadata (never maps pixels).
    GstVideoMeta* vmeta = gst_buffer_get_video_meta(buffer);
    if (vmeta) {
        stats.width = static_cast<gint>(vmeta->width);
        stats.height = static_cast<gint>(vmeta->height);
        stats.n_planes = vmeta->n_planes;
        stats.strides.clear();
        stats.offsets.clear();
        for (guint p = 0; p < vmeta->n_planes; ++p) {
            stats.strides.push_back(static_cast<gsize>(vmeta->stride[p]));
            stats.offsets.push_back(vmeta->offset[p]);
        }
    }

    stats.allocators.clear();
    stats.fds.clear();
    for (guint i = 0; i < n_mem; ++i) {
        GstMemory* mem = gst_buffer_peek_memory(buffer, i);
        if (mem && mem->allocator) {
            const gchar* name = gst_object_get_name(GST_OBJECT(mem->allocator));
            stats.allocators.emplace_back(name ? name : "(unnamed)");
        } else {
            stats.allocators.emplace_back("(none)");
        }
        if (mem && gst_is_dmabuf_memory(mem)) {
            stats.fds.push_back(gst_dmabuf_memory_get_fd(mem));
        }
    }
}

void record_decoder_from_element(GstElement* elem, ProbeStats& stats) {
    if (!elem || !stats.selected_decoder_name.empty()) {
        return;
    }
    GstElementFactory* factory = gst_element_get_factory(elem);
    if (!factory) {
        return;
    }
    const gchar* klass = gst_element_factory_get_metadata(factory, GST_ELEMENT_METADATA_KLASS);
    if (klass && std::strstr(klass, "Decoder") != nullptr && std::strstr(klass, "Video") != nullptr) {
        stats.selected_decoder_name = gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory));
        stats.selected_decoder_klass = klass;
        stats.selected_decoder_rank = gst_plugin_feature_get_rank(GST_PLUGIN_FEATURE(factory));
    }
}

void on_element_added(GstBin* /*bin*/, GstElement* elem, gpointer user_data) {
    auto* stats = static_cast<ProbeStats*>(user_data);
    record_decoder_from_element(elem, *stats);
}

GstPadProbeReturn on_sink_query_probe(GstPad* /*pad*/, GstPadProbeInfo* info, gpointer /*user_data*/) {
    if ((GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM) == 0) {
        return GST_PAD_PROBE_OK;
    }
    GstQuery* query = GST_PAD_PROBE_INFO_QUERY(info);
    if (query && GST_QUERY_TYPE(query) == GST_QUERY_ALLOCATION) {
        // VA-API elements require VideoMeta support before negotiating DMABuf caps.
        gst_query_add_allocation_meta(query, GST_VIDEO_META_API_TYPE, nullptr);
    }
    return GST_PAD_PROBE_OK;
}

std::string build_pipeline_desc(const Options& opts) {
    std::string desc = "filesrc location=\"" + opts.input_path + "\" name=src ! ";

    if (opts.decoder == "auto") {
        desc += "decodebin3 name=dec ! ";
    } else if (opts.decoder == "vah264dec") {
        desc += "qtdemux name=demux ! h264parse ! vah264dec name=dec ! ";
    } else if (opts.decoder == "vah265dec") {
        desc += "qtdemux name=demux ! h265parse ! vah265dec name=dec ! ";
    } else if (opts.decoder == "vavp9dec") {
        desc += "matroskademux name=demux ! vp9parse ! vavp9dec name=dec ! ";
    } else if (opts.decoder == "vaav1dec") {
        desc += "qtdemux name=demux ! av1parse ! vaav1dec name=dec ! ";
    } else {
        desc += "parsebin name=demux ! " + opts.decoder + " name=dec ! ";
    }

    if (opts.use_postproc) {
        desc += "vapostproc name=vpp ! ";
    }

    if (opts.force_dmabuf || !opts.postproc_format.empty() || !opts.drm_format.empty()) {
        desc += "capsfilter name=cf caps=\"";
        if (opts.force_dmabuf) {
            desc += "video/x-raw(memory:DMABuf),format=DMA_DRM";
            if (!opts.drm_format.empty()) {
                desc += ",drm-format=" + opts.drm_format;
            }
        } else {
            desc += "video/x-raw,format=" + opts.postproc_format;
        }
        desc += "\" ! ";
    }

    desc += "appsink name=sink sync=false max-buffers=4 drop=false";
    return desc;
}

void print_report(const Options& opts, const ProbeStats& stats) {
    const double fps = stats.elapsed_sec > 0.0
        ? static_cast<double>(stats.frames) / stats.elapsed_sec
        : 0.0;
    const double total_cpu = stats.user_cpu_sec + stats.sys_cpu_sec;
    const double cpu_pct = stats.elapsed_sec > 0.0
        ? (total_cpu / stats.elapsed_sec) * 100.0
        : 0.0;

    std::cout << "=== GStreamer Decode Probe Report ===\n"
              << "Input:            " << opts.input_path << "\n"
              << "Decoder:          " << (stats.selected_decoder_name.empty() ? "(unknown)" : stats.selected_decoder_name) << "\n"
              << "Decoder klass:    " << stats.selected_decoder_klass << "\n"
              << "Decoder rank:     " << stats.selected_decoder_rank << "\n"
              << "Negotiated caps:  " << stats.caps_str << "\n"
              << "Resolution:       " << stats.width << "x" << stats.height << "\n"
              << "DMA-BUF memory:   " << (stats.is_dmabuf ? "YES" : "NO")
              << " (" << stats.dmabuf_frames << "/" << stats.frames << " frames)\n"
              << "DRM format str:   " << (stats.drm_format_str.empty() ? "(none)" : stats.drm_format_str) << "\n"
              << "DRM FourCC:       " << (stats.drm_fourcc ? fourcc_to_string(stats.drm_fourcc) : "(none)")
              << " (0x" << std::hex << std::setw(8) << std::setfill('0') << stats.drm_fourcc << std::dec << ")\n"
              << "DRM Modifier:     0x" << std::hex << std::setw(16) << std::setfill('0') << stats.drm_modifier << std::dec << "\n"
              << "Memory blocks:    " << stats.n_memories << "\n"
              << "Allocators:       ";
    for (std::size_t i = 0; i < stats.allocators.size(); ++i) {
        if (i > 0) std::cout << ", ";
        std::cout << stats.allocators[i];
    }
    std::cout << "\n"
              << "DMA-BUF FDs:      " << stats.fds.size();
    if (!stats.fds.empty()) {
        std::cout << " [";
        for (std::size_t i = 0; i < stats.fds.size(); ++i) {
            if (i > 0) std::cout << ", ";
            std::cout << stats.fds[i];
        }
        std::cout << "]";
    }
    std::cout << "\n"
              << "Planes:           " << stats.n_planes << "\n";
    for (guint p = 0; p < stats.n_planes; ++p) {
        const gsize stride = p < stats.strides.size() ? stats.strides[p] : 0;
        const gsize offset = p < stats.offsets.size() ? stats.offsets[p] : 0;
        std::cout << "  Plane " << p << ":        stride=" << stride << " bytes, offset=" << offset << " bytes\n";
    }
    std::cout << "CPU mapped:       NO (0 mappings)\n"
              << std::fixed << std::setprecision(3)
              << "Frames decoded:   " << stats.frames << "\n"
              << "Elapsed time:     " << stats.elapsed_sec << " s\n"
              << "Throughput:       " << fps << " fps\n"
              << "CPU time (u+s):   " << stats.user_cpu_sec << " + " << stats.sys_cpu_sec
              << " = " << total_cpu << " s (" << std::setprecision(1) << cpu_pct << "% single-core)\n"
              << "Peak RSS:         " << stats.peak_rss_kb << " KiB\n";
}

}  // namespace

int main(int argc, char** argv) {
    Options opts;
    bool show_help = false;
    if (!parse_args(argc, argv, opts, show_help)) {
        print_usage(argv[0]);
        return 2;
    }
    if (show_help) {
        print_usage(argv[0]);
        return 0;
    }

    gst_init(&argc, &argv);

    const std::string desc = build_pipeline_desc(opts);
    GError* err = nullptr;
    GstElementPtr pipeline(gst_parse_launch(desc.c_str(), &err));
    if (!pipeline || err) {
        std::cerr << "Failed to create pipeline: " << (err ? err->message : "unknown error") << "\n"
                  << "Pipeline: " << desc << "\n";
        if (err) {
            g_error_free(err);
        }
        return 1;
    }

    ProbeStats stats;
    GstElementPtr dec(gst_bin_get_by_name(GST_BIN(pipeline.get()), "dec"));
    if (dec) {
        if (GST_IS_BIN(dec.get())) {
            g_signal_connect(dec.get(), "deep-element-added", G_CALLBACK(on_element_added), &stats);
        } else {
            record_decoder_from_element(dec.get(), stats);
        }
    }

    GstElementPtr sink(gst_bin_get_by_name(GST_BIN(pipeline.get()), "sink"));
    if (!sink) {
        std::cerr << "Error: appsink element not found.\n";
        return 1;
    }

    // Intercept GST_QUERY_ALLOCATION on appsink to advertise VideoMeta support.
    if (GstPad* sink_pad = gst_element_get_static_pad(sink.get(), "sink")) {
        gst_pad_add_probe(
            sink_pad,
            GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM,
            on_sink_query_probe,
            nullptr,
            nullptr);
        gst_object_unref(sink_pad);
    }

    rusage ru_start{};
    getrusage(RUSAGE_SELF, &ru_start);
    const auto t_start = std::chrono::steady_clock::now();

    const GstStateChangeReturn ret = gst_element_set_state(pipeline.get(), GST_STATE_PLAYING);
    if (ret == GST_STATE_CHANGE_FAILURE) {
        std::cerr << "Error: unable to transition pipeline to PLAYING.\n";
        gst_element_set_state(pipeline.get(), GST_STATE_NULL);
        return 1;
    }

    GstBusPtr bus(gst_element_get_bus(pipeline.get()));
    bool done = false;
    int exit_code = 0;

    while (!done) {
        GstSamplePtr sample(gst_app_sink_try_pull_sample(GST_APP_SINK(sink.get()), 20 * GST_MSECOND));
        if (sample) {
            inspect_sample_metadata(sample.get(), stats);
            ++stats.frames;
            if (opts.max_frames && stats.frames >= *opts.max_frames) {
                done = true;
            }
            continue;
        }

        while (true) {
            GstMessagePtr msg(gst_bus_pop_filtered(
                bus.get(),
                static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS)));
            if (!msg) {
                break;
            }
            if (GST_MESSAGE_TYPE(msg.get()) == GST_MESSAGE_EOS) {
                done = true;
                break;
            }
            if (GST_MESSAGE_TYPE(msg.get()) == GST_MESSAGE_ERROR) {
                GError* msg_err = nullptr;
                gchar* dbg = nullptr;
                gst_message_parse_error(msg.get(), &msg_err, &dbg);
                std::cerr << "GStreamer ERROR: " << (msg_err ? msg_err->message : "unknown") << "\n";
                if (dbg) {
                    std::cerr << "Debug info: " << dbg << "\n";
                    g_free(dbg);
                }
                if (msg_err) {
                    g_error_free(msg_err);
                }
                exit_code = 1;
                done = true;
                break;
            }
        }
    }

    const auto t_end = std::chrono::steady_clock::now();
    rusage ru_end{};
    getrusage(RUSAGE_SELF, &ru_end);

    gst_element_set_state(pipeline.get(), GST_STATE_NULL);

    stats.elapsed_sec = std::chrono::duration<double>(t_end - t_start).count();
    stats.user_cpu_sec = timeval_to_sec(ru_end.ru_utime) - timeval_to_sec(ru_start.ru_utime);
    stats.sys_cpu_sec = timeval_to_sec(ru_end.ru_stime) - timeval_to_sec(ru_start.ru_stime);
    stats.peak_rss_kb = ru_end.ru_maxrss;

    print_report(opts, stats);

    if (exit_code == 0 && stats.frames == 0) {
        std::cerr << "Error: decoded 0 frames.\n";
        return 1;
    }
    if (exit_code == 0 && opts.require_dmabuf && !stats.is_dmabuf) {
        std::cerr << "Error: --require-dmabuf specified, but output buffers are not DMA-BUF.\n";
        return 1;
    }
    return exit_code;
}
