#include "gstreamer_player.hpp"
#include "ipc_protocol.hpp"
#include "playlist_controller.hpp"

#include <gst/gst.h>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstring>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::atomic<bool> g_shutdown{false};

void handle_signal(int /*sig*/) {
    g_shutdown.store(true);
}

int64_t monotonic_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

int create_listen_socket(const std::string& path, std::string& error) {
    if (path.size() >= sizeof(sockaddr_un::sun_path)) {
        error = "socket path too long";
        return -1;
    }
    ::unlink(path.c_str());

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        error = std::string("socket() failed: ") + std::strerror(errno);
        return -1;
    }

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        error = std::string("bind() failed: ") + std::strerror(errno);
        ::close(fd);
        return -1;
    }
    if (::listen(fd, 4) != 0) {
        error = std::string("listen() failed: ") + std::strerror(errno);
        ::close(fd);
        ::unlink(path.c_str());
        return -1;
    }
    return fd;
}

class ClientSession {
public:
    explicit ClientSession(int client_fd)
        : client_fd_(client_fd),
          playlist_(monotonic_ms) {}

    void run() {
        player_.set_callbacks({
            .on_frame_ready = [this](const gwe::DmaBufFrame& frame, uint64_t frame_id) {
                {
                    std::lock_guard lock(state_mu_);
                    consecutive_start_failures_ = 0;
                }
                gwe::ipc::FrameReadyPayload pl{};
                pl.frame_id = frame_id;
                pl.width = frame.width;
                pl.height = frame.height;
                pl.drm_fourcc = frame.drm_fourcc;
                pl.n_planes = frame.n_planes;
                pl.drm_modifier = frame.drm_modifier;
                int fds[gwe::kMaxDmaBufPlanes]{};
                std::size_t n_fds = 0;
                for (uint32_t i = 0; i < frame.n_planes && i < gwe::kMaxDmaBufPlanes; ++i) {
                    pl.strides[i] = frame.planes[i].stride;
                    pl.offsets[i] = frame.planes[i].offset;
                    fds[n_fds++] = frame.planes[i].fd;
                }
                std::lock_guard lock(send_mu_);
                std::string err;
                gwe::ipc::send_message(
                    client_fd_.get(),
                    gwe::ipc::MsgType::FrameReady,
                    &pl,
                    sizeof(pl),
                    fds,
                    n_fds,
                    err);
            },
            .on_eos = [this]() { handle_player_eos(); },
            .on_error = [this](const std::string& msg) { handle_player_error(msg); },
        });

        while (!g_shutdown.load()) {
            pollfd pfd{};
            pfd.fd = client_fd_.get();
            pfd.events = POLLIN;
            const int prc = ::poll(&pfd, 1, 50);
            if (prc < 0) {
                if (errno == EINTR) continue;
                break;
            }

            tick_playlist();
            drain_pending_actions();

            if (prc == 0) continue;

            gwe::ipc::MsgHeader hdr;
            std::vector<uint8_t> payload;
            std::vector<gwe::UniqueFd> rx_fds;
            bool eof = false;
            std::string err;
            if (!gwe::ipc::recv_message(client_fd_.get(), hdr, payload, rx_fds, eof, err)) {
                if (eof) {
                    break;
                }
                std::lock_guard lock(send_mu_);
                std::string send_err;
                gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error, err, send_err);
                break;
            }

            handle_command(static_cast<gwe::ipc::MsgType>(hdr.type), payload);
            drain_pending_actions();
        }

        player_.stop();
    }

