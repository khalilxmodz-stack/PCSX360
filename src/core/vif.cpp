#include "pcsx360/vif.hpp"

#include "pcsx360/gif.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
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
    tops_ = 0U;
    itop_ = 0U;
    cycle_length_ = 1U;
    cycle_write_ = 1U;
    mask_ = 0U;
    mode_ = 0U;
    row_.fill(0U);
    column_.fill(0U);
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
    const auto read_u16 = [](const std::uint8_t* src) {
        return static_cast<std::uint16_t>(src[0] |
            (static_cast<std::uint16_t>(src[1]) << 8U));
    };
    const auto sign_extend = [](std::uint32_t value, unsigned int bits) {
        if (bits == 32U)
            return value;
        const std::uint32_t sign = 1U << (bits - 1U);
        const std::uint32_t mask = (1U << bits) - 1U;
        value &= mask;
        return static_cast<std::uint32_t>((value ^ sign) - sign);
    };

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
            const std::uint8_t format = opcode & 0x0FU;
            const bool masked = (opcode & 0x10U) != 0U;
            const bool usn = (immediate & 0x4000U) != 0U;
            const bool use_tops = (immediate & 0x8000U) != 0U;
            const std::size_t components =
                static_cast<std::size_t>(((format >> 2U) & 3U) + 1U);
            const std::uint8_t component_code = format & 3U;
            const unsigned int component_bits =
                component_code == 0U ? 32U :
                component_code == 1U ? 16U :
                component_code == 2U ? 8U : 5U;
            const bool packed_5 = format == 0x0FU;
            const bool invalid = component_code == 3U && !packed_5;
            const std::size_t raw_bytes = invalid ? 0U : packed_5
                ? count * 4U
                : (count * components * component_bits + 7U) / 8U;
            const std::size_t payload_bytes = (raw_bytes + 3U) & ~std::size_t(3U);
            if (pending_.size() - command_end < payload_bytes)
                break;
            if (invalid) {
                ++counters_.unpack_commands;
                ++counters_.unsupported_commands;
                ++counters_.commands;
                consumed_ = command_end;
                continue;
            }

            std::uint32_t address = use_tops ? tops_ :
                static_cast<std::uint32_t>(immediate & 0x03FFU);
            const std::uint32_t wl = cycle_write_ == 0U ? 256U : cycle_write_;
            const std::uint32_t cl = cycle_length_ == 0U ? 256U : cycle_length_;
            const std::uint8_t* const src = pending_.data() + command_end;
            std::size_t vectors_written = 0U;

            const auto read_component = [&](std::size_t vector_index,
                                            std::size_t component) -> std::uint32_t {
                if (packed_5) {
                    const std::uint32_t packed = read_le32(src + vector_index * 4U);
                    switch (component) {
                    case 0U: return (packed & 0x001FU) << 3U;
                    case 1U: return (packed & 0x03E0U) >> 2U;
                    case 2U: return (packed & 0x7C00U) >> 7U;
                    default: return (packed & 0x8000U) >> 8U;
                    }
                }
                const std::size_t linear = vector_index * components + component;
                const std::size_t byte_index = linear * (component_bits / 8U);
                std::uint32_t value = 0U;
                if (component_bits == 32U) {
                    value = read_le32(src + byte_index);
                } else if (component_bits == 16U) {
                    value = read_u16(src + byte_index);
                } else {
                    value = src[byte_index];
                }
                return usn ? value : sign_extend(value, component_bits);
            };

            for (std::size_t vector_index = 0; vector_index < count; ++vector_index) {
                // PCSX2's VIF loop writes every input vector. After WL
                // writes it skips the CL-WL destination vectors, so the next
                // group's base advances by CL rather than WL.
                const std::uint32_t in_cycle =
                    static_cast<std::uint32_t>(vector_index % wl);
                const std::uint32_t cycle_group =
                    static_cast<std::uint32_t>(vector_index / wl);
                const std::uint32_t destination_index =
                    cycle_group * cl + in_cycle;
                const std::uint32_t destination_address =
                    (address + destination_index) & 0x03FFU;
                VuVector current{};
                (void)vu1.read_data128(destination_address * 16U, current);

                const std::uint32_t mask_cycle = std::min(in_cycle, 3U);
                for (std::size_t component = 0; component < 4U; ++component) {
                    std::uint32_t value = 0U;
                    if (packed_5) {
                        value = read_component(vector_index, component);
                    } else if (format <= 0x02U) { // S-32 / S-16 / S-8
                        value = read_component(vector_index, 0U);
                    } else if (components == 2U) { // V2
                        value = read_component(vector_index, component & 1U);
                    } else if (components == 3U) { // V3 writes W from the following source component.
                        if (component < 3U)
                            value = read_component(vector_index, component);
                        else if (vector_index + 1U < count)
                            value = read_component(vector_index + 1U, 0U);
                        else
                            value = 0U;
                    } else {
                        value = read_component(vector_index, component);
                    }

                    std::uint32_t mask_kind = 0U;
                    if (masked) {
                        const unsigned int shift =
                            mask_cycle * 8U + static_cast<unsigned int>(component) * 2U;
                        mask_kind = (mask_ >> shift) & 3U;
                    }
                    if (mask_kind == 1U) {
                        current[component] = row_[component];
                    } else if (mask_kind == 2U) {
                        current[component] = column_[mask_cycle];
                    } else if (mask_kind == 3U) {
                        // Write-protect: retain the old VU data-memory lane.
                    } else {
                        switch (packed_5 ? 0U : mode_) {
                        case 1U:
                            current[component] = value + row_[component];
                            break;
                        case 2U:
                            current[component] = value + row_[component];
                            row_[component] = current[component];
                            break;
                        case 3U:
                            row_[component] = value;
                            current[component] = value;
                            break;
                        default:
                            current[component] = value;
                            break;
                        }
                    }
                }

                if (!vu1.write_data128(destination_address * 16U, current)) {
                    ++counters_.malformed_streams;
                    break;
                }
                ++vectors_written;
            }

            counters_.unpack_vectors += vectors_written;
            if (masked)
                counters_.unpack_masked_vectors += vectors_written;
            ++counters_.unpack_commands;
            ++counters_.commands;
            if (invalid)
                ++counters_.unsupported_commands;
            consumed_ = command_end + payload_bytes;
            continue;
        }

        if (opcode == 0x4AU) { // MPG: one 64-bit microinstruction per NUM entry.
            const std::size_t bytes = count * 8U;
            if (pending_.size() - command_end < bytes)
                break;
            const std::uint32_t base = static_cast<std::uint32_t>(immediate & 0x03FFU) * 8U;
            for (std::size_t index = 0; index < count; ++index) {
                const std::uint8_t* micro = pending_.data() + command_end + index * 8U;
                const std::uint32_t low = read_le32(micro);
                const std::uint32_t high = read_le32(micro + 4U);
                (void)vu1.write_micro32(base + static_cast<std::uint32_t>(index * 8U), low);
                (void)vu1.write_micro32(base + static_cast<std::uint32_t>(index * 8U) + 4U, high);
                ++counters_.micro_instructions;
            }
            consumed_ = command_end + bytes;
            ++counters_.commands;
            continue;
        }

        if (opcode == 0x20U) { // STMASK: next word contains the complete 32-bit mask.
            if (pending_.size() - command_end < 4U)
                break;
            mask_ = read_le32(pending_.data() + command_end);
            consumed_ = command_end + 4U;
            ++counters_.commands;
            continue;
        }

        if (opcode == 0x30U || opcode == 0x31U) { // STROW / STCOL
            constexpr std::size_t bytes = 16U;
            if (pending_.size() - command_end < bytes)
                break;
            auto& target = opcode == 0x30U ? row_ : column_;
            for (std::size_t index = 0; index < 4U; ++index)
                target[index] = read_le32(pending_.data() + command_end + index * 4U);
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
            cycle_length_ = static_cast<std::uint16_t>(immediate & 0xFFU);
            cycle_write_ = static_cast<std::uint16_t>((immediate >> 8U) & 0xFFU);
            if (cycle_length_ == 0U) cycle_length_ = 256U;
            if (cycle_write_ == 0U) cycle_write_ = 256U;
            break;
        case 0x02U: // OFFSET
            offset_ = immediate & 0x03FFU;
            top_ = static_cast<std::uint16_t>((base_ + offset_) & 0x03FFU);
            break;
        case 0x03U: // BASE
            base_ = immediate & 0x03FFU;
            top_ = static_cast<std::uint16_t>((base_ + offset_) & 0x03FFU);
            break;
        case 0x04U: // ITOP
            itop_ = immediate & 0x03FFU;
            vu1.set_vif_itop(itop_);
            break;
        case 0x05U: // STMOD
            mode_ = immediate & 3U;
            break;
        case 0x06U: // MSKPATH3 (tracked only)
            break;
        case 0x07U: // MARK
            break;
        case 0x14U: // MSCAL
        case 0x15U: // MSCALF
            tops_ = top_;
            vu1.set_vif_top(top_);
            vu1.start_micro(static_cast<std::uint32_t>(immediate & 0x07FFU) * 8U);
            top_ = static_cast<std::uint16_t>((top_ + vu1.vi(0U)) & 0x03FFU);
            break;
        case 0x17U: // MSCNT
            tops_ = top_;
            vu1.set_vif_top(top_);
            vu1.start_micro(vu1.micro_pc());
            break;
        case 0x10U: case 0x11U: case 0x13U: // FLUSHE / FLUSH / FLUSHA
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
