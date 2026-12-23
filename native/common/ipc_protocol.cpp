#include "ipc_protocol.hpp"

#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace gwe::ipc {

bool is_valid_msg_type(uint16_t raw_type) noexcept {
    return raw_type >= static_cast<uint16_t>(MsgType::Start) &&
           raw_type <= static_cast<uint16_t>(MsgType::Ack);
}

bool validate_header(const MsgHeader& hdr, std::string& error) {
    if (hdr.magic != kProtocolMagic) {
        error = "invalid protocol magic";
        return false;
    }
    if (hdr.version != kProtocolVersion) {
        error = "unsupported protocol version: " + std::to_string(hdr.version);
        return false;
    }
    if (!is_valid_msg_type(hdr.type)) {
        error = "unknown message type: " + std::to_string(hdr.type);
        return false;
    }
    if (hdr.payload_len > kMaxPayloadBytes) {
        error = "payload exceeds maximum size: " + std::to_string(hdr.payload_len);
        return false;
    }
    return true;
}

bool send_message(int sock_fd,
                  MsgType type,
                  const void* payload,
                  uint32_t payload_len,
                  const int* fds,
                  std::size_t n_fds,
                  std::string& error) {
    if (sock_fd < 0) {
        error = "invalid socket fd";
        return false;
    }
    if (payload_len > kMaxPayloadBytes) {
        error = "payload too large";
        return false;
    }
    if (n_fds > kMaxFdsPerMessage) {
        error = "too many fds in single message";
        return false;
    }

    MsgHeader hdr;
    hdr.magic = kProtocolMagic;
    hdr.version = kProtocolVersion;
    hdr.type = static_cast<uint16_t>(type);
    hdr.payload_len = payload_len;
    hdr.flags = 0;

    std::vector<uint8_t> frame(sizeof(hdr) + payload_len);
    std::memcpy(frame.data(), &hdr, sizeof(hdr));
    if (payload_len > 0 && payload != nullptr) {
        std::memcpy(frame.data() + sizeof(hdr), payload, payload_len);
    }

    std::size_t offset = 0;
    bool sent_fds = false;
    while (offset < frame.size()) {
        struct iovec iov{};
        iov.iov_base = frame.data() + offset;
        iov.iov_len = frame.size() - offset;

        struct msghdr msg{};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;

        alignas(struct cmsghdr) char cmsg_buf[CMSG_SPACE(sizeof(int) * kMaxFdsPerMessage)]{};
        if (!sent_fds && n_fds > 0 && fds != nullptr) {
            msg.msg_control = cmsg_buf;
            msg.msg_controllen = CMSG_SPACE(sizeof(int) * n_fds);
            struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
            cmsg->cmsg_level = SOL_SOCKET;
            cmsg->cmsg_type = SCM_RIGHTS;
            cmsg->cmsg_len = CMSG_LEN(sizeof(int) * n_fds);
            std::memcpy(CMSG_DATA(cmsg), fds, sizeof(int) * n_fds);
        }

        const ssize_t n = ::sendmsg(sock_fd, &msg, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            error = std::string("sendmsg failed: ") + std::strerror(errno);
            return false;
        }
        if (n == 0) {
            error = "sendmsg returned 0";
            return false;
        }
        sent_fds = true;
        offset += static_cast<std::size_t>(n);
    }
    return true;
}

namespace {

bool recv_exact(int sock_fd,
                uint8_t* dst,
                std::size_t len,
                std::vector<UniqueFd>& out_fds,
                bool& eof,
                std::string& error) {
    eof = false;
    std::size_t offset = 0;
    while (offset < len) {
        struct iovec iov{};
        iov.iov_base = dst + offset;
        iov.iov_len = len - offset;

        alignas(struct cmsghdr) char cmsg_buf[CMSG_SPACE(sizeof(int) * kMaxFdsPerMessage)]{};
        struct msghdr msg{};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = cmsg_buf;
        msg.msg_controllen = sizeof(cmsg_buf);

        const ssize_t n = ::recvmsg(sock_fd, &msg, MSG_CMSG_CLOEXEC);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            error = std::string("recvmsg failed: ") + std::strerror(errno);
            return false;
        }

        // Capture any SCM_RIGHTS FDs immediately into UniqueFd so none can ever leak.
        for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg); cmsg != nullptr; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
            if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS) {
                const std::size_t data_len = cmsg->cmsg_len - CMSG_LEN(0);
                const std::size_t count = data_len / sizeof(int);
                const int* raw_fds = reinterpret_cast<const int*>(CMSG_DATA(cmsg));
                for (std::size_t i = 0; i < count; ++i) {
                    out_fds.emplace_back(raw_fds[i]);
                }
            }
        }

        if (n == 0) {
            if (offset == 0) {
                eof = true;
            } else {
                error = "unexpected EOF mid-message";
            }
            return false;
        }
        offset += static_cast<std::size_t>(n);
    }
    return true;
}

}  // namespace

bool recv_message(int sock_fd,
                  MsgHeader& hdr,
                  std::vector<uint8_t>& payload,
                  std::vector<UniqueFd>& fds,
                  bool& eof,
                  std::string& error) {
    payload.clear();
    fds.clear();
    eof = false;

    if (!recv_exact(sock_fd, reinterpret_cast<uint8_t*>(&hdr), sizeof(hdr), fds, eof, error)) {
        return false;
    }
    if (!validate_header(hdr, error)) {
        return false;
    }
    if (hdr.payload_len > 0) {
        payload.resize(hdr.payload_len);
        if (!recv_exact(sock_fd, payload.data(), hdr.payload_len, fds, eof, error)) {
            return false;
        }
    }
    return true;
}

bool decode_playlist_message(const uint8_t* payload,
                             std::size_t payload_len,
                             PlaylistMessage& out,
                             std::string& error) {
    out = PlaylistMessage{};
    if (payload == nullptr || payload_len < sizeof(PlaylistConfigPayload)) {
        error = "playlist payload too small";
        return false;
    }

    std::memcpy(&out.config, payload, sizeof(PlaylistConfigPayload));
    std::size_t offset = sizeof(PlaylistConfigPayload);
    out.videos.clear();
    out.videos.reserve(out.config.count);

    for (uint32_t i = 0; i < out.config.count; ++i) {
        if (offset + sizeof(uint16_t) > payload_len) {
            error = "playlist payload truncated (path length)";
            return false;
        }
        uint16_t len = 0;
        std::memcpy(&len, payload + offset, sizeof(uint16_t));
        offset += sizeof(uint16_t);
        if (offset + len > payload_len) {
            error = "playlist payload truncated (path bytes)";
            return false;
        }
        out.videos.emplace_back(reinterpret_cast<const char*>(payload + offset),
                                static_cast<std::size_t>(len));
        offset += len;
    }

    if (offset != payload_len) {
        // Allow forward-compatible trailing bytes? No, be strict for now.
        error = "playlist payload has unexpected trailing bytes";
        return false;
    }
    return true;
}

}  // namespace gwe::ipc
