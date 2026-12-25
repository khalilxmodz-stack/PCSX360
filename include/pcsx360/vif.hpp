#pragma once

#include "pcsx360/gs.hpp"
#include "pcsx360/vu.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace pcsx360 {

struct Vif1Counters final {
    std::uint64_t commands{};
    std::uint64_t direct_commands{};
    std::uint64_t direct_qwords{};
    std::uint64_t unpack_vectors{};
    std::uint64_t micro_instructions{};
    std::uint64_t unsupported_commands{};
    std::uint64_t malformed_streams{};
};

class Vif1 final {
public:
    static constexpr std::size_t kMaxBufferedBytes = 1U * 1024U * 1024U;

    void reset() noexcept;
    [[nodiscard]] bool feed(std::span<const std::uint8_t> bytes,
                            VectorUnit& vu1, GraphicsSynthesizer& gs);
    [[nodiscard]] const Vif1Counters& counters() const noexcept { return counters_; }
    [[nodiscard]] std::uint16_t top() const noexcept { return top_; }
    [[nodiscard]] std::uint16_t itop() const noexcept { return itop_; }

private:
    [[nodiscard]] bool process(VectorUnit& vu1, GraphicsSynthesizer& gs);
    [[nodiscard]] bool decode_direct(std::span<const std::uint8_t> payload,
                                     GraphicsSynthesizer& gs);
    [[nodiscard]] static std::uint32_t read_le32(const std::uint8_t* data) noexcept;

    std::vector<std::uint8_t> pending_{};
    std::size_t consumed_{};
    std::uint16_t base_{};
    std::uint16_t offset_{};
    std::uint16_t top_{};
    std::uint16_t itop_{};
    std::uint8_t cycle_length_{1U};
    std::uint8_t cycle_write_{1U};
    std::uint64_t next_transfer_id_{0x200000000ULL};
    Vif1Counters counters_{};
};

} // namespace pcsx360
