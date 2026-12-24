#include "pcsx360/ee_cpu.hpp"
#include "pcsx360/memory.hpp"

#include <cstdint>
#include <iomanip>
#include <iostream>

namespace {

constexpr std::uint32_t encode_r(std::uint32_t rs, std::uint32_t rt,
                                 std::uint32_t rd, std::uint32_t sa,
                                 std::uint32_t function) {
    return (rs << 21U) | (rt << 16U) | (rd << 11U) | (sa << 6U) | function;
}

} // namespace

int main() {
    std::uint32_t instruction = 0;
    std::uint64_t rs_value = 0, rt_value = 0, hi_seed = 0, lo_seed = 0;

    while (std::cin >> std::hex >> instruction >> rs_value >> rt_value >> hi_seed >> lo_seed) {
        pcsx360::Ps2Memory memory(4096U);
        pcsx360::EeCpu cpu;
        cpu.reset(0U);
        cpu.set_reg(1U, rs_value);
        cpu.set_reg(2U, rt_value);
        cpu.set_reg128(3U, {0xAABBCCDDEEFF0011ULL, 0x2233445566778899ULL});
        cpu.set_reg(4U, hi_seed);
        cpu.set_reg(5U, lo_seed);

        // Seed HI and LO so MFHI/MFLO and multiply/divide behavior can be checked.
        (void)memory.write32(0U, encode_r(4U, 0U, 0U, 0U, 0x11U)); // MTHI r4
        (void)memory.write32(4U, encode_r(5U, 0U, 0U, 0U, 0x13U)); // MTLO r5
        (void)memory.write32(8U, instruction);

        (void)cpu.step(memory);
        (void)cpu.step(memory);
        const pcsx360::EeStepStatus status = cpu.step(memory);
        const pcsx360::U128 rd = cpu.reg128(3U);
        const pcsx360::U128 hi = cpu.hi128();
        const pcsx360::U128 lo = cpu.lo128();

        std::cout << std::dec << static_cast<unsigned int>(status) << ' '
                  << std::hex << instruction << ' ' << cpu.pc() << ' '
                  << cpu.cp0(pcsx360::EeCpu::kCp0Cause) << ' '
                  << cpu.cp0(pcsx360::EeCpu::kCp0Epc) << ' '
                  << std::setw(16) << std::setfill('0') << rd.lo << ' '
                  << std::setw(16) << rd.hi << ' '
                  << std::setw(16) << hi.lo << ' '
                  << std::setw(16) << hi.hi << ' '
                  << std::setw(16) << lo.lo << ' '
                  << std::setw(16) << lo.hi << '\n';
    }

    return std::cin.bad() ? 1 : 0;
}
