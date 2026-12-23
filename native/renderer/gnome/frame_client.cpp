#include "frame_client.h"
#include "ipc_protocol.hpp"

#include <gio/gio.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern "C" {
gboolean gwe_dmabuf_content_update_dmabuf (GweDmaBufContent  *self,
                                           uint32_t           width,
                                           uint32_t           height,
                                           uint32_t           drm_fourcc,
                                           uint64_t           modifier,
                                           int                fd,
                                           uint32_t           stride,
                                           uint32_t           offset,
                                           GError           **error);
void gwe_dmabuf_content_clear (GweDmaBufContent *self);
}

enum {
    SIGNAL_FRAME_RECEIVED = 0,
    SIGNAL_EOS,
    SIGNAL_ERROR,
    SIGNAL_DISCONNECTED,
    LAST_SIGNAL
};

static guint g_signals[LAST_SIGNAL] = { 0 };

struct FrameClientState {
    GweDmaBufContent *content = nullptr;  // owned ref (nullable)
    gwe::UniqueFd sock_fd;
    std::mutex send_mu;
    std::thread reader_thread;
    std::atomic<bool> stop_reader{false};
    std::atomic<bool> connected{false};
    std::atomic<bool> accepting_frames{false};
    std::atomic<uint64_t> local_generation{0};
};

struct _GweFrameClient {
    GObject parent_instance;
    FrameClientState *state;
};

G_DEFINE_TYPE (GweFrameClient, gwe_frame_client, G_TYPE_OBJECT)

namespace {

struct PendingFrameDispatch {
    GweFrameClient *client = nullptr;  // owned ref
    uint64_t generation = 0;
    gwe::ipc::FrameReadyPayload payload{};
    gwe::UniqueFd fd;
};

struct PendingStringDispatch {
    GweFrameClient *client = nullptr;  // owned ref
    std::string text;
};

struct PendingSimpleDispatch {
    GweFrameClient *client = nullptr;  // owned ref
    guint signal_id = 0;
};

void send_frame_release(FrameClientState *st, uint64_t frame_id) {
    if (!st || !st->connected.load()) return;
    gwe::ipc::FrameReleasePayload rel{ frame_id };
    std::lock_guard lock(st->send_mu);
    if (!st->sock_fd) return;
    std::string err;
    gwe::ipc::send_message(
        st->sock_fd.get(), gwe::ipc::MsgType::FrameRelease, &rel, sizeof(rel), nullptr, 0, err);
}

gboolean dispatch_frame_on_main(gpointer user_data) {
    std::unique_ptr<PendingFrameDispatch> d(static_cast<PendingFrameDispatch *>(user_data));
    GweFrameClient *self = d->client;
    FrameClientState *st = self ? self->state : nullptr;

    if (st && st->accepting_frames.load() && st->local_generation.load() == d->generation) {
        if (st->content != nullptr && d->fd) {
            GError *err = nullptr;
            if (!gwe_dmabuf_content_update_dmabuf(
                    st->content,
                    d->payload.width,
                    d->payload.height,
                    d->payload.drm_fourcc,
                    d->payload.drm_modifier,
                    d->fd.get(),
                    d->payload.strides[0],
                    d->payload.offsets[0],
                    &err)) {
                if (err) {
                    g_warning("GweFrameClient: update_dmabuf failed: %s", err->message);
                    g_signal_emit(self, g_signals[SIGNAL_ERROR], 0, err->message);
                    g_error_free(err);
                }
            }
        }
        g_signal_emit(self, g_signals[SIGNAL_FRAME_RECEIVED], 0, static_cast<guint64>(d->payload.frame_id));
    }

    // Always release the frame slot back to the daemon and close the FD deterministically.
    if (st) {
        send_frame_release(st, d->payload.frame_id);
    }
    d->fd.reset();
    if (self) {
        g_object_unref(self);
    }
    return G_SOURCE_REMOVE;
}

gboolean dispatch_error_on_main(gpointer user_data) {
    std::unique_ptr<PendingStringDispatch> d(static_cast<PendingStringDispatch *>(user_data));
    if (d->client) {
        g_signal_emit(d->client, g_signals[SIGNAL_ERROR], 0, d->text.c_str());
        g_object_unref(d->client);
    }
    return G_SOURCE_REMOVE;
}

gboolean dispatch_simple_on_main(gpointer user_data) {
    std::unique_ptr<PendingSimpleDispatch> d(static_cast<PendingSimpleDispatch *>(user_data));
    if (d->client) {
        g_signal_emit(d->client, g_signals[d->signal_id], 0);
        g_object_unref(d->client);
    }
    return G_SOURCE_REMOVE;
}

void reader_loop(GweFrameClient *self) {
    FrameClientState *st = self->state;
    while (!st->stop_reader.load()) {
        const int fd = st->sock_fd.get();
        if (fd < 0) break;

        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        const int prc = ::poll(&pfd, 1, 50);
        if (prc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (prc == 0) continue;

        gwe::ipc::MsgHeader hdr;
        std::vector<uint8_t> payload;
        std::vector<gwe::UniqueFd> rx_fds;
        bool eof = false;
        std::string err;
        if (!gwe::ipc::recv_message(fd, hdr, payload, rx_fds, eof, err)) {
            if (!st->stop_reader.load()) {
                st->connected.store(false);
                auto *ev = new PendingSimpleDispatch{
                    GWE_FRAME_CLIENT(g_object_ref(self)),
                    SIGNAL_DISCONNECTED,
                };
                g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, dispatch_simple_on_main, ev, nullptr);
            }
            break;
        }

        const auto type = static_cast<gwe::ipc::MsgType>(hdr.type);
        if (type == gwe::ipc::MsgType::FrameReady &&
            payload.size() == sizeof(gwe::ipc::FrameReadyPayload) &&
            !rx_fds.empty()) {
            gwe::ipc::FrameReadyPayload fp{};
            std::memcpy(&fp, payload.data(), sizeof(fp));

            if (!st->accepting_frames.load()) {
                send_frame_release(st, fp.frame_id);
                continue;
            }

            auto *disp = new PendingFrameDispatch();
            disp->client = GWE_FRAME_CLIENT(g_object_ref(self));
            disp->generation = st->local_generation.load();
            disp->payload = fp;
            disp->fd = std::move(rx_fds[0]);
            g_idle_add_full(G_PRIORITY_HIGH_IDLE, dispatch_frame_on_main, disp, nullptr);
        } else if (type == gwe::ipc::MsgType::Eos) {
            auto *ev = new PendingSimpleDispatch{
                GWE_FRAME_CLIENT(g_object_ref(self)),
                SIGNAL_EOS,
            };
            g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, dispatch_simple_on_main, ev, nullptr);
        } else if (type == gwe::ipc::MsgType::Error) {
            auto *ev = new PendingStringDispatch{
                GWE_FRAME_CLIENT(g_object_ref(self)),
                std::string(payload.begin(), payload.end()),
            };
            g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, dispatch_error_on_main, ev, nullptr);
        }
    }
    g_object_unref(self);
}

}  // namespace

