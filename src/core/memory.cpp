#include "pcsx360/memory.hpp"

namespace pcsx360 {

Ps2Memory::Ps2Memory(std::size_t bytes) : bytes_(bytes, 0) {}

std::size_t Ps2Memory::size() const noexcept {
    return bytes_.size();
}

bool Ps2Memory::translate(std::uint32_t address, std::size_t width,
                          std::size_t alignment, std::size_t& offset) const noexcept {
    if (width == 0 || width > bytes_.size() || alignment == 0 ||
        (address & static_cast<std::uint32_t>(alignment - 1U)) != 0U) {
        return false;
    }

    const std::uint32_t physical = address & kPhysicalAddressMask;
    const std::size_t candidate = static_cast<std::size_t>(physical);
    if (candidate > bytes_.size() || width > bytes_.size() - candidate) {
        return false;
    }

    offset = candidate;
    return true;
}

bool Ps2Memory::read8(std::uint32_t address, std::uint8_t& value) const noexcept {
    std::size_t offset = 0;
    if (!translate(address, 1, 1, offset)) return false;
    value = bytes_[offset];
    return true;
}

bool Ps2Memory::read16(std::uint32_t address, std::uint16_t& value) const noexcept {
    std::size_t offset = 0;
    if (!translate(address, 2, 2, offset)) return false;
    value = static_cast<std::uint16_t>(bytes_[offset]) |
            static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes_[offset + 1]) << 8U);
    return true;
}

bool Ps2Memory::read32(std::uint32_t address, std::uint32_t& value) const noexcept {
    std::size_t offset = 0;
    if (!translate(address, 4, 4, offset)) return false;
    value = static_cast<std::uint32_t>(bytes_[offset]) |
            (static_cast<std::uint32_t>(bytes_[offset + 1]) << 8U) |
            (static_cast<std::uint32_t>(bytes_[offset + 2]) << 16U) |
            (static_cast<std::uint32_t>(bytes_[offset + 3]) << 24U);
    return true;
}

bool Ps2Memory::read64(std::uint32_t address, std::uint64_t& value) const noexcept {
    std::size_t offset = 0;
    if (!translate(address, 8, 8, offset)) return false;
    value = 0;
    for (unsigned int i = 0; i < 8; ++i)
        value |= static_cast<std::uint64_t>(bytes_[offset + i]) << (i * 8U);
    return true;
}

bool Ps2Memory::read128(std::uint32_t address, std::uint64_t& low,
                        std::uint64_t& high) const noexcept {
    std::size_t offset = 0;
    if (!translate(address, 16, 16, offset)) return false;
    low = 0;
    high = 0;
    for (unsigned int i = 0; i < 8; ++i) {
        low |= static_cast<std::uint64_t>(bytes_[offset + i]) << (i * 8U);
        high |= static_cast<std::uint64_t>(bytes_[offset + 8U + i]) << (i * 8U);
    }
    return true;
}

bool Ps2Memory::write8(std::uint32_t address, std::uint8_t value) noexcept {
    std::size_t offset = 0;
    if (!translate(address, 1, 1, offset)) return false;
    bytes_[offset] = value;
    return true;
}

bool Ps2Memory::write16(std::uint32_t address, std::uint16_t value) noexcept {
    std::size_t offset = 0;
    if (!translate(address, 2, 2, offset)) return false;
    bytes_[offset] = static_cast<std::uint8_t>(value);
    bytes_[offset + 1] = static_cast<std::uint8_t>(value >> 8U);
    return true;
}

bool Ps2Memory::write32(std::uint32_t address, std::uint32_t value) noexcept {
    std::size_t offset = 0;
    if (!translate(address, 4, 4, offset)) return false;
    for (unsigned int i = 0; i < 4; ++i)
        bytes_[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
    return true;
}

bool Ps2Memory::write64(std::uint32_t address, std::uint64_t value) noexcept {
    std::size_t offset = 0;
    if (!translate(address, 8, 8, offset)) return false;
    for (unsigned int i = 0; i < 8; ++i)
        bytes_[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
    return true;
}

bool Ps2Memory::write128(std::uint32_t address, std::uint64_t low,
                         std::uint64_t high) noexcept {
    std::size_t offset = 0;
    if (!translate(address, 16, 16, offset)) return false;
    for (unsigned int i = 0; i < 8; ++i) {
        bytes_[offset + i] = static_cast<std::uint8_t>(low >> (i * 8U));
        bytes_[offset + 8U + i] = static_cast<std::uint8_t>(high >> (i * 8U));
    }
    return true;
}

} // namespace pcsx360
