#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pcsx360 {

class Ps2Memory final {
public:
    static constexpr std::size_t kMainRamBytes = 32U * 1024U * 1024U;
    static constexpr std::uint32_t kPhysicalAddressMask = 0x1FFFFFFFU;

    explicit Ps2Memory(std::size_t bytes = kMainRamBytes);

    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] bool read8(std::uint32_t address, std::uint8_t& value) const noexcept;
    [[nodiscard]] bool read16(std::uint32_t address, std::uint16_t& value) const noexcept;
    [[nodiscard]] bool read32(std::uint32_t address, std::uint32_t& value) const noexcept;
    [[nodiscard]] bool read64(std::uint32_t address, std::uint64_t& value) const noexcept;
    [[nodiscard]] bool read128(std::uint32_t address, std::uint64_t& low,
                               std::uint64_t& high) const noexcept;

    [[nodiscard]] bool write8(std::uint32_t address, std::uint8_t value) noexcept;
    [[nodiscard]] bool write16(std::uint32_t address, std::uint16_t value) noexcept;
    [[nodiscard]] bool write32(std::uint32_t address, std::uint32_t value) noexcept;
    [[nodiscard]] bool write64(std::uint32_t address, std::uint64_t value) noexcept;
    [[nodiscard]] bool write128(std::uint32_t address, std::uint64_t low,
                                std::uint64_t high) noexcept;

private:
    [[nodiscard]] bool translate(std::uint32_t address, std::size_t width,
                                 std::size_t alignment, std::size_t& offset) const noexcept;

    std::vector<std::uint8_t> bytes_;
};

} // namespace pcsx360
