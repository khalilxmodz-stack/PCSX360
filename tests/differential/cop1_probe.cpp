#include "pcsx360/ee_cpu.hpp"
#include "pcsx360/memory.hpp"

#include <cstdint>
#include <iomanip>
#include <iostream>

namespace {

constexpr std::uint32_t cop1_move(std::uint32_t fmt, std::uint32_t rt, std::uint32_t fs) {
    return (0x11U << 26U) | (fmt << 21U) | (rt << 16U) | (fs << 11U);
}

constexpr std::uint32_t cop1_operation(std::uint32_t fd, std::uint32_t fs,
                                       std::uint32_t ft, std::uint32_t function) {
    return (0x11U << 26U) | (16U << 21U) | (ft << 16U) |
           (fs << 11U) | (fd << 6U) | function;
}

} // namespace

int main() {
    std::uint32_t function = 0, fs_bits = 0, ft_bits = 0, fcr31 = 0, control_fs = 0;
    while (std::cin >> std::hex >> function >> fs_bits >> ft_bits >> fcr31 >> control_fs) {
        pcsx360::Ps2Memory memory(4096U);
        pcsx360::EeCpu cpu;
        cpu.reset_for_guest_boot(0x80000000U);
        cpu.set_reg(1U, fs_bits);
        cpu.set_reg(2U, ft_bits);
        cpu.set_reg(3U, fcr31);

        const std::uint32_t program[] = {
            cop1_move(4U, 1U, 1U),              // MTC1 r1, f1
            cop1_move(4U, 2U, 2U),              // MTC1 r2, f2
            cop1_move(6U, 3U, 31U),             // CTC1 r3, FCR31
            cop1_operation(3U, 1U, 2U, function),// COP1.S fd=f3, fs=f1, ft=f2
            cop1_move(2U, 4U, control_fs)       // CFC1 r4, control_fs
        };
        for (std::uint32_t i = 0; i < sizeof(program) / sizeof(program[0]); ++i)
            (void)memory.write32(i * 4U, program[i]);

        const pcsx360::EeRunResult result = cpu.run(memory, sizeof(program) / sizeof(program[0]));
        std::cout << std::dec << static_cast<unsigned int>(result.status) << ' '
                  << std::hex << cpu.fpr(3U) << ' '
                  << cpu.fcr31() << ' '
                  << cpu.reg(4U) << ' '
                  << cpu.pc() << '\n';
    }
    return std::cin.bad() ? 1 : 0;
}
