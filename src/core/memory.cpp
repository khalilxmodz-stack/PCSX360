#include "pcsx360/memory.hpp"

#include <cstdio>
#include <utility>

namespace pcsx360 {

Ps2Memory::Ps2Memory(std::size_t bytes) : bytes_(bytes, 0) {}


std::size_t Ps2Memory::size() const noexcept {
    return bytes_.size();
}

bool Ps2Memory::load_bios(std::span<const std::uint8_t> image) {
    if (image.empty() || image.size() > kBiosMaxBytes)
        return false;
    bios_.assign(image.begin(), image.end());
    return true;
}

bool Ps2Memory::load_bios_file(const char* path) {
    if (path == nullptr || path[0] == '\\0')
        return false;

    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr)
        return false;

    if (std::fseek(file, 0, SEEK_END) != 0) {
        std::fclose(file);
        return false;
    }
    const long file_size = std::ftell(file);
    if (file_size <= 0 || static_cast<unsigned long>(file_size) > kBiosMaxBytes ||
        std::fseek(file, 0, SEEK_SET) != 0) {
        std::fclose(file);
        return false;
    }

    std::vector<std::uint8_t> image(static_cast<std::size_t>(file_size));
    const std::size_t read = std::fread(image.data(), 1U, image.size(), file);
    std::fclose(file);
    if (read != image.size())
        return false;
    return load_bios(image);
}

void Ps2Memory::clear_bios() noexcept {
    bios_.clear();
}

bool Ps2Memory::bios_loaded() const noexcept {
    return !bios_.empty();
}

std::size_t Ps2Memory::bios_size() const noexcept {
    return bios_.size();
}

bool Ps2Memory::is_bios_aperture(std::uint32_t address) noexcept {
    const std::uint32_t physical = address & kPhysicalAddressMask;
    return physical >= kBiosPhysicalBase &&
           physical - kBiosPhysicalBase < kBiosMaxBytes;
}

bool Ps2Memory::translate_bios(std::uint32_t address, std::size_t width,
                               std::size_t alignment, std::size_t& offset) const noexcept {
    if (bios_.empty() || width == 0U || alignment == 0U ||
        (address & static_cast<std::uint32_t>(alignment - 1U)) != 0U)
        return false;

    const std::uint32_t physical = address & kPhysicalAddressMask;
    if (physical < kBiosPhysicalBase)
        return false;
    const std::size_t candidate = static_cast<std::size_t>(physical - kBiosPhysicalBase);
    if (candidate > bios_.size() || width > bios_.size() - candidate)
        return false;
    offset = candidate;
    return true;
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
    if (is_bios_aperture(address)) {
        if (!translate_bios(address, 1, 1, offset)) return false;
        value = bios_[offset];
        return true;
    }
    if (!translate(address, 1, 1, offset)) return false;
    value = bytes_[offset];
    return true;
}

bool Ps2Memory::read16(std::uint32_t address, std::uint16_t& value) const noexcept {
    std::size_t offset = 0;
    if (is_bios_aperture(address)) {
        if (!translate_bios(address, 2, 2, offset)) return false;
        value = static_cast<std::uint16_t>(bios_[offset]) |
                static_cast<std::uint16_t>(static_cast<std::uint16_t>(bios_[offset + 1]) << 8U);
        return true;
    }
    if (!translate(address, 2, 2, offset)) return false;
    value = static_cast<std::uint16_t>(bytes_[offset]) |
            static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes_[offset + 1]) << 8U);
    return true;
}

bool Ps2Memory::read32(std::uint32_t address, std::uint32_t& value) const noexcept {
    std::size_t offset = 0;
    if (is_bios_aperture(address)) {
        if (!translate_bios(address, 4, 4, offset)) return false;
        value = static_cast<std::uint32_t>(bios_[offset]) |
                (static_cast<std::uint32_t>(bios_[offset + 1]) << 8U) |
                (static_cast<std::uint32_t>(bios_[offset + 2]) << 16U) |
                (static_cast<std::uint32_t>(bios_[offset + 3]) << 24U);
        return true;
    }
    if (!translate(address, 4, 4, offset)) return false;
    value = static_cast<std::uint32_t>(bytes_[offset]) |
            (static_cast<std::uint32_t>(bytes_[offset + 1]) << 8U) |
            (static_cast<std::uint32_t>(bytes_[offset + 2]) << 16U) |
            (static_cast<std::uint32_t>(bytes_[offset + 3]) << 24U);
    return true;
}

bool Ps2Memory::read64(std::uint32_t address, std::uint64_t& value) const noexcept {
    std::size_t offset = 0;
    if (is_bios_aperture(address)) {
        if (!translate_bios(address, 8, 8, offset)) return false;
        value = 0;
        for (unsigned int i = 0; i < 8; ++i)
            value |= static_cast<std::uint64_t>(bios_[offset + i]) << (i * 8U);
        return true;
    }
    if (!translate(address, 8, 8, offset)) return false;
    value = 0;
    for (unsigned int i = 0; i < 8; ++i)
        value |= static_cast<std::uint64_t>(bytes_[offset + i]) << (i * 8U);
    return true;
}

bool Ps2Memory::read128(std::uint32_t address, std::uint64_t& low,
                        std::uint64_t& high) const noexcept {
    std::size_t offset = 0;
    if (is_bios_aperture(address)) {
        if (!translate_bios(address, 16, 16, offset)) return false;
        low = 0;
        high = 0;
        for (unsigned int i = 0; i < 8; ++i) {
            low |= static_cast<std::uint64_t>(bios_[offset + i]) << (i * 8U);
            high |= static_cast<std::uint64_t>(bios_[offset + 8U + i]) << (i * 8U);
        }
        return true;
    }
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
    if (is_bios_aperture(address)) return false;
    std::size_t offset = 0;
    if (!translate(address, 1, 1, offset)) return false;
    bytes_[offset] = value;
    return true;
}

bool Ps2Memory::write16(std::uint32_t address, std::uint16_t value) noexcept {
    if (is_bios_aperture(address)) return false;
    std::size_t offset = 0;
    if (!translate(address, 2, 2, offset)) return false;
    bytes_[offset] = static_cast<std::uint8_t>(value);
    bytes_[offset + 1] = static_cast<std::uint8_t>(value >> 8U);
    return true;
}

bool Ps2Memory::write32(std::uint32_t address, std::uint32_t value) noexcept {
    if (is_bios_aperture(address)) return false;
    std::size_t offset = 0;
    if (!translate(address, 4, 4, offset)) return false;
    for (unsigned int i = 0; i < 4; ++i)
        bytes_[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
    return true;
}

bool Ps2Memory::write64(std::uint32_t address, std::uint64_t value) noexcept {
    if (is_bios_aperture(address)) return false;
    std::size_t offset = 0;
    if (!translate(address, 8, 8, offset)) return false;
    for (unsigned int i = 0; i < 8; ++i)
        bytes_[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
    return true;
}

bool Ps2Memory::write128(std::uint32_t address, std::uint64_t low,
                         std::uint64_t high) noexcept {
    if (is_bios_aperture(address)) return false;
    std::size_t offset = 0;
    if (!translate(address, 16, 16, offset)) return false;
    for (unsigned int i = 0; i < 8; ++i) {
        bytes_[offset + i] = static_cast<std::uint8_t>(low >> (i * 8U));
        bytes_[offset + 8U + i] = static_cast<std::uint8_t>(high >> (i * 8U));
    }
    return true;
}

} // namespace pcsx360
