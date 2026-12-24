#include "pcsx360/ee_cpu.hpp"
#include "pcsx360/memory.hpp"

#include <cstdint>
#include <iomanip>
#include <iostream>

namespace {

constexpr std::uint32_t mtc0(std::uint32_t rt, std::uint32_t rd) {
    return (0x10U << 26U) | (4U << 21U) | (rt << 16U) | (rd << 11U);
}

} // namespace

int main() {
    std::uint32_t page_mask = 0, entry_hi = 0, entry_lo0 = 0, entry_lo1 = 0, probe_hi = 0;
    while (std::cin >> std::hex >> page_mask >> entry_hi >> entry_lo0 >> entry_lo1 >> probe_hi) {
        pcsx360::Ps2Memory memory(4096U);
        pcsx360::EeCpu cpu;
        cpu.reset_for_guest_boot(0x80000000U);
        cpu.set_reg(1U, page_mask);
        cpu.set_reg(2U, entry_hi);
        cpu.set_reg(3U, entry_lo0);
        cpu.set_reg(4U, entry_lo1);
        cpu.set_reg(5U, 0U);
        cpu.set_reg(6U, probe_hi);

        const std::uint32_t program[] = {
            mtc0(1U, 5U),  // PageMask
            mtc0(2U, 10U), // EntryHi
            mtc0(3U, 2U),  // EntryLo0
            mtc0(4U, 3U),  // EntryLo1
            mtc0(5U, 0U),  // Index = 0
            0x42000002U,   // TLBWI
            mtc0(0U, 5U),  // Clear PageMask
            mtc0(0U, 10U), // Clear EntryHi
            mtc0(0U, 2U),  // Clear EntryLo0
            mtc0(0U, 3U),  // Clear EntryLo1
            0x42000001U,   // TLBR
            (0x10U << 26U) | (7U << 16U) | (5U << 11U),  // MFC0 r7, PageMask
            (0x10U << 26U) | (8U << 16U) | (10U << 11U), // MFC0 r8, EntryHi
            (0x10U << 26U) | (9U << 16U) | (2U << 11U),  // MFC0 r9, EntryLo0
            (0x10U << 26U) | (10U << 16U) | (3U << 11U), // MFC0 r10, EntryLo1
            mtc0(6U, 10U), // Set lookup key after preserving TLBR readback
            0x42000008U    // TLBP
        };
        for (std::uint32_t i = 0; i < sizeof(program) / sizeof(program[0]); ++i)
            (void)memory.write32(i * 4U, program[i]);

        const pcsx360::EeRunResult result = cpu.run(memory, sizeof(program) / sizeof(program[0]));
        std::cout << std::dec << static_cast<unsigned int>(result.status) << ' '
                  << std::hex << static_cast<std::uint32_t>(cpu.reg(7U)) << ' '
                  << static_cast<std::uint32_t>(cpu.reg(8U)) << ' '
                  << static_cast<std::uint32_t>(cpu.reg(9U)) << ' '
                  << static_cast<std::uint32_t>(cpu.reg(10U)) << ' '
                  << cpu.cp0(0U) << '\n';
    }
    return std::cin.bad() ? 1 : 0;
}
