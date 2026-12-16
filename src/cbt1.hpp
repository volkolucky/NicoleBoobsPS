#pragma once

#include "world.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace hollow::cbt1 {

using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;

inline constexpr std::size_t prefix_size = 8;
inline constexpr std::size_t header_size = 13;
inline constexpr std::size_t max_body_size = 64 * 1024;

struct FrameSize {
    std::size_t body;
    std::size_t total() const { return prefix_size + header_size + body; }
};

FrameSize frame_size(View prefix);

class Session {
public:
    explicit Session(World& world) : world_(world) {}
    Bytes receive(View frame);
    Bytes console(std::string line);
    bool entered() const { return entered_; }

private:
    World& world_;
    bool logged_in_{false};
    bool entered_{false};
    bool training_active_{false};
    std::vector<std::uint32_t> console_squad_{1031,1011,1081};
    std::uint16_t visits_{0};
};

}