private:
    struct PendingAction {
        bool start_video = false;
        std::string video_path;
        bool send_eos = false;
        bool send_error = false;
        std::string error_message;
    };

    void handle_player_eos() {
        std::lock_guard lock(state_mu_);
        if (!playlist_active_) {
            pending_.send_eos = true;
            return;
        }
        const auto action = playlist_.on_eos();
        if (action == gwe::daemon::PlaylistAction::RepeatCurrent ||
            action == gwe::daemon::PlaylistAction::Advance) {
            const std::string* next = playlist_.current_video();
            if (next) {
                pending_.start_video = true;
                pending_.video_path = *next;
                return;
            }
        }
        pending_.send_eos = true;
    }

    void handle_player_error(const std::string& msg) {
        std::lock_guard lock(state_mu_);
        if (!playlist_active_) {
            pending_.send_error = true;
            pending_.error_message = msg;
            return;
        }
        // Report error but keep playlist consistent by advancing.
        {
            std::lock_guard send_lock(send_mu_);
            std::string err;
            gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error, msg, err);
        }
        ++consecutive_start_failures_;
        const std::size_t max_failures = std::max<std::size_t>(1, playlist_.videos().size());
        if (consecutive_start_failures_ > max_failures) {
            playlist_.stop();
            playlist_active_ = false;
            pending_.send_error = true;
            pending_.error_message = "all playlist items failed to play";
            return;
        }
        const auto action = playlist_.on_error();
        if (action == gwe::daemon::PlaylistAction::Advance) {
            const std::string* next = playlist_.current_video();
            if (next) {
                pending_.start_video = true;
                pending_.video_path = *next;
                return;
            }
        }
        playlist_.stop();
        playlist_active_ = false;
        pending_.send_eos = true;  // playlist exhausted after error
    }

    void tick_playlist() {
        std::lock_guard lock(state_mu_);
        if (playlist_active_) {
            playlist_.tick();
        }
    }

    void drain_pending_actions() {
        PendingAction action;
        {
            std::lock_guard lock(state_mu_);
            action = pending_;
            pending_ = PendingAction{};
        }

        if (action.start_video && !action.video_path.empty()) {
            // Stop current worker (safe: called from session thread, not player thread).
            player_.stop();
            std::string err;
            if (!player_.start(action.video_path, err)) {
                // Treat start failure as playback error for the item.
                handle_start_failure(action.video_path, err);
                return;
            }
            std::lock_guard lock(state_mu_);
            if (playlist_active_) {
                playlist_.on_video_started();
            }
        }

        if (action.send_error) {
            std::lock_guard send_lock(send_mu_);
            std::string err;
            gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error, action.error_message, err);
        }
        if (action.send_eos) {
            std::lock_guard send_lock(send_mu_);
            std::string err;
            gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Eos, err);
        }
    }

    void handle_start_failure(const std::string& /*path*/, const std::string& err_msg) {
        {
            std::lock_guard send_lock(send_mu_);
            std::string err;
            gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error, err_msg, err);
        }

        std::optional<std::string> next_video;
        bool send_terminal_error = false;
        bool send_eos = false;
        {
            std::lock_guard lock(state_mu_);
            if (!playlist_active_) {
                send_eos = true;
            } else {
                ++consecutive_start_failures_;
                const std::size_t max_failures = std::max<std::size_t>(1, playlist_.videos().size());
                if (consecutive_start_failures_ > max_failures) {
                    playlist_.stop();
                    playlist_active_ = false;
                    send_terminal_error = true;
                } else {
                    const auto action = playlist_.on_error();
                    if (action == gwe::daemon::PlaylistAction::Advance) {
                        if (const auto* next = playlist_.current_video()) {
                            next_video = *next;
                        } else {
                            playlist_.stop();
                            playlist_active_ = false;
                            send_eos = true;
                        }
                    } else {
                        playlist_.stop();
                        playlist_active_ = false;
                        send_eos = true;
                    }
                }
            }
        }

        if (next_video) {
            std::string err;
            if (!player_.start(*next_video, err)) {
                // Recurse through the same bounded failure path.
                handle_start_failure(*next_video, err);
                return;
            }
            std::lock_guard lock(state_mu_);
            if (playlist_active_) {
                playlist_.on_video_started();
            }
            return;
        }

        if (send_terminal_error) {
            std::lock_guard send_lock(send_mu_);
            std::string err;
            gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error,
                                  "all playlist items failed to play", err);
            return;
        }

        if (send_eos) {
            std::lock_guard send_lock(send_mu_);
            std::string err;
            gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Eos, err);
        }
    }

    void handle_command(gwe::ipc::MsgType type, const std::vector<uint8_t>& payload) {
        std::string err;
        switch (type) {
            case gwe::ipc::MsgType::SetVideo: {
                const std::string video(payload.begin(), payload.end());
                if (video.empty()) {
                    std::lock_guard lock(send_mu_);
                    gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error,
                                          "empty video path", err);
                    return;
                }
                {
                    std::lock_guard lock(state_mu_);
                    gwe::daemon::PlaylistConfig cfg;
                    cfg.interval_seconds = 0;
                    cfg.shuffle = false;
                    cfg.loop_playlist = false;
                    playlist_.set_config(cfg);
                    playlist_.set_videos({video});
                    playlist_active_ = false;  // manual single-video mode
                    manual_video_ = video;
                    consecutive_start_failures_ = 0;
                }
                std::lock_guard lock(send_mu_);
                gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Ack, err);
                break;
            }
            case gwe::ipc::MsgType::SetPlaylist: {
                gwe::ipc::PlaylistMessage msg;
                if (!gwe::ipc::decode_playlist_message(payload.data(), payload.size(), msg, err)) {
                    std::lock_guard lock(send_mu_);
                    gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error, err, err);
                    return;
                }
                {
                    std::lock_guard lock(state_mu_);
                    gwe::daemon::PlaylistConfig cfg;
                    cfg.interval_seconds = msg.config.interval_seconds;
                    cfg.shuffle = msg.config.shuffle != 0;
                    cfg.loop_playlist = msg.config.loop_playlist != 0;
                    playlist_.set_config(cfg);
                    playlist_.set_videos(msg.videos);
                    playlist_active_ = true;
                    manual_video_.clear();
                    consecutive_start_failures_ = 0;
                }
                std::lock_guard lock(send_mu_);
                gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Ack, err);
                break;
            }
            case gwe::ipc::MsgType::Start: {
                std::string video;
                bool use_playlist = false;
                {
                    std::lock_guard lock(state_mu_);
                    if (playlist_active_) {
                        if (!playlist_.start() || !playlist_.current_video()) {
                            std::lock_guard send_lock(send_mu_);
                            gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error,
                                                  "playlist is empty", err);
                            return;
                        }
                        video = *playlist_.current_video();
                        use_playlist = true;
                    } else {
                        if (manual_video_.empty()) {
                            std::lock_guard send_lock(send_mu_);
                            gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error,
                                                  "no video set", err);
                            return;
                        }
                        // Manual mode: single item, play once.
                        gwe::daemon::PlaylistConfig cfg;
                        cfg.interval_seconds = 0;
                        cfg.shuffle = false;
                        cfg.loop_playlist = false;
                        playlist_.set_config(cfg);
                        playlist_.set_videos({manual_video_});
                        playlist_.start();
                        playlist_active_ = false;
                        video = manual_video_;
                    }
                }

                player_.stop();
                {
                    std::lock_guard lock(state_mu_);
                    consecutive_start_failures_ = 0;
                }
                if (!player_.start(video, err)) {
                    std::lock_guard send_lock(send_mu_);
                    gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error, err, err);
                    return;
                }
                {
                    std::lock_guard lock(state_mu_);
                    playlist_.on_video_started();
                    // Keep playlist_active_ as set above (true only for SetPlaylist mode).
                    (void)use_playlist;
                }
                std::lock_guard send_lock(send_mu_);
                gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Ack, err);
                break;
            }
            case gwe::ipc::MsgType::Stop: {
                player_.stop();
                {
                    std::lock_guard lock(state_mu_);
                    playlist_.stop();
                }
                std::lock_guard lock(send_mu_);
                gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Ack, err);
                break;
            }
            case gwe::ipc::MsgType::GetState: {
                gwe::ipc::StateReplyPayload st{};
                st.state = player_.is_playing()
                    ? static_cast<uint32_t>(gwe::ipc::PlaybackState::Playing)
                    : static_cast<uint32_t>(gwe::ipc::PlaybackState::Stopped);
                st.frames_sent = player_.frames_sent();
                std::lock_guard lock(send_mu_);
                gwe::ipc::send_message(
                    client_fd_.get(), gwe::ipc::MsgType::StateReply, &st, sizeof(st), nullptr, 0, err);
                break;
            }
            case gwe::ipc::MsgType::FrameRelease: {
                // Acknowledges consumer finished reading the frame slot.
                break;
            }
            default: {
                std::lock_guard lock(send_mu_);
                gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error, "unexpected command", err);
                break;
            }
        }
    }

    gwe::UniqueFd client_fd_;
    std::mutex send_mu_;
    std::mutex state_mu_;
    std::string manual_video_;
    bool playlist_active_ = false;
    gwe::daemon::PlaylistController playlist_;
    PendingAction pending_{};
    std::size_t consecutive_start_failures_ = 0;
    gwe::daemon::GStreamerPlayer player_;
};

}  // namespace

