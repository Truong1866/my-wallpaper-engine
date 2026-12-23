#include "gstreamer_player.hpp"

#include <gst/allocators/gstdmabuf.h>
#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <gst/video/video-info-dma.h>
#include <gst/video/video.h>

#include <cstring>
#include <memory>
#include <mutex>
#include <string>

namespace gwe::daemon {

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
using GstCapsPtr = std::unique_ptr<GstCaps, GstDeleter<GstCaps, gst_caps_unref>>;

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

const char* select_va_decoder_for_caps(const GstCaps* caps) {
    if (!caps || gst_caps_get_size(caps) == 0) {
        return nullptr;
    }
    const GstStructure* st = gst_caps_get_structure(caps, 0);
    const gchar* media_type = gst_structure_get_name(st);
    if (!media_type) {
        return nullptr;
    }
    if (std::strcmp(media_type, "video/x-h264") == 0) {
        return "vah264dec";
    }
    if (std::strcmp(media_type, "video/x-h265") == 0) {
        return "vah265dec";
    }
    if (std::strcmp(media_type, "video/x-vp9") == 0) {
        return "vavp9dec";
    }
    if (std::strcmp(media_type, "video/x-av1") == 0) {
        return "vaav1dec";
    }
    if (std::strcmp(media_type, "video/x-vp8") == 0) {
        return "vavp8dec";
    }
    return nullptr;
}

struct DynamicLinkContext {
    GstElement* pipeline = nullptr;
    GstElement* postproc = nullptr;
    std::mutex mu;
    bool linked_video = false;
    std::string link_error;
};

void on_parsebin_pad_added(GstElement* /*parsebin*/, GstPad* pad, gpointer user_data) {
    auto* ctx = static_cast<DynamicLinkContext*>(user_data);
    std::lock_guard lock(ctx->mu);
    if (ctx->linked_video) {
        return;
    }

    GstCapsPtr caps(gst_pad_get_current_caps(pad));
    if (!caps) {
        caps.reset(gst_pad_query_caps(pad, nullptr));
    }
    if (!caps || gst_caps_get_size(caps.get()) == 0) {
        return;
    }

    const GstStructure* st = gst_caps_get_structure(caps.get(), 0);
    const gchar* name = gst_structure_get_name(st);
    if (!name || !g_str_has_prefix(name, "video/")) {
        return;  // Ignore audio/subtitle streams.
    }

    const char* decoder_name = select_va_decoder_for_caps(caps.get());
    if (!decoder_name) {
        ctx->link_error = std::string("unsupported video codec: ") + name;
        return;
    }

    GstElement* decoder = gst_element_factory_make(decoder_name, "va_decoder");
    if (!decoder) {
        ctx->link_error = std::string("VA-API decoder unavailable: ") + decoder_name;
        return;
    }

    gst_bin_add(GST_BIN(ctx->pipeline), decoder);
    if (!gst_element_link(decoder, ctx->postproc)) {
        ctx->link_error = std::string("failed to link ") + decoder_name + " to vapostproc";
        gst_bin_remove(GST_BIN(ctx->pipeline), decoder);
        return;
    }
    gst_element_sync_state_with_parent(decoder);

    GstPad* dec_sink = gst_element_get_static_pad(decoder, "sink");
    if (!dec_sink) {
        ctx->link_error = "decoder missing sink pad";
        return;
    }
    const GstPadLinkReturn link_rc = gst_pad_link(pad, dec_sink);
    gst_object_unref(dec_sink);
    if (GST_PAD_LINK_FAILED(link_rc)) {
        ctx->link_error = "failed to link parsebin pad to VA decoder";
        return;
    }

    ctx->linked_video = true;
}

bool sample_to_dmabuf(GstSample* sample, DmaBufFrame& out, std::string& error) {
    GstBuffer* buffer = gst_sample_get_buffer(sample);
    GstCaps* caps = gst_sample_get_caps(sample);
    if (!buffer || !caps) {
        error = "sample missing buffer or caps";
        return false;
    }

    GstVideoInfoDmaDrm drm_info;
    gst_video_info_dma_drm_init(&drm_info);
    if (!gst_video_info_dma_drm_from_caps(&drm_info, caps)) {
        error = "failed to parse DMA-DRM caps (non-DMABuf output)";
        return false;
    }

    GstVideoMeta* vmeta = gst_buffer_get_video_meta(buffer);
    if (!vmeta) {
        error = "buffer missing GstVideoMeta";
        return false;
    }

    const guint n_mem = gst_buffer_n_memory(buffer);
    if (n_mem == 0) {
        error = "buffer has no memory blocks";
        return false;
    }

    out = DmaBufFrame{};
    out.width = vmeta->width;
    out.height = vmeta->height;
    out.drm_fourcc = drm_info.drm_fourcc;
    out.drm_modifier = drm_info.drm_modifier;
    out.has_modifier = true;
    out.n_planes = vmeta->n_planes;

    for (guint p = 0; p < vmeta->n_planes && p < kMaxDmaBufPlanes; ++p) {
        const guint idx = (p < n_mem) ? p : 0;
        GstMemory* mem = gst_buffer_peek_memory(buffer, idx);
        if (!mem || !gst_is_dmabuf_memory(mem)) {
            error = "memory block is not DMA-BUF";
            return false;
        }
        out.planes[p].fd = gst_dmabuf_memory_get_fd(mem);
        out.planes[p].stride = static_cast<uint32_t>(vmeta->stride[p]);
        out.planes[p].offset = static_cast<uint32_t>(vmeta->offset[p]);
    }
    return true;
}

}  // namespace

GStreamerPlayer::~GStreamerPlayer() {
    stop();
}

