#include "gstreamer_player.hpp"

#include <gst/allocators/gstdmabuf.h>
#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <gst/video/video-info-dma.h>
#include <gst/video/video.h>

#include <algorithm>
#include <chrono>
#include <memory>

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

std::string build_pipeline_for_file(const std::string& path) {
    std::string lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    std::string desc = "filesrc location=\"" + path + "\" ! ";
    if (lower.ends_with(".webm") || lower.ends_with(".mkv")) {
        desc += "matroskademux ! vp9parse ! vavp9dec ! ";
    } else if (lower.ends_with(".hevc") || lower.ends_with(".h265")) {
        desc += "qtdemux ! h265parse ! vah265dec ! ";
    } else {
        desc += "qtdemux ! h264parse ! vah264dec ! ";
    }
    // Single-plane RGBX DMA-BUF (external_only=NO, verified in Phase 2 for CoglTexture2D import).
    desc += "vapostproc ! "
            "capsfilter caps=\"video/x-raw(memory:DMABuf),format=DMA_DRM,drm-format=XB24:0x0100000000000002\" ! "
            "appsink name=sink sync=false max-buffers=2 drop=true";
    return desc;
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
        error = "failed to parse DMA-DRM caps";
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
        return false;
    }
    stop_requested_.store(false);
    frames_sent_.store(0);
    playing_.store(true);
    worker_ = std::thread(&GStreamerPlayer::run_loop, this, video_path);
    return true;
}

void GStreamerPlayer::stop() noexcept {
    stop_requested_.store(true);
    if (worker_.joinable()) {
        worker_.join();
    }
    playing_.store(false);
}

void GStreamerPlayer::run_loop(std::string video_path) {
    const std::string desc = build_pipeline_for_file(video_path);
    GError* gerr = nullptr;
    GstElementPtr pipeline(gst_parse_launch(desc.c_str(), &gerr));
    if (!pipeline || gerr) {
        const std::string msg = gerr ? gerr->message : "failed to create pipeline";
        if (gerr) g_error_free(gerr);
        playing_.store(false);
        if (callbacks_.on_error) callbacks_.on_error(msg);
        return;
    }

    GstElementPtr sink(gst_bin_get_by_name(GST_BIN(pipeline.get()), "sink"));
    if (!sink) {
        playing_.store(false);
        if (callbacks_.on_error) callbacks_.on_error("appsink not found");
        return;
    }
    if (GstPad* pad = gst_element_get_static_pad(sink.get(), "sink")) {
        gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM, on_sink_query_probe, nullptr, nullptr);
        gst_object_unref(pad);
    }

    if (gst_element_set_state(pipeline.get(), GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        gst_element_set_state(pipeline.get(), GST_STATE_NULL);
        playing_.store(false);
        if (callbacks_.on_error) callbacks_.on_error("failed to enter PLAYING state");
        return;
    }

    GstBusPtr bus(gst_element_get_bus(pipeline.get()));
    bool eos_reached = false;
    bool had_error = false;
    uint64_t next_frame_id = 1;

    while (!stop_requested_.load()) {
        GstSamplePtr sample(gst_app_sink_try_pull_sample(GST_APP_SINK(sink.get()), 20 * GST_MSECOND));
        if (sample) {
            DmaBufFrame frame;
            std::string err;
            if (sample_to_dmabuf(sample.get(), frame, err)) {
                const uint64_t fid = next_frame_id++;
                frames_sent_.fetch_add(1);
                if (callbacks_.on_frame_ready) {
                    callbacks_.on_frame_ready(frame, fid);
                }
            } else {
                had_error = true;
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
                break;
            }
            GError* msg_err = nullptr;
            gchar* dbg = nullptr;
            gst_message_parse_error(msg.get(), &msg_err, &dbg);
            const std::string text = msg_err ? msg_err->message : "GStreamer pipeline error";
            if (dbg) g_free(dbg);
            if (msg_err) g_error_free(msg_err);
            had_error = true;
            if (callbacks_.on_error) callbacks_.on_error(text);
            break;
        }
    }

    gst_element_set_state(pipeline.get(), GST_STATE_NULL);
    playing_.store(false);
    if (!stop_requested_.load() && !had_error && eos_reached && callbacks_.on_eos) {
        callbacks_.on_eos();
    }
}

}  // namespace gwe::daemon
