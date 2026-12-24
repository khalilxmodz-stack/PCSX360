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

} // namespace

int main() {
    std::uint32_t outer = 0;
    std::uint32_t sub = 0;
    std::uint64_t rs_low = 0, rs_high = 0, rt_low = 0, rt_high = 0;
    std::uint64_t hi_low = 0, hi_high = 0, lo_low = 0, lo_high = 0;

    // One row seeds both 128-bit HI/LO values before running one MMI operation.
    while (std::cin >> std::hex >> outer >> sub
                    >> rs_low >> rs_high >> rt_low >> rt_high
                    >> hi_low >> hi_high >> lo_low >> lo_high) {
        pcsx360::Ps2Memory memory(4096U);
        pcsx360::EeCpu cpu;
        cpu.reset(0U);

        cpu.set_reg128(1U, {rs_low, rs_high});
        cpu.set_reg128(2U, {rt_low, rt_high});
        cpu.set_reg128(3U, {0xAABBCCDDEEFF0011ULL, 0x2233445566778899ULL});
        cpu.set_reg128(4U, {hi_low, hi_high});
        cpu.set_reg128(5U, {lo_low, lo_high});

        // PMTHI r4; PMTLO r5; the tested instruction follows.
        (void)memory.write32(0U, encode_mmi(4U, 0U, 0U, 8U, 0x29U));
        (void)memory.write32(4U, encode_mmi(5U, 0U, 0U, 9U, 0x29U));
        const std::uint32_t instruction = encode_mmi(1U, 2U, 3U, sub, outer);
        (void)memory.write32(8U, instruction);

        (void)cpu.step(memory);
        (void)cpu.step(memory);
        const pcsx360::EeStepStatus status = cpu.step(memory);

        const pcsx360::U128 result = cpu.reg128(3U);
        const pcsx360::U128 hi = cpu.hi128();
        const pcsx360::U128 lo = cpu.lo128();
        std::cout << std::dec << static_cast<unsigned int>(status) << ' '
                  << std::hex << outer << ' ' << sub << ' ' << instruction << ' '
                  << cpu.pc() << ' '
                  << std::dec << static_cast<unsigned int>(cpu.last_exception()) << ' '
                  << std::hex << std::setw(16) << std::setfill('0') << result.lo << ' '
                  << std::setw(16) << result.hi << ' '
                  << std::setw(16) << hi.lo << ' '
                  << std::setw(16) << hi.hi << ' '
                  << std::setw(16) << lo.lo << ' '
                  << std::setw(16) << lo.hi << '\n';
    }
    return std::cin.bad() ? 1 : 0;
}
