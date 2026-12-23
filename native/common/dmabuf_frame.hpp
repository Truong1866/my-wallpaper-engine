#pragma once

#include <unistd.h>

#include <array>
#include <cstdint>
#include <string>
#include <utility>

namespace gwe {

constexpr std::size_t kMaxDmaBufPlanes = 4;

class UniqueFd {
public:
    UniqueFd() noexcept = default;
    explicit UniqueFd(int fd) noexcept : fd_(fd) {}
    ~UniqueFd() noexcept { reset(); }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if (this != &other) {
            reset(std::exchange(other.fd_, -1));
        }
        return *this;
    }

    int get() const noexcept { return fd_; }
    explicit operator bool() const noexcept { return fd_ >= 0; }

    int release() noexcept { return std::exchange(fd_, -1); }

    void reset(int new_fd = -1) noexcept {
        if (fd_ >= 0) {
            ::close(fd_);
        }
        fd_ = new_fd;
    }

private:
    int fd_ = -1;
};

struct DmaBufPlane {
    int fd = -1;         // Borrowed FD during import (caller retains ownership unless wrapped)
    uint32_t stride = 0;
    uint32_t offset = 0;
};

struct DmaBufFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t drm_fourcc = 0;
    uint64_t drm_modifier = 0;
    bool has_modifier = false;
    uint32_t n_planes = 0;
    std::array<DmaBufPlane, kMaxDmaBufPlanes> planes{};
};

inline std::string fourcc_to_string(uint32_t fourcc) {
    char buf[5] = {
        static_cast<char>(fourcc & 0xFFu),
        static_cast<char>((fourcc >> 8) & 0xFFu),
        static_cast<char>((fourcc >> 16) & 0xFFu),
        static_cast<char>((fourcc >> 24) & 0xFFu),
        '\0',
    };
    return std::string(buf);
}

inline bool validate_dmabuf_frame(const DmaBufFrame& frame, std::string& error) {
    if (frame.width == 0 || frame.height == 0) {
        error = "invalid dimensions (zero width or height)";
        return false;
    }
    if (frame.drm_fourcc == 0) {
        error = "missing DRM FourCC format";
        return false;
    }
    if (frame.n_planes == 0 || frame.n_planes > kMaxDmaBufPlanes) {
        error = "invalid plane count";
        return false;
    }
    for (uint32_t i = 0; i < frame.n_planes; ++i) {
        if (frame.planes[i].fd < 0) {
            error = "plane " + std::to_string(i) + " has invalid fd";
            return false;
        }
        if (frame.planes[i].stride == 0) {
            error = "plane " + std::to_string(i) + " has zero stride";
            return false;
        }
    }
    return true;
}

}  // namespace gwe