static void gwe_frame_client_finalize(GObject *object) {
    GweFrameClient *self = GWE_FRAME_CLIENT(object);
    gwe_frame_client_disconnect(self);
    if (self->state) {
        if (self->state->content) {
            g_object_unref(self->state->content);
            self->state->content = nullptr;
        }
        delete self->state;
        self->state = nullptr;
    }
    G_OBJECT_CLASS(gwe_frame_client_parent_class)->finalize(object);
}

static void gwe_frame_client_class_init(GweFrameClientClass *klass) {
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->finalize = gwe_frame_client_finalize;

    g_signals[SIGNAL_FRAME_RECEIVED] = g_signal_new(
        "frame-received",
        G_TYPE_FROM_CLASS(klass),
        G_SIGNAL_RUN_LAST,
        0,
        nullptr,
        nullptr,
        nullptr,
        G_TYPE_NONE,
        1,
        G_TYPE_UINT64);

    g_signals[SIGNAL_EOS] = g_signal_new(
        "eos",
        G_TYPE_FROM_CLASS(klass),
        G_SIGNAL_RUN_LAST,
        0,
        nullptr,
        nullptr,
        nullptr,
        G_TYPE_NONE,
        0);

    g_signals[SIGNAL_ERROR] = g_signal_new(
        "error",
        G_TYPE_FROM_CLASS(klass),
        G_SIGNAL_RUN_LAST,
        0,
        nullptr,
        nullptr,
        nullptr,
        G_TYPE_NONE,
        1,
        G_TYPE_STRING);

    g_signals[SIGNAL_DISCONNECTED] = g_signal_new(
        "disconnected",
        G_TYPE_FROM_CLASS(klass),
        G_SIGNAL_RUN_LAST,
        0,
        nullptr,
        nullptr,
        nullptr,
        G_TYPE_NONE,
        0);
}

static void gwe_frame_client_init(GweFrameClient *self) {
    self->state = new FrameClientState();
}

GweFrameClient *gwe_frame_client_new(GweDmaBufContent *content) {
    GweFrameClient *self = GWE_FRAME_CLIENT(g_object_new(GWE_TYPE_FRAME_CLIENT, nullptr));
    if (content) {
        self->state->content = static_cast<GweDmaBufContent *>(g_object_ref(content));
    }
    return self;
}

