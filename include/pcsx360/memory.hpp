#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace pcsx360 {

class Ps2Memory final {
public:
    static constexpr std::size_t kMainRamBytes = 32U * 1024U * 1024U;
    static constexpr std::uint32_t kPhysicalAddressMask = 0x1FFFFFFFU;
    static constexpr std::uint32_t kBiosPhysicalBase = 0x1FC00000U;
    static constexpr std::size_t kBiosMaxBytes = 4U * 1024U * 1024U;
    static constexpr std::uint32_t kEeMmioPhysicalBase = 0x10000000U;
    static constexpr std::uint32_t kEeMmioPhysicalEnd = 0x10010000U;
    static constexpr std::uint32_t kGsMmioPhysicalBase = 0x12000000U;
    static constexpr std::uint32_t kGsMmioPhysicalEnd = 0x12002000U;
    static constexpr std::uint32_t kGsCsrPhysicalAddress = 0x12001000U;
    static constexpr std::size_t kMmioRegisterSlots = 512U;

    explicit Ps2Memory(std::size_t bytes = kMainRamBytes);

    [[nodiscard]] std::size_t size() const noexcept;
    // Maps a user-supplied PS2 BIOS image into the read-only 0x1FC00000 ROM window.
    [[nodiscard]] bool load_bios(std::span<const std::uint8_t> image);
    [[nodiscard]] bool load_bios_file(const char* path);
    void clear_bios() noexcept;
    [[nodiscard]] bool bios_loaded() const noexcept;
    [[nodiscard]] std::size_t bios_size() const noexcept;
    // Sparse MMIO bring-up for early EE/GS BIOS accesses; this is not a device implementation.
    [[nodiscard]] std::uint64_t mmio_read_count() const noexcept;
    [[nodiscard]] std::uint64_t mmio_write_count() const noexcept;
    [[nodiscard]] std::uint64_t mmio_unmapped_read_count() const noexcept;
    [[nodiscard]] std::uint64_t mmio_capacity_fault_count() const noexcept;
    [[nodiscard]] std::uint32_t last_mmio_address() const noexcept;
    [[nodiscard]] std::uint32_t last_unmapped_mmio_address() const noexcept;
    [[nodiscard]] std::uint32_t last_mmio_capacity_fault_address() const noexcept;
    [[nodiscard]] std::size_t mmio_registers_used() const noexcept;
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
    [[nodiscard]] bool translate_bios(std::uint32_t address, std::size_t width,
                                      std::size_t alignment, std::size_t& offset) const noexcept;
    [[nodiscard]] static bool is_bios_aperture(std::uint32_t address) noexcept;
    [[nodiscard]] static bool is_mmio_aperture(std::uint32_t address) noexcept;
    [[nodiscard]] bool read_mmio(std::uint32_t address, std::size_t width,
                                 std::size_t alignment, std::uint64_t& value) const noexcept;
    [[nodiscard]] bool write_mmio(std::uint32_t address, std::size_t width,
                                  std::size_t alignment, std::uint64_t value) noexcept;

    struct MmioRegister final {
        std::uint32_t address{};
        std::uint64_t value{};
        bool used{};
    };

    std::vector<std::uint8_t> bytes_;
    std::vector<std::uint8_t> bios_;
    std::array<MmioRegister, kMmioRegisterSlots> mmio_{};
    std::size_t mmio_registers_used_{};
    mutable std::uint64_t mmio_read_count_{};
    std::uint64_t mmio_write_count_{};
    mutable std::uint64_t mmio_unmapped_read_count_{};
    std::uint64_t mmio_capacity_fault_count_{};
    mutable std::uint32_t last_mmio_address_{};
    mutable std::uint32_t last_unmapped_mmio_address_{};
    std::uint32_t last_mmio_capacity_fault_address_{};
};

} // namespace pcsx360
