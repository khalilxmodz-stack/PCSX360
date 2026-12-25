#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace pcsx360 {

using GifQword = std::array<std::uint32_t, 4>;

enum class GifFormat : std::uint8_t {
    Packed = 0,
    RegisterList = 1,
    Image = 2,
    Image2 = 3,
};

enum class GifDecodeStatus : std::uint8_t {
    Complete,
    InvalidMemory,
    InvalidTag,
    Unterminated,
    ResourceLimit,
};

struct GifTag final {
    std::uint16_t nloop{};
    bool eop{};
    bool pre{};
    std::uint16_t prim{};
    GifFormat format{GifFormat::Packed};
    std::uint8_t nreg{1U};
    std::array<std::uint8_t, 16> registers{};
    std::uint32_t payload_qwords{};
};

struct GifPacket final {
    std::uint32_t tag_address{};
    GifTag tag{};
    GifQword raw_tag{};
    std::vector<GifQword> payload{};
};

struct GifTransfer final {
    std::uint64_t id{};
    std::uint32_t start_address{};
    std::uint32_t end_address{};
    std::uint32_t qword_count{};
    std::vector<GifPacket> packets{};
};

class GifPath1 final {
public:
    // Decode a complete Path 1 stream from a VU1 data-memory ring. The memory
    // image must be a whole number of qwords and the start address qword-aligned.
    [[nodiscard]] static GifDecodeStatus decode(std::span<const std::uint8_t> memory,
                                                std::uint32_t start_address,
                                                GifTransfer& transfer);
};

} // namespace pcsx360