void GStreamerPlayer::set_callbacks(FrameCallbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

bool GStreamerPlayer::start(const std::string& video_path, std::string& error) {
    stop();
    if (video_path.empty()) {
        error = "video path is empty";
        state_.store(PlayerState::Error);
        return false;
    }
    stop_requested_.store(false);
    frames_sent_.store(0);
    state_.store(PlayerState::Starting);
    worker_ = std::thread(&GStreamerPlayer::run_loop, this, video_path);
    return true;
}

void GStreamerPlayer::stop() noexcept {
    stop_requested_.store(true);
    if (state_.load() == PlayerState::Starting || state_.load() == PlayerState::Playing) {
        state_.store(PlayerState::Stopping);
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    state_.store(PlayerState::Stopped);
}

void GStreamerPlayer::run_loop(std::string video_path) {
    GstElementPtr pipeline(gst_pipeline_new("gwe-playback-pipeline"));
    GstElement* filesrc = gst_element_factory_make("filesrc", "src");
    GstElement* parsebin = gst_element_factory_make("parsebin", "parse");
    GstElement* postproc = gst_element_factory_make("vapostproc", "vpp");
    GstElement* capsfilter = gst_element_factory_make("capsfilter", "cf");
    GstElement* appsink = gst_element_factory_make("appsink", "sink");

    if (!pipeline || !filesrc || !parsebin || !postproc || !capsfilter || !appsink) {
        if (filesrc) gst_object_unref(filesrc);
        if (parsebin) gst_object_unref(parsebin);
        if (postproc) gst_object_unref(postproc);
        if (capsfilter) gst_object_unref(capsfilter);
        if (appsink) gst_object_unref(appsink);
        state_.store(PlayerState::Error);
        if (callbacks_.on_error) callbacks_.on_error("failed to create required GStreamer elements");
        return;
    }

    // Set location directly via property (safe for spaces, quotes, and Unicode paths).
    g_object_set(filesrc, "location", video_path.c_str(), nullptr);

    GstCapsPtr target_caps(gst_caps_from_string(
        "video/x-raw(memory:DMABuf),format=DMA_DRM,drm-format=XB24:0x0100000000000002"));
    g_object_set(capsfilter, "caps", target_caps.get(), nullptr);
    g_object_set(appsink, "sync", FALSE, "max-buffers", 2, "drop", TRUE, nullptr);

    gst_bin_add_many(GST_BIN(pipeline.get()), filesrc, parsebin, postproc, capsfilter, appsink, nullptr);
    if (!gst_element_link(filesrc, parsebin) || !gst_element_link_many(postproc, capsfilter, appsink, nullptr)) {
        state_.store(PlayerState::Error);
        if (callbacks_.on_error) callbacks_.on_error("failed to link GStreamer pipeline");
        return;
    }

    DynamicLinkContext link_ctx;
    link_ctx.pipeline = pipeline.get();
    link_ctx.postproc = postproc;
    g_signal_connect(parsebin, "pad-added", G_CALLBACK(on_parsebin_pad_added), &link_ctx);

    if (GstPad* pad = gst_element_get_static_pad(appsink, "sink")) {
        gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM, on_sink_query_probe, nullptr, nullptr);
        gst_object_unref(pad);
    }

    if (gst_element_set_state(pipeline.get(), GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        gst_element_set_state(pipeline.get(), GST_STATE_NULL);
        state_.store(PlayerState::Error);
        if (callbacks_.on_error) callbacks_.on_error("failed to enter PLAYING state");
        return;
    }

    GstBusPtr bus(gst_element_get_bus(pipeline.get()));
    bool eos_reached = false;
    bool had_error = false;
    uint64_t next_frame_id = 1;

    while (!stop_requested_.load()) {
        {
            std::lock_guard lock(link_ctx.mu);
            if (!link_ctx.link_error.empty()) {
                had_error = true;
                state_.store(PlayerState::Error);
                if (callbacks_.on_error) callbacks_.on_error(link_ctx.link_error);
                break;
            }
        }

        GstSamplePtr sample(gst_app_sink_try_pull_sample(GST_APP_SINK(appsink), 20 * GST_MSECOND));
        if (sample) {
            DmaBufFrame frame;
            std::string err;
            if (sample_to_dmabuf(sample.get(), frame, err)) {
                state_.store(PlayerState::Playing);
                const uint64_t fid = next_frame_id++;
                frames_sent_.fetch_add(1);
                if (callbacks_.on_frame_ready) {
                    callbacks_.on_frame_ready(frame, fid);
                }
            } else {
                had_error = true;
                state_.store(PlayerState::Error);
                if (callbacks_.on_error) callbacks_.on_error(err);
                break;
            }
            continue;
        }

        GstMessagePtr msg(gst_bus_pop_filtered(
            bus.get(), static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS)));
        if (msg) {
            if (GST_MESSAGE_TYPE(msg.get()) == GST_MESSAGE_EOS) {
                eos_reached = true;
                state_.store(PlayerState::Ended);
                break;
            }
            GError* msg_err = nullptr;
            gchar* dbg = nullptr;
            gst_message_parse_error(msg.get(), &msg_err, &dbg);
            const std::string text = msg_err ? msg_err->message : "GStreamer pipeline error";
            if (dbg) g_free(dbg);
            if (msg_err) g_error_free(msg_err);
            had_error = true;
            state_.store(PlayerState::Error);
            if (callbacks_.on_error) callbacks_.on_error(text);
            break;
        }
    }

    gst_element_set_state(pipeline.get(), GST_STATE_NULL);
    if (stop_requested_.load()) {
        state_.store(PlayerState::Stopped);
    } else if (!had_error && eos_reached && callbacks_.on_eos) {
        callbacks_.on_eos();
    }
}

}  // namespace gwe::daemon
