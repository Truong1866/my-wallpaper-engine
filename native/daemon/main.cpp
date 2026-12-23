#include "gstreamer_player.hpp"
#include "ipc_protocol.hpp"

#include <gst/gst.h>

#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace {

std::atomic<bool> g_shutdown{false};

void handle_signal(int /*sig*/) {
    g_shutdown.store(true);
}

std::string default_socket_path() {
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg != nullptr && xdg[0] != '\0') {
        return std::string(xdg) + "/gwe-daemon.sock";
    }
    return "/tmp/gwe-daemon-" + std::to_string(::getuid()) + ".sock";
}

bool is_socket_active(const std::string& path) {
    const int probe = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (probe < 0) return false;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    const bool alive = (::connect(probe, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0);
    ::close(probe);
    return alive;
}

int create_listen_socket(const std::string& path, std::string& error) {
    if (path.size() >= sizeof(sockaddr_un::sun_path)) {
        error = "socket path too long";
        return -1;
    }

    struct stat st{};
    if (::lstat(path.c_str(), &st) == 0) {
        if (!S_ISSOCK(st.st_mode)) {
            error = "refusing to unlink non-socket file at " + path;
            return -1;
        }
        if (is_socket_active(path)) {
            error = "another gwe-daemon is already listening on " + path;
            return -1;
        }
        ::unlink(path.c_str());
    }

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
    ::chmod(path.c_str(), 0600);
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
    explicit ClientSession(int client_fd) : client_fd_(client_fd) {}

    void run() {
        player_.set_callbacks({
            .on_frame_ready = [this](const gwe::DmaBufFrame& frame, uint64_t frame_id) {
                {
                    std::lock_guard lock(inflight_mu_);
                    if (inflight_frames_.size() >= kMaxInFlightFrames) {
                        // Drop newest frame when consumer has not released earlier slots.
                        return;
                    }
                    inflight_frames_.insert(frame_id);
                }

                gwe::ipc::FrameReadyPayload pl{};
                pl.frame_id = frame_id;
                pl.session_id = session_id_.load();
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
                if (!gwe::ipc::send_message(
                        client_fd_.get(),
                        gwe::ipc::MsgType::FrameReady,
                        &pl,
                        sizeof(pl),
                        fds,
                        n_fds,
                        err)) {
                    std::lock_guard ilock(inflight_mu_);
                    inflight_frames_.erase(frame_id);
                }
            },
            .on_eos = [this]() {
                std::lock_guard lock(send_mu_);
                std::string err;
                gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Eos, err);
            },
            .on_error = [this](const std::string& msg) {
                std::lock_guard lock(send_mu_);
                std::string err;
                gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error, msg, err);
            },
        });

        while (!g_shutdown.load() && !session_done_) {
            pollfd pfd{};
            pfd.fd = client_fd_.get();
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
        }

        player_.stop();
        ::shutdown(client_fd_.get(), SHUT_RDWR);
    }

private:
    static constexpr std::size_t kMaxInFlightFrames = 3;

    void handle_command(gwe::ipc::MsgType type, const std::vector<uint8_t>& payload) {
        std::string err;
        switch (type) {
            case gwe::ipc::MsgType::SetVideo: {
                current_video_.assign(payload.begin(), payload.end());
                std::lock_guard lock(send_mu_);
                gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Ack, err);
                break;
            }
            case gwe::ipc::MsgType::SetPlaylist: {
                std::lock_guard lock(send_mu_);
                gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Ack, err);
                break;
            }
            case gwe::ipc::MsgType::Start: {
                if (current_video_.empty()) {
                    std::lock_guard lock(send_mu_);
                    gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error, "no video set", err);
                    return;
                }
                session_id_.fetch_add(1);
                {
                    std::lock_guard ilock(inflight_mu_);
                    inflight_frames_.clear();
                }
                if (!player_.start(current_video_, err)) {
                    std::lock_guard lock(send_mu_);
                    gwe::ipc::send_string(client_fd_.get(), gwe::ipc::MsgType::Error, err, err);
                    return;
                }
                std::lock_guard lock(send_mu_);
                gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Ack, err);
                break;
            }
            case gwe::ipc::MsgType::Stop: {
                player_.stop();
                {
                    std::lock_guard ilock(inflight_mu_);
                    inflight_frames_.clear();
                }
                std::lock_guard lock(send_mu_);
                gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Ack, err);
                break;
            }
            case gwe::ipc::MsgType::Shutdown: {
                player_.stop();
                {
                    std::lock_guard ilock(inflight_mu_);
                    inflight_frames_.clear();
                }
                {
                    std::lock_guard lock(send_mu_);
                    gwe::ipc::send_empty(client_fd_.get(), gwe::ipc::MsgType::Ack, err);
                }
                g_shutdown.store(true);
                session_done_ = true;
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
                if (payload.size() == sizeof(gwe::ipc::FrameReleasePayload)) {
                    gwe::ipc::FrameReleasePayload rel{};
                    std::memcpy(&rel, payload.data(), sizeof(rel));
                    std::lock_guard ilock(inflight_mu_);
                    inflight_frames_.erase(rel.frame_id);
                }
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
    std::mutex inflight_mu_;
    std::unordered_set<uint64_t> inflight_frames_;
    std::atomic<uint32_t> session_id_{0};
    bool session_done_ = false;
    std::string current_video_;
    gwe::daemon::GStreamerPlayer player_;
};

}  // namespace

int main(int argc, char** argv) {
    std::string socket_path = default_socket_path();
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
