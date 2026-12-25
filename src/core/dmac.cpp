#include "pcsx360/dmac.hpp"

#include "pcsx360/gif.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <span>
#include <utility>

namespace pcsx360 {

void Dmac::reset() noexcept {
    channels_ = {};
    channels_[0].register_base = kVif1ChannelBase;
    channels_[1].register_base = kGifChannelBase;
    next_gif_transfer_id_ = 0x300000000ULL;
    counters_ = {};
}

bool Dmac::channel_active(std::uint32_t channel) const noexcept {
    return channel < channels_.size() && channels_[channel].active;
}

bool Dmac::start_channel(Ps2Memory& memory, ChannelState& channel) {
    if (channel.active)
        return true;
    std::uint32_t chcr = 0U;
    if (!memory.read32(channel.register_base, chcr))
        return false;
    if ((chcr & kChcrStr) == 0U)
        return false;

    std::uint32_t madr = 0U;
    std::uint32_t qwc = 0U;
    std::uint32_t tadr = 0U;
    if (!memory.read32(channel.register_base + 0x10U, madr) ||
        !memory.read32(channel.register_base + 0x20U, qwc) ||
        !memory.read32(channel.register_base + 0x30U, tadr)) {
        ++counters_.bus_faults;
        return false;
    }

    const std::uint32_t mode = (chcr >> 2U) & 3U;
    if (mode > 1U) {
        ++counters_.unsupported_modes;
        (void)memory.write32(channel.register_base, chcr & ~kChcrStr);
        return false;
    }

    channel.chcr = chcr;
    channel.madr = madr;
    channel.qwc = qwc & 0xFFFFU;
    channel.tadr = tadr;
    channel.chain = mode == 1U;
    channel.need_tag = channel.chain;
    channel.active = true;
    channel.terminal_after_segment = false;
    channel.call_pending = false;
    channel.tag_count = 0U;
    channel.gif_bytes.clear();
    if (!channel.chain)
        channel.segment_qwc = channel.qwc;
    return true;
}

bool Dmac::read_chain_tag(Ps2Memory& memory, ChannelState& channel) {
    if (channel.tag_count++ >= 4096U) {
        ++counters_.bus_faults;
        return false;
    }
    std::uint64_t low = 0U;
    std::uint64_t high = 0U;
    if (!memory.read128(channel.tadr, low, high)) {
        ++counters_.bus_faults;
        return false;
    }
    (void)high;
    const std::uint32_t qwc = static_cast<std::uint32_t>(low & 0xFFFFU);
    const std::uint32_t id = static_cast<std::uint32_t>((low >> 28U) & 7U);
    const std::uint32_t address = static_cast<std::uint32_t>((low >> 32U) & 0x7FFFFFFFU);
    const std::uint32_t tag_address = channel.tadr;

    switch (id) {
    case 0U: // REFE: reference data and end.
        channel.madr = address;
        channel.next_tag = tag_address + 16U;
        channel.terminal_after_segment = true;
        channel.call_pending = false;
        break;
    case 1U: // CNT: data follows the tag.
        channel.madr = tag_address + 16U;
        channel.next_tag = tag_address + 16U + qwc * 16U;
        channel.terminal_after_segment = false;
        break;
    case 2U: // NEXT: data follows the tag, then jump to ADDR.
        channel.madr = tag_address + 16U;
        channel.next_tag = address;
        channel.terminal_after_segment = false;
        break;
    case 3U: // REF: reference data then continue after this tag.
    case 4U: // REFS: same address phase; stall control is not modelled yet.
        channel.madr = address;
        channel.next_tag = tag_address + 16U;
        channel.terminal_after_segment = false;
        break;
    case 5U: // CALL: push one return address and branch.
        if (channel.call_pending) {
            ++counters_.bus_faults;
            return false;
        }
        channel.return_address = tag_address + 16U + qwc * 16U;
        channel.call_pending = true;
        channel.madr = tag_address + 16U;
        channel.next_tag = address;
        channel.terminal_after_segment = false;
        break;
    case 6U: // RET
        channel.madr = tag_address + 16U;
        channel.next_tag = channel.call_pending ? channel.return_address : tag_address + 16U;
        channel.call_pending = false;
        channel.terminal_after_segment = false;
        break;
    case 7U: // END: data follows the tag and then stop.
        channel.madr = tag_address + 16U;
        channel.next_tag = tag_address + 16U + qwc * 16U;
        channel.terminal_after_segment = true;
        channel.call_pending = false;
        break;
    default:
        return false;
    }

    channel.segment_qwc = qwc;
    channel.qwc = qwc;
    channel.need_tag = false;
    if (qwc == 0U)
        channel.tadr = channel.next_tag;
    ++counters_.chain_tags;
    return true;
}

void Dmac::write_progress(Ps2Memory& memory, const ChannelState& channel) noexcept {
    (void)memory.write32(channel.register_base + 0x10U, channel.madr);
    (void)memory.write32(channel.register_base + 0x20U, channel.qwc);
    if (channel.chain)
        (void)memory.write32(channel.register_base + 0x30U, channel.tadr);
}

void Dmac::finish_channel(Ps2Memory& memory, ChannelState& channel,
                          bool is_vif1, GraphicsSynthesizer& gs) noexcept {
    if (!is_vif1 && !channel.gif_bytes.empty()) {
        if ((channel.gif_bytes.size() & 15U) != 0U ||
            channel.gif_bytes.size() > kMaxGifTransferBytes) {
            ++counters_.malformed_gif_streams;
        } else {
            try {
                GifTransfer transfer{};
                const GifDecodeStatus status = GifPath1::decode(
                    std::span<const std::uint8_t>(channel.gif_bytes.data(),
                                                  channel.gif_bytes.size()),
                    0U, transfer);
                if (status == GifDecodeStatus::Complete) {
                    transfer.id = next_gif_transfer_id_++;
                    (void)gs.submit(GifPathId::Path3, transfer);
                } else {
                    ++counters_.malformed_gif_streams;
                }
            } catch (...) {
                ++counters_.malformed_gif_streams;
            }
        }
    }

    channel.chcr &= ~kChcrStr;
    (void)memory.write32(channel.register_base, channel.chcr);
    (void)memory.write32(channel.register_base + 0x10U, channel.madr);
    (void)memory.write32(channel.register_base + 0x20U, 0U);
    if (channel.chain)
        (void)memory.write32(channel.register_base + 0x30U, channel.tadr);
    channel.qwc = 0U;
    channel.active = false;
    channel.need_tag = false;
    channel.gif_bytes.clear();
    ++counters_.completed_channels;
}

std::size_t Dmac::service_channel(Ps2Memory& memory, ChannelState& channel,
                                  bool is_vif1, Vif1& vif1, VectorUnit& vu1,
                                  GraphicsSynthesizer& gs, std::size_t qword_budget) {
    if (!channel.active && !start_channel(memory, channel))
        return 0U;
    if (!channel.active)
        return 0U;

    std::size_t transferred = 0U;
    std::size_t tag_steps = 0U;
    while (transferred < qword_budget && channel.active) {
        if (channel.need_tag) {
            if (++tag_steps > 4096U || !read_chain_tag(memory, channel)) {
                ++counters_.bus_faults;
                finish_channel(memory, channel, is_vif1, gs);
                break;
            }
            if (!channel.active)
                break;
            if (channel.need_tag)
                continue;
        }

        if (channel.qwc == 0U) {
            if (channel.chain) {
                if (channel.terminal_after_segment) {
                    finish_channel(memory, channel, is_vif1, gs);
                    break;
                }
                channel.tadr = channel.next_tag;
                channel.need_tag = true;
                continue;
            }
            finish_channel(memory, channel, is_vif1, gs);
            break;
        }

        std::uint64_t low = 0U;
        std::uint64_t high = 0U;
        if (!memory.read128(channel.madr, low, high)) {
            ++counters_.bus_faults;
            finish_channel(memory, channel, is_vif1, gs);
            break;
        }

        std::array<std::uint8_t, 16> bytes{};
        for (unsigned int index = 0; index < 8U; ++index) {
            bytes[index] = static_cast<std::uint8_t>(low >> (index * 8U));
            bytes[index + 8U] = static_cast<std::uint8_t>(high >> (index * 8U));
        }

        if (is_vif1) {
            if (!vif1.feed(bytes, vu1, gs))
                ++counters_.bus_faults;
            ++counters_.vif1_qwords;
        } else {
            if (channel.gif_bytes.size() + bytes.size() > kMaxGifTransferBytes) {
                ++counters_.malformed_gif_streams;
                finish_channel(memory, channel, is_vif1, gs);
                break;
            }
            channel.gif_bytes.insert(channel.gif_bytes.end(), bytes.begin(), bytes.end());
            ++counters_.gif_qwords;
        }

        channel.madr += 16U;
        --channel.qwc;
        ++transferred;
        if (channel.chain && channel.qwc == 0U) {
            channel.tadr = channel.next_tag;
            if (channel.terminal_after_segment)
                finish_channel(memory, channel, is_vif1, gs);
            else
                channel.need_tag = true;
        } else if (!channel.chain && channel.qwc == 0U) {
            finish_channel(memory, channel, is_vif1, gs);
        } else {
            write_progress(memory, channel);
        }
    }
    if (channel.active)
        write_progress(memory, channel);
    return transferred;
}

std::size_t Dmac::service(Ps2Memory& memory, Vif1& vif1, VectorUnit& vu1,
                          GraphicsSynthesizer& gs, std::size_t qword_budget) {
    std::size_t transferred = 0U;
    const std::size_t vif_budget = qword_budget;
    transferred += service_channel(memory, channels_[0], true, vif1, vu1, gs, vif_budget);
    if (transferred < qword_budget)
        transferred += service_channel(memory, channels_[1], false, vif1, vu1, gs,
                                        qword_budget - transferred);
    return transferred;
}

} // namespace pcsx360
