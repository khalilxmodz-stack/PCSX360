#pragma once

#include "pcsx360/gs.hpp"
#include "pcsx360/memory.hpp"
#include "pcsx360/vif.hpp"
#include "pcsx360/vu.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pcsx360 {

struct DmacCounters final {
    std::uint64_t vif1_qwords{};
    std::uint64_t gif_qwords{};
    std::uint64_t chain_tags{};
    std::uint64_t completed_channels{};
    std::uint64_t bus_faults{};
    std::uint64_t unsupported_modes{};
    std::uint64_t malformed_gif_streams{};
};

class Dmac final {
public:
    static constexpr std::uint32_t kVif1ChannelBase = 0x10009000U;
    static constexpr std::uint32_t kGifChannelBase = 0x1000A000U;
    static constexpr std::uint32_t kChcrStr = 1U << 8U;
    static constexpr std::size_t kMaxGifTransferBytes = 1U * 1024U * 1024U;

    void reset() noexcept;
    [[nodiscard]] std::size_t service(Ps2Memory& memory, Vif1& vif1,
                                      VectorUnit& vu1, GraphicsSynthesizer& gs,
                                      std::size_t qword_budget = 32U);
    [[nodiscard]] const DmacCounters& counters() const noexcept { return counters_; }
    [[nodiscard]] bool channel_active(std::uint32_t channel) const noexcept;

private:
    struct ChannelState final {
        std::uint32_t register_base{};
        std::uint32_t chcr{};
        std::uint32_t madr{};
        std::uint32_t qwc{};
        std::uint32_t tadr{};
        std::uint32_t segment_qwc{};
        std::uint32_t next_tag{};
        std::uint32_t return_address{};
        std::uint32_t tag_count{};
        bool active{};
        bool chain{};
        bool need_tag{};
        bool terminal_after_segment{};
        bool call_pending{};
        std::vector<std::uint8_t> gif_bytes{};
    };

    [[nodiscard]] bool start_channel(Ps2Memory& memory, ChannelState& channel);
    [[nodiscard]] std::size_t service_channel(Ps2Memory& memory, ChannelState& channel,
                                               bool is_vif1, Vif1& vif1,
                                               VectorUnit& vu1, GraphicsSynthesizer& gs,
                                               std::size_t qword_budget);
    [[nodiscard]] bool read_chain_tag(Ps2Memory& memory, ChannelState& channel);
    void write_progress(Ps2Memory& memory, const ChannelState& channel) noexcept;
    void finish_channel(Ps2Memory& memory, ChannelState& channel,
                        bool is_vif1, GraphicsSynthesizer& gs) noexcept;

    std::array<ChannelState, 2> channels_{};
    std::uint64_t next_gif_transfer_id_{0x300000000ULL};
    DmacCounters counters_{};
};

} // namespace pcsx360