int main(int argc, char** argv) {
    std::string socket_path = "/tmp/gwe-daemon.sock";
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--socket" && i + 1 < argc) {
            socket_path = argv[++i];
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: " << argv[0] << " [--socket <path>]\n";
            return 0;
        } else {
            std::cerr << "Unknown argument: " << arg << "\n";
            return 2;
        }
    }

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);
    std::signal(SIGPIPE, SIG_IGN);
    gst_init(&argc, &argv);

    std::string err;
    gwe::UniqueFd listen_fd(create_listen_socket(socket_path, err));
    if (!listen_fd) {
        std::cerr << "gwe-daemon error: " << err << "\n";
        return 1;
    }

    std::cout << "gwe-daemon listening on " << socket_path << std::endl;

    while (!g_shutdown.load()) {
        pollfd pfd{};
        pfd.fd = listen_fd.get();
        pfd.events = POLLIN;
        const int prc = ::poll(&pfd, 1, 100);
        if (prc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (prc == 0) continue;

        const int client = ::accept4(listen_fd.get(), nullptr, nullptr, SOCK_CLOEXEC);
        if (client < 0) {
            if (errno == EINTR) continue;
            break;
        }

        ClientSession session(client);
        session.run();
    }

    listen_fd.reset();
    ::unlink(socket_path.c_str());
    return 0;
}
