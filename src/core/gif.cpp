#include "pcsx360/gif.hpp"

#include <limits>
#include <utility>

namespace pcsx360 {
namespace {

[[nodiscard]] GifQword read_qword(std::span<const std::uint8_t> memory,
                                  std::uint32_t address) noexcept {
    GifQword result{};
    for (std::size_t lane = 0; lane < result.size(); ++lane) {
        for (unsigned int byte = 0; byte < 4U; ++byte) {
            const std::size_t offset =
                (static_cast<std::size_t>(address) + lane * 4U + byte) % memory.size();
            result[lane] |= static_cast<std::uint32_t>(memory[offset]) << (byte * 8U);
        }
    }
    return result;
}

[[nodiscard]] bool decode_tag(const GifQword& raw, GifTag& tag) noexcept {
    const std::uint32_t mode = (raw[1] >> 26U) & 0x3U;
    const std::uint32_t encoded_nreg = (raw[1] >> 28U) & 0xFU;
    const std::uint32_t nreg = encoded_nreg == 0U ? 16U : encoded_nreg;
    const std::uint64_t register_ids =
        static_cast<std::uint64_t>(raw[2]) |
        (static_cast<std::uint64_t>(raw[3]) << 32U);
    const std::uint64_t records = static_cast<std::uint64_t>(raw[0] & 0x7FFFU) * nreg;

    tag.nloop = static_cast<std::uint16_t>(raw[0] & 0x7FFFU);
    tag.eop = (raw[0] & 0x8000U) != 0U;
    tag.pre = ((raw[1] >> 14U) & 1U) != 0U;
    tag.prim = static_cast<std::uint16_t>((raw[1] >> 15U) & 0x7FFU);
    tag.format = static_cast<GifFormat>(mode);
    tag.nreg = static_cast<std::uint8_t>(nreg);
    for (std::uint32_t index = 0; index < nreg; ++index) {
        tag.registers[index] = static_cast<std::uint8_t>(
            (register_ids >> (index * 4U)) & 0xFU);
    }

    std::uint64_t payload = 0U;
    switch (tag.format) {
    case GifFormat::Packed:
        payload = records;
        break;
    case GifFormat::RegisterList:
        payload = (records + 1U) / 2U;
        break;
    case GifFormat::Image:
    case GifFormat::Image2:
        payload = tag.nloop;
        break;
    default:
        return false;
    }

    if (payload > std::numeric_limits<std::uint32_t>::max())
        return false;
    tag.payload_qwords = static_cast<std::uint32_t>(payload);
    return true;
}

} // namespace

GifDecodeStatus GifPath1::decode(std::span<const std::uint8_t> memory,
                                 std::uint32_t start_address,
                                 GifTransfer& transfer) {
    transfer = {};
    constexpr std::size_t kQwordBytes = 16U;
    if (memory.size() < kQwordBytes || (memory.size() % kQwordBytes) != 0U ||
        (start_address % kQwordBytes) != 0U || start_address >= memory.size())
        return GifDecodeStatus::InvalidMemory;

    const std::size_t memory_qwords = memory.size() / kQwordBytes;
    GifTransfer decoded{};
    decoded.start_address = start_address;
    std::uint32_t cursor = start_address;

    while (decoded.qword_count < memory_qwords) {
        GifPacket packet{};
        packet.tag_address = cursor;
        packet.raw_tag = read_qword(memory, cursor);
        if (!decode_tag(packet.raw_tag, packet.tag))
            return GifDecodeStatus::InvalidTag;

        const std::size_t available = memory_qwords - decoded.qword_count - 1U;
        if (packet.tag.payload_qwords > available)
            return GifDecodeStatus::Unterminated;

        packet.payload.reserve(packet.tag.payload_qwords);
        cursor = static_cast<std::uint32_t>(
            (static_cast<std::size_t>(cursor) + kQwordBytes) % memory.size());
        ++decoded.qword_count;

        for (std::uint32_t index = 0; index < packet.tag.payload_qwords; ++index) {
            packet.payload.push_back(read_qword(memory, cursor));
            cursor = static_cast<std::uint32_t>(
                (static_cast<std::size_t>(cursor) + kQwordBytes) % memory.size());
            ++decoded.qword_count;
        }

        decoded.packets.push_back(std::move(packet));
        if (decoded.packets.back().tag.eop) {
            decoded.end_address = cursor;
            transfer = std::move(decoded);
            return GifDecodeStatus::Complete;
        }
    }

    return GifDecodeStatus::Unterminated;
}

} // namespace pcsx360
