#pragma once

#include "dmabuf_frame.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gwe::ipc {

constexpr uint32_t kProtocolMagic = 0x31455747u;  // "GWE1" little-endian
constexpr uint16_t kProtocolVersion = 1u;
constexpr uint32_t kMaxPayloadBytes = 64u * 1024u;
constexpr std::size_t kMaxFdsPerMessage = 4u;

enum class MsgType : uint16_t {
    Start        = 1,
    Stop         = 2,
    SetVideo     = 3,
    SetPlaylist  = 4,
    GetState     = 5,
    FrameReady   = 6,
    FrameRelease = 7,
    Eos          = 8,
    Error        = 9,
    StateReply   = 10,
    Ack          = 11,
};

struct MsgHeader {
    uint32_t magic = kProtocolMagic;
    uint16_t version = kProtocolVersion;
    uint16_t type = 0;
    uint32_t payload_len = 0;
    uint32_t flags = 0;
};
static_assert(sizeof(MsgHeader) == 16, "MsgHeader must be 16 bytes");

struct FrameReadyPayload {
    uint64_t frame_id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t drm_fourcc = 0;
    uint32_t n_planes = 0;
    uint64_t drm_modifier = 0;
    uint32_t strides[kMaxDmaBufPlanes]{};
    uint32_t offsets[kMaxDmaBufPlanes]{};
};

struct FrameReleasePayload {
    uint64_t frame_id = 0;
};

enum class PlaybackState : uint32_t {
    Stopped = 0,
    Playing = 1,
    Error   = 2,
};

struct StateReplyPayload {
    uint32_t state = 0;
    uint32_t reserved = 0;
    uint64_t frames_sent = 0;
};

// SET_PLAYLIST payload:
//   PlaylistConfigPayload
//   repeated `count` times: uint16_t path_len, then path_len bytes (UTF-8 path, not null-terminated)
struct PlaylistConfigPayload {
    uint32_t interval_seconds = 0;
    uint8_t shuffle = 0;        // 0/1
    uint8_t loop_playlist = 1;  // 0/1
    uint16_t reserved = 0;
    uint32_t count = 0;
};

struct PlaylistMessage {
    PlaylistConfigPayload config{};
    std::vector<std::string> videos;
};

bool decode_playlist_message(const uint8_t* payload,
                             std::size_t payload_len,
                             PlaylistMessage& out,
                             std::string& error);

bool is_valid_msg_type(uint16_t raw_type) noexcept;
bool validate_header(const MsgHeader& hdr, std::string& error);

// Sends a framed message and optional DMA-BUF FDs via SCM_RIGHTS over a Unix SOCK_STREAM.
bool send_message(int sock_fd,
                  MsgType type,
                  const void* payload,
                  uint32_t payload_len,
                  const int* fds,
                  std::size_t n_fds,
                  std::string& error);

inline bool send_empty(int sock_fd, MsgType type, std::string& error) {
    return send_message(sock_fd, type, nullptr, 0, nullptr, 0, error);
}

inline bool send_string(int sock_fd, MsgType type, const std::string& text, std::string& error) {
    return send_message(sock_fd, type, text.data(), static_cast<uint32_t>(text.size()), nullptr, 0, error);
}

// Receives one framed message and wraps any received SCM_RIGHTS FDs in UniqueFd.
// Sets eof=true on clean peer disconnect.
bool recv_message(int sock_fd,
                  MsgHeader& hdr,
                  std::vector<uint8_t>& payload,
                  std::vector<UniqueFd>& fds,
                  bool& eof,
                  std::string& error);

}  // namespace gwe::ipc
