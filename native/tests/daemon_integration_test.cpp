#include "ipc_protocol.hpp"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <csignal>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

int connect_unix(const std::string& path) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    for (int i = 0; i < 40; ++i) {
        if (::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0) {
            return fd;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    ::close(fd);
    return -1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Usage: " << argv[0] << " <daemon-bin> <video-path>\n";
        return 2;
    }

    const std::string daemon_bin = argv[1];
    const std::string video_path = argv[2];
    const std::string sock_path = "/tmp/gwe-daemon-test-" + std::to_string(::getpid()) + ".sock";

    const pid_t pid = ::fork();
    assert(pid >= 0);
    if (pid == 0) {
        ::execl(daemon_bin.c_str(), daemon_bin.c_str(), "--socket", sock_path.c_str(), nullptr);
        _exit(127);
    }

    std::string err;
    gwe::ipc::MsgHeader hdr;
    std::vector<uint8_t> payload;
    std::vector<gwe::UniqueFd> rx_fds;
    bool eof = false;

    // 1. Test invalid protocol magic -> daemon returns ERROR and survives.
    {
        gwe::UniqueFd s(connect_unix(sock_path));
        assert(s);
        gwe::ipc::MsgHeader bad{};
        bad.magic = 0xBAD0BAD0u;
        bad.version = 1;
        bad.type = 1;
        assert(::send(s.get(), &bad, sizeof(bad), 0) == static_cast<ssize_t>(sizeof(bad)));
        assert(gwe::ipc::recv_message(s.get(), hdr, payload, rx_fds, eof, err));
        assert(hdr.type == static_cast<uint16_t>(gwe::ipc::MsgType::Error));
    }

    // 2. Test SET_VIDEO -> START -> receive real DMA-BUF FD via SCM_RIGHTS -> STOP.
    {
        gwe::UniqueFd s(connect_unix(sock_path));
        assert(s);

        assert(gwe::ipc::send_empty(s.get(), gwe::ipc::MsgType::GetState, err));
        assert(gwe::ipc::recv_message(s.get(), hdr, payload, rx_fds, eof, err));
        assert(hdr.type == static_cast<uint16_t>(gwe::ipc::MsgType::StateReply));
        gwe::ipc::StateReplyPayload st{};
        std::memcpy(&st, payload.data(), sizeof(st));
        assert(st.state == static_cast<uint32_t>(gwe::ipc::PlaybackState::Stopped));

        assert(gwe::ipc::send_string(s.get(), gwe::ipc::MsgType::SetVideo, video_path, err));
        assert(gwe::ipc::recv_message(s.get(), hdr, payload, rx_fds, eof, err));
        assert(hdr.type == static_cast<uint16_t>(gwe::ipc::MsgType::Ack));

        assert(gwe::ipc::send_empty(s.get(), gwe::ipc::MsgType::Start, err));
        assert(gwe::ipc::recv_message(s.get(), hdr, payload, rx_fds, eof, err));
        assert(hdr.type == static_cast<uint16_t>(gwe::ipc::MsgType::Ack));

        // Receive first real DMA-BUF frame over SCM_RIGHTS.
        uint32_t first_session_id = 0;
        bool got_frame = false;
        while (!got_frame) {
            assert(gwe::ipc::recv_message(s.get(), hdr, payload, rx_fds, eof, err));
            if (hdr.type == static_cast<uint16_t>(gwe::ipc::MsgType::FrameReady)) {
                assert(payload.size() == sizeof(gwe::ipc::FrameReadyPayload));
                assert(rx_fds.size() == 1);
                gwe::ipc::FrameReadyPayload fp{};
                std::memcpy(&fp, payload.data(), sizeof(fp));
                assert(fp.width > 0 && fp.height > 0);
                assert(fp.session_id == 1);
                assert(fp.drm_fourcc == 0x34324258u);  // XB24
                assert(fp.drm_modifier == 0x0100000000000002ull);
                first_session_id = fp.session_id;

                struct stat fst{};
                assert(::fstat(rx_fds[0].get(), &fst) == 0);

                gwe::ipc::FrameReleasePayload rel{ fp.frame_id };
                assert(gwe::ipc::send_message(
                    s.get(), gwe::ipc::MsgType::FrameRelease, &rel, sizeof(rel), nullptr, 0, err));
                got_frame = true;
            } else if (hdr.type == static_cast<uint16_t>(gwe::ipc::MsgType::Error)) {
                std::string msg(payload.begin(), payload.end());
                std::cerr << "Daemon error: " << msg << "\n";
                return 1;
            }
        }
        assert(first_session_id == 1);

        assert(gwe::ipc::send_empty(s.get(), gwe::ipc::MsgType::Stop, err));
        while (true) {
            assert(gwe::ipc::recv_message(s.get(), hdr, payload, rx_fds, eof, err));
            if (hdr.type == static_cast<uint16_t>(gwe::ipc::MsgType::Ack)) {
                break;
            }
        }
    }

    // 3. Reconnect after abrupt disconnect, verify daemon is healthy, and test Shutdown command.
    {
        gwe::UniqueFd s(connect_unix(sock_path));
        assert(s);
        assert(gwe::ipc::send_empty(s.get(), gwe::ipc::MsgType::GetState, err));
        assert(gwe::ipc::recv_message(s.get(), hdr, payload, rx_fds, eof, err));
        assert(hdr.type == static_cast<uint16_t>(gwe::ipc::MsgType::StateReply));
        gwe::ipc::StateReplyPayload st{};
        std::memcpy(&st, payload.data(), sizeof(st));
        assert(st.state == static_cast<uint32_t>(gwe::ipc::PlaybackState::Stopped));

        assert(gwe::ipc::send_empty(s.get(), gwe::ipc::MsgType::Shutdown, err));
        assert(gwe::ipc::recv_message(s.get(), hdr, payload, rx_fds, eof, err));
        assert(hdr.type == static_cast<uint16_t>(gwe::ipc::MsgType::Ack));
    }

    // 4. Verify daemon exits cleanly on Shutdown command and unlinks socket.
    int status = 0;
    ::waitpid(pid, &status, 0);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    struct stat sst{};
    assert(::stat(sock_path.c_str(), &sst) != 0);

    std::cout << "daemon_integration_test: all checks passed\n";
    return 0;
}
