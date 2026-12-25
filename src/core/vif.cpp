#include "pcsx360/vif.hpp"

#include "pcsx360/gif.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace pcsx360 {

std::uint32_t Vif1::read_le32(const std::uint8_t* data) noexcept {
    return static_cast<std::uint32_t>(data[0]) |
           (static_cast<std::uint32_t>(data[1]) << 8U) |
           (static_cast<std::uint32_t>(data[2]) << 16U) |
           (static_cast<std::uint32_t>(data[3]) << 24U);
}

void Vif1::reset() noexcept {
    pending_.clear();
    consumed_ = 0U;
    base_ = 0U;
    offset_ = 0U;
    top_ = 0U;
    itop_ = 0U;
    cycle_length_ = 1U;
    cycle_write_ = 1U;
    next_transfer_id_ = 0x200000000ULL;
    counters_ = {};
}

bool Vif1::feed(std::span<const std::uint8_t> bytes,
                VectorUnit& vu1, GraphicsSynthesizer& gs) {
    if (bytes.size() > kMaxBufferedBytes ||
        pending_.size() - consumed_ > kMaxBufferedBytes - bytes.size()) {
        ++counters_.malformed_streams;
        pending_.clear();
        consumed_ = 0U;
        return false;
    }
    if (consumed_ != 0U && (consumed_ > 4096U || consumed_ == pending_.size())) {
        pending_.erase(pending_.begin(), pending_.begin() +
                       static_cast<std::ptrdiff_t>(consumed_));
        consumed_ = 0U;
    }
    pending_.insert(pending_.end(), bytes.begin(), bytes.end());
    return process(vu1, gs);
}

bool Vif1::decode_direct(std::span<const std::uint8_t> payload,
                         GraphicsSynthesizer& gs) {
    if (payload.empty() || (payload.size() & 15U) != 0U)
        return false;
    GifTransfer transfer{};
    const GifDecodeStatus status = GifPath1::decode(payload, 0U, transfer);
    if (status != GifDecodeStatus::Complete)
        return false;
    transfer.id = next_transfer_id_++;
    if (!gs.submit(GifPathId::Path2, transfer))
        return false;
    counters_.direct_qwords += transfer.qword_count;
    return true;
}

