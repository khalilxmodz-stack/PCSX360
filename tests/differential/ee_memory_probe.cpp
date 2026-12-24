#include "pcsx360/ee_cpu.hpp"
#include "pcsx360/memory.hpp"

#include <cstdint>
#include <iomanip>
#include <iostream>

namespace {
constexpr std::uint32_t encode_i(std::uint32_t opcode, std::uint16_t immediate) {
    return (opcode << 26U) | (1U << 21U) | (2U << 16U) | immediate;
}
}

int main() {
    std::uint32_t opcode = 0, offset = 0;
    std::uint64_t target_low = 0, target_high = 0;
    std::uint32_t seed = 0;

    while (std::cin >> std::hex >> opcode >> offset >> target_low >> target_high >> seed) {
        pcsx360::Ps2Memory memory(4096U);
        for (std::uint32_t i = 0; i < 64U; ++i) {
            const std::uint8_t byte = static_cast<std::uint8_t>(
                (seed * 37U + i * 19U + (i >> 1U) * 3U) & 0xFFU);
            (void)memory.write8(0x100U + i, byte);
        }

        pcsx360::EeCpu cpu;
        cpu.reset(0U);
        cpu.set_reg(1U, 0x100U);
        cpu.set_reg128(2U, {target_low, target_high});
        (void)memory.write32(0U, encode_i(opcode, static_cast<std::uint16_t>(offset)));

        const pcsx360::EeStepStatus status = cpu.step(memory);
        const pcsx360::U128 result = cpu.reg128(2U);
        std::cout << std::dec << static_cast<unsigned int>(status) << ' '
                  << static_cast<unsigned int>(cpu.last_exception()) << ' '
                  << std::hex << cpu.pc() << ' ' << cpu.cp0(pcsx360::EeCpu::kCp0Epc)
                  << ' ' << cpu.cp0(pcsx360::EeCpu::kCp0BadVAddr) << ' '
                  << std::setw(16) << std::setfill('0') << result.lo << ' '
                  << std::setw(16) << result.hi << ' ';
        for (std::uint32_t i = 0; i < 64U; ++i) {
            std::uint8_t byte = 0;
            (void)memory.read8(0x100U + i, byte);
            std::cout << std::setw(2) << static_cast<unsigned int>(byte);
        }
        std::cout << '\n';
    }
    return std::cin.bad() ? 1 : 0;
}
