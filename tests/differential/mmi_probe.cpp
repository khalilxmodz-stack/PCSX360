#include "pcsx360/ee_cpu.hpp"
#include "pcsx360/memory.hpp"

#include <cstdint>
#include <iomanip>
#include <iostream>

namespace {

constexpr std::uint32_t encode_mmi(std::uint32_t rs, std::uint32_t rt,
                                   std::uint32_t rd, std::uint32_t sub,
                                   std::uint32_t outer) {
    return (0x1CU << 26U) | (rs << 21U) | (rt << 16U) |
           (rd << 11U) | (sub << 6U) | outer;
}

constexpr std::uint32_t encode_r(std::uint32_t rs, std::uint32_t function) {
    return (rs << 21U) | function;
}

} // namespace

int main() {
    std::uint32_t outer = 0;
    std::uint32_t sub = 0;
    std::uint64_t rs_low = 0, rs_high = 0, rt_low = 0, rt_high = 0;
    std::uint32_t shift_amount = 0;

    while (std::cin >> std::hex >> outer >> sub >> rs_low >> rs_high >> rt_low >> rt_high >> shift_amount) {
        pcsx360::Ps2Memory memory(4096U);
        pcsx360::EeCpu cpu;
        cpu.reset(0U);
        cpu.set_reg128(1U, {rs_low, rs_high});
        cpu.set_reg128(2U, {rt_low, rt_high});
        cpu.set_reg(6U, shift_amount);
        const std::uint32_t instruction = encode_mmi(1U, 2U, 3U, sub, outer);
        (void)memory.write32(0U, encode_r(6U, 0x29U)); // MTSA r6
        (void)memory.write32(4U, instruction);

        (void)cpu.step(memory);
        const pcsx360::EeStepStatus status = cpu.step(memory);
        const pcsx360::U128 result = cpu.reg128(3U);
        std::cout << std::dec << static_cast<unsigned int>(status) << ' '
                  << std::hex << outer << ' ' << sub << ' ' << instruction << ' '
                  << cpu.pc() << ' '
                  << std::dec << static_cast<unsigned int>(cpu.last_exception()) << ' '
                  << std::hex << std::setw(16) << std::setfill('0') << result.lo << ' '
                  << std::setw(16) << result.hi << '\n';
    }
    return std::cin.bad() ? 1 : 0;
}
