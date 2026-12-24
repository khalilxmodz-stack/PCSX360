#include "pcsx360/ee_cpu.hpp"
#include "pcsx360/memory.hpp"

#include <cstdint>
#include <iomanip>
#include <iostream>

namespace {

constexpr std::uint32_t encode_i(std::uint32_t opcode, std::uint32_t rs,
                                 std::uint32_t rt, std::uint16_t immediate) {
    return (opcode << 26U) | (rs << 21U) | (rt << 16U) | immediate;
}

constexpr std::uint32_t addiu(std::uint32_t rt, std::uint16_t immediate) {
    return encode_i(0x09U, 0U, rt, immediate);
}

} // namespace

int main() {
    std::uint32_t instruction = 0;
    std::uint64_t rs_value = 0, rt_value = 0;

    while (std::cin >> std::hex >> instruction >> rs_value >> rt_value) {
        pcsx360::Ps2Memory memory(4096U);
        pcsx360::EeCpu cpu;
        cpu.reset(0U);
        cpu.set_reg(1U, rs_value);
        cpu.set_reg(2U, rt_value);
        cpu.set_reg(31U, 0xCAFEBABEDEADBEEFULL);

        (void)memory.write32(0U, instruction);
        (void)memory.write32(4U, addiu(3U, 55U)); // architectural delay-slot instruction
        (void)memory.write32(8U, addiu(4U, 66U)); // fall-through instruction
        (void)memory.write32(20U, addiu(5U, 77U)); // branch/jump target

        const pcsx360::EeStepStatus first = cpu.step(memory);
        const std::uint32_t pc_after_branch = cpu.pc();
        const pcsx360::EeStepStatus second = cpu.step(memory);
        const std::uint32_t pc_after_delay = cpu.pc();

        std::cout << std::dec << static_cast<unsigned int>(first) << ' '
                  << static_cast<unsigned int>(second) << ' '
                  << std::hex << pc_after_branch << ' ' << pc_after_delay << ' '
                  << std::setw(16) << std::setfill('0') << cpu.reg(3U) << ' '
                  << std::setw(16) << cpu.reg(4U) << ' '
                  << std::setw(16) << cpu.reg(31U) << '\n';
    }

    return std::cin.bad() ? 1 : 0;
}