gboolean gwe_frame_client_connect_socket(GweFrameClient  *self,
                                         const gchar     *socket_path,
                                         GError         **error) {
    g_return_val_if_fail(GWE_IS_FRAME_CLIENT(self), FALSE);
    g_return_val_if_fail(socket_path != nullptr && socket_path[0] != '\0', FALSE);

    gwe_frame_client_disconnect(self);

    const std::size_t path_len = std::strlen(socket_path);
    if (path_len >= sizeof(sockaddr_un::sun_path)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "socket path too long");
        return FALSE;
    }

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "socket() failed: %s", std::strerror(errno));
        return FALSE;
    }

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, socket_path, sizeof(addr.sun_path) - 1);

    if (::connect(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0) {
        const int saved_errno = errno;
        ::close(fd);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_CONNECTION_REFUSED,
                    "connect(%s) failed: %s", socket_path, std::strerror(saved_errno));
        return FALSE;
    }

    FrameClientState *st = self->state;
    st->sock_fd.reset(fd);
    st->stop_reader.store(false);
    st->connected.store(true);
    st->reader_thread = std::thread(reader_loop, GWE_FRAME_CLIENT(g_object_ref(self)));
    return TRUE;
}

gboolean gwe_frame_client_set_video(GweFrameClient  *self,
                                    const gchar     *video_path,
                                    GError         **error) {
    g_return_val_if_fail(GWE_IS_FRAME_CLIENT(self), FALSE);
    g_return_val_if_fail(video_path != nullptr, FALSE);
    FrameClientState *st = self->state;
    std::lock_guard lock(st->send_mu);
    if (!st->sock_fd) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED, "not connected to daemon");
        return FALSE;
    }
    std::string err;
    if (!gwe::ipc::send_string(st->sock_fd.get(), gwe::ipc::MsgType::SetVideo, video_path, err)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", err.c_str());
        return FALSE;
    }
    return TRUE;
}

gboolean gwe_frame_client_start(GweFrameClient *self, GError **error) {
    g_return_val_if_fail(GWE_IS_FRAME_CLIENT(self), FALSE);
    FrameClientState *st = self->state;
    st->local_generation.fetch_add(1);
    st->accepting_frames.store(true);
    std::lock_guard lock(st->send_mu);
    if (!st->sock_fd) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED, "not connected to daemon");
        return FALSE;
    }
    std::string err;
    if (!gwe::ipc::send_empty(st->sock_fd.get(), gwe::ipc::MsgType::Start, err)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", err.c_str());
        return FALSE;
    }
    return TRUE;
}

gboolean gwe_frame_client_stop(GweFrameClient *self, GError **error) {
    g_return_val_if_fail(GWE_IS_FRAME_CLIENT(self), FALSE);
    FrameClientState *st = self->state;
    st->accepting_frames.store(false);
    st->local_generation.fetch_add(1);
    if (st->content) {
        gwe_dmabuf_content_clear(st->content);
    }
    std::lock_guard lock(st->send_mu);
    if (!st->sock_fd) {
        return TRUE;
    }
    std::string err;
    if (!gwe::ipc::send_empty(st->sock_fd.get(), gwe::ipc::MsgType::Stop, err)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", err.c_str());
        return FALSE;
    }
    return TRUE;
}

gboolean gwe_frame_client_shutdown_daemon(GweFrameClient *self, GError **error) {
    g_return_val_if_fail(GWE_IS_FRAME_CLIENT(self), FALSE);
    FrameClientState *st = self->state;
    st->accepting_frames.store(false);
    st->local_generation.fetch_add(1);
    if (st->content) {
        gwe_dmabuf_content_clear(st->content);
    }
    std::lock_guard lock(st->send_mu);
    if (!st->sock_fd) {
        return TRUE;
    }
    std::string err;
    if (!gwe::ipc::send_empty(st->sock_fd.get(), gwe::ipc::MsgType::Shutdown, err)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", err.c_str());
        return FALSE;
    }
    return TRUE;
}

void gwe_frame_client_disconnect(GweFrameClient *self) {
    g_return_if_fail(GWE_IS_FRAME_CLIENT(self));
    FrameClientState *st = self->state;
    if (!st) return;

    st->accepting_frames.store(false);
    st->local_generation.fetch_add(1);
    st->stop_reader.store(true);
    st->connected.store(false);

    {
        std::lock_guard lock(st->send_mu);
        if (st->sock_fd) {
            ::shutdown(st->sock_fd.get(), SHUT_RDWR);
        }
    }
    if (st->reader_thread.joinable()) {
        st->reader_thread.join();
    }
    {
        std::lock_guard lock(st->send_mu);
        st->sock_fd.reset();
    }
}

gboolean gwe_frame_client_is_connected(GweFrameClient *self) {
    g_return_val_if_fail(GWE_IS_FRAME_CLIENT(self), FALSE);
    return self->state && self->state->connected.load();
}