bool Vif1::process(VectorUnit& vu1, GraphicsSynthesizer& gs) {
    while (pending_.size() - consumed_ >= 4U) {
        const std::uint32_t command = read_le32(pending_.data() + consumed_);
        const std::uint8_t opcode = static_cast<std::uint8_t>((command >> 24U) & 0x7FU);
        const std::uint8_t num = static_cast<std::uint8_t>((command >> 16U) & 0xFFU);
        const std::uint16_t immediate = static_cast<std::uint16_t>(command & 0xFFFFU);
        const std::size_t count = num == 0U ? 256U : num;
        const std::size_t command_end = consumed_ + 4U;

        if (opcode == 0x50U || opcode == 0x51U) { // DIRECT / DIRECTHL
            const std::size_t qwc = immediate;
            const std::size_t bytes = qwc * 16U;
            if (bytes > kMaxBufferedBytes || pending_.size() - command_end < bytes)
                break;
            if (qwc != 0U &&
                !decode_direct(std::span<const std::uint8_t>(
                    pending_.data() + command_end, bytes), gs))
                break;
            consumed_ = command_end + bytes;
            ++counters_.commands;
            ++counters_.direct_commands;
            continue;
        }

        if (opcode >= 0x60U && opcode <= 0x7FU) {
            // The 32-bit and 16-bit UNPACK layouts have different element sizes.
            // Decode V4_32, but still skip other formats by their payload width so
            // payload words are never misinterpreted as subsequent VIF commands.
            const std::uint8_t format = opcode & 0x0FU;
            const std::size_t components =
                static_cast<std::size_t>(((format >> 2U) & 3U) + 1U);
            const std::uint8_t component_code = format & 3U;
            const std::size_t component_bits =
                component_code == 0U ? 32U :
                component_code == 1U ? 16U :
                component_code == 2U ? 8U : 5U;
            const std::size_t raw_bytes =
                (count * components * component_bits + 7U) / 8U;
            const std::size_t bytes = (raw_bytes + 3U) & ~std::size_t(3U);
            if (pending_.size() - command_end < bytes)
                break;

            if (opcode == 0x6CU) { // UNPACK V4_32
                std::uint32_t address = static_cast<std::uint32_t>(immediate & 0x03FFU);
                for (std::size_t index = 0; index < count; ++index) {
                    const std::uint8_t* src = pending_.data() + command_end + index * 16U;
                    VuVector value{{
                        read_le32(src), read_le32(src + 4U),
                        read_le32(src + 8U), read_le32(src + 12U)
                    }};
                    if (!vu1.write_data128((address & 0x03FFU) * 16U, value)) {
                        ++counters_.malformed_streams;
                        break;
                    }
                    ++counters_.unpack_vectors;
                    if (cycle_length_ == 0U || cycle_write_ >= cycle_length_)
                        ++address;
                    if (cycle_length_ != 0U && cycle_write_ < cycle_length_)
                        ++cycle_write_;
                    else
                        cycle_write_ = 1U;
                }
            } else {
                ++counters_.unsupported_commands;
            }

            consumed_ = command_end + bytes;
            ++counters_.commands;
            continue;
        }

        if (opcode == 0x4AU) { // MPG: one 64-bit microinstruction per NUM entry.
            const std::size_t bytes = count * 8U;
            if (pending_.size() - command_end < bytes)
                break;
            const std::uint32_t base = static_cast<std::uint32_t>(immediate & 0x03FFU) * 8U;
            for (std::size_t index = 0; index < count; ++index) {
                const std::uint8_t* src = pending_.data() + command_end + index * 8U;
                const std::uint32_t low = read_le32(src);
                const std::uint32_t high = read_le32(src + 4U);
                (void)vu1.write_micro32(base + static_cast<std::uint32_t>(index * 8U), low);
                (void)vu1.write_micro32(base + static_cast<std::uint32_t>(index * 8U) + 4U, high);
                ++counters_.micro_instructions;
            }
            consumed_ = command_end + bytes;
            ++counters_.commands;
            continue;
        }

        consumed_ = command_end;
        ++counters_.commands;
        switch (opcode) {
        case 0x00U: // NOP
            break;
        case 0x01U: // STCYCL
            cycle_length_ = static_cast<std::uint8_t>(immediate & 0xFFU);
            cycle_write_ = static_cast<std::uint8_t>((immediate >> 8U) & 0xFFU);
            if (cycle_length_ == 0U) cycle_length_ = 1U;
            if (cycle_write_ == 0U) cycle_write_ = 1U;
            break;
        case 0x02U: // OFFSET
            offset_ = immediate & 0x03FFU;
            top_ = static_cast<std::uint16_t>((base_ + offset_) & 0x03FFU);
            break;
        case 0x03U: // BASE
            base_ = immediate & 0x03FFU;
            break;
        case 0x04U: // ITOP
            itop_ = immediate & 0x03FFU;
            vu1.set_vif_itop(itop_);
            break;
        case 0x05U: // STMOD (retained for status/diagnostics)
            break;
        case 0x14U: // MSCAL
        case 0x15U: // MSCALF
            vu1.set_vif_top(top_);
            vu1.start_micro(static_cast<std::uint32_t>(immediate & 0x07FFU) * 8U);
            top_ = static_cast<std::uint16_t>((top_ + vu1.vi(0U)) & 0x03FFU);
            break;
        case 0x17U: // MSCNT
            vu1.start_micro(vu1.micro_pc());
            break;
        case 0x10U: case 0x11U: case 0x13U: // FLUSHE / FLUSH / FLUSHA
        case 0x20U: // MARK
            break;
        default:
            ++counters_.unsupported_commands;
            break;
        }
    }

    if (consumed_ != 0U && consumed_ == pending_.size()) {
        pending_.clear();
        consumed_ = 0U;
    }
    return true;
}

} // namespace pcsx360
