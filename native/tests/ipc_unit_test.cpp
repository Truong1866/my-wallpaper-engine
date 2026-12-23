#include "ipc_protocol.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cassert>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

std::size_t count_open_fds() {
    DIR* dir = ::opendir("/proc/self/fd");
    if (!dir) return 0;
    std::size_t count = 0;
    while (dirent* ent = ::readdir(dir)) {
        if (ent->d_name[0] != '.') ++count;
    }
    ::closedir(dir);
    return count;
}

void test_header_validation() {
    std::string err;
    gwe::ipc::MsgHeader hdr;
    hdr.type = static_cast<uint16_t>(gwe::ipc::MsgType::Start);
    assert(gwe::ipc::validate_header(hdr, err));

    gwe::ipc::MsgHeader bad_magic = hdr;
    bad_magic.magic = 0xDEADBEEF;
    assert(!gwe::ipc::validate_header(bad_magic, err));

    gwe::ipc::MsgHeader bad_ver = hdr;
    bad_ver.version = 99;
    assert(!gwe::ipc::validate_header(bad_ver, err));

    gwe::ipc::MsgHeader bad_type = hdr;
    bad_type.type = 999;
    assert(!gwe::ipc::validate_header(bad_type, err));

    gwe::ipc::MsgHeader too_big = hdr;
    too_big.payload_len = gwe::ipc::kMaxPayloadBytes + 1;
    assert(!gwe::ipc::validate_header(too_big, err));
}

void test_scm_rights_roundtrip_and_fd_cleanup() {
    int sp[2] = { -1, -1 };
    assert(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sp) == 0);
    gwe::UniqueFd s0(sp[0]);
    gwe::UniqueFd s1(sp[1]);

    const std::size_t fds_before = count_open_fds();
    {
        gwe::UniqueFd dummy(::open("/dev/null", O_RDONLY | O_CLOEXEC));
        assert(dummy);

        gwe::ipc::FrameReadyPayload tx{};
        tx.frame_id = 42;
        tx.width = 1920;
        tx.height = 1080;
        tx.drm_fourcc = 0x34324258u;  // XB24
        tx.drm_modifier = 0x0100000000000002ull;
        tx.n_planes = 1;
        tx.strides[0] = 7680;
        tx.offsets[0] = 0;

        const int raw_fd = dummy.get();
        std::string err;
        assert(gwe::ipc::send_message(
            s0.get(), gwe::ipc::MsgType::FrameReady, &tx, sizeof(tx), &raw_fd, 1, err));

        gwe::ipc::MsgHeader hdr;
        std::vector<uint8_t> payload;
        std::vector<gwe::UniqueFd> rx_fds;
        bool eof = false;
        assert(gwe::ipc::recv_message(s1.get(), hdr, payload, rx_fds, eof, err));
        assert(!eof);
        assert(hdr.type == static_cast<uint16_t>(gwe::ipc::MsgType::FrameReady));
        assert(payload.size() == sizeof(tx));
        assert(rx_fds.size() == 1);
        assert(rx_fds[0].get() >= 0);

        gwe::ipc::FrameReadyPayload rx{};
        std::memcpy(&rx, payload.data(), sizeof(rx));
        assert(rx.frame_id == 42);
        assert(rx.width == 1920 && rx.height == 1080);
        assert(rx.drm_modifier == 0x0100000000000002ull);
    }
    const std::size_t fds_after = count_open_fds();
    assert(fds_after == fds_before);
}

void test_bad_message_rejection() {
    int sp[2] = { -1, -1 };
    assert(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sp) == 0);
    gwe::UniqueFd s0(sp[0]);
    gwe::UniqueFd s1(sp[1]);

    gwe::ipc::MsgHeader bad{};
    bad.magic = 0x12345678;
    bad.version = 1;
    bad.type = 1;
    assert(::send(s0.get(), &bad, sizeof(bad), 0) == static_cast<ssize_t>(sizeof(bad)));

    gwe::ipc::MsgHeader rx_hdr;
    std::vector<uint8_t> payload;
    std::vector<gwe::UniqueFd> fds;
    bool eof = false;
    std::string err;
    assert(!gwe::ipc::recv_message(s1.get(), rx_hdr, payload, fds, eof, err));
    assert(!eof);
}

void test_unexpected_fd_on_control_message_is_rejected_and_closed() {
    int sp[2] = { -1, -1 };
    assert(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sp) == 0);
    gwe::UniqueFd s0(sp[0]);
    gwe::UniqueFd s1(sp[1]);

    const std::size_t fds_before = count_open_fds();
    {
        gwe::UniqueFd dummy(::open("/dev/null", O_RDONLY | O_CLOEXEC));
        assert(dummy);
        const int raw_fd = dummy.get();
        std::string err;
        assert(gwe::ipc::send_message(s0.get(), gwe::ipc::MsgType::Start, nullptr, 0, &raw_fd, 1, err));

        gwe::ipc::MsgHeader hdr;
        std::vector<uint8_t> payload;
        std::vector<gwe::UniqueFd> rx_fds;
        bool eof = false;
        assert(!gwe::ipc::recv_message(s1.get(), hdr, payload, rx_fds, eof, err));
        assert(rx_fds.empty());
    }
    assert(count_open_fds() == fds_before);
}

}  // namespace

int main() {
    test_header_validation();
    test_scm_rights_roundtrip_and_fd_cleanup();
    test_bad_message_rejection();
    test_unexpected_fd_on_control_message_is_rejected_and_closed();
    std::cout << "ipc_unit_test: all tests passed\n";
    return 0;
}
