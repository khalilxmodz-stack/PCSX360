#include "pcsx360/ee_cpu.hpp"
#include "pcsx360/memory.hpp"

#include <cstdint>
#include <iostream>
#include <string_view>

namespace {

int failures = 0;

void check(bool condition, std::string_view label) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

std::uint32_t encode_i(std::uint32_t opcode, std::uint32_t rs,
                       std::uint32_t rt, std::uint16_t immediate) {
    return (opcode << 26U) | (rs << 21U) | (rt << 16U) | immediate;
}

std::uint32_t encode_r(std::uint32_t rs, std::uint32_t rt,
                       std::uint32_t rd, std::uint32_t function) {
    return (rs << 21U) | (rt << 16U) | (rd << 11U) | function;
}

void test_memory_endianness_and_aliases() {
    pcsx360::Ps2Memory memory(1024U);
    check(memory.write32(0x20U, 0x78563412U), "write32 succeeds");
    std::uint32_t value32 = 0;
    check(memory.read32(0x20U, value32) && value32 == 0x78563412U,
          "memory is little-endian");
    check(memory.read32(0x80000020U, value32) && value32 == 0x78563412U,
          "cached kseg alias maps to physical RAM");
    check(memory.read32(0xA0000020U, value32) && value32 == 0x78563412U,
          "uncached kseg alias maps to physical RAM");
    check(!memory.read32(0x21U, value32), "unaligned word read is rejected");
    check(!memory.read64(0x3CU, *reinterpret_cast<std::uint64_t*>(&value32)),
          "64-bit read beyond configured RAM is rejected");
}

void test_integer_execution() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    (void)memory.write32(0U, encode_i(0x09U, 0U, 1U, 41U));        // addiu r1, r0, 41
    (void)memory.write32(4U, encode_i(0x09U, 1U, 2U, 1U));        // addiu r2, r1, 1
    (void)memory.write32(8U, encode_i(0x0DU, 2U, 3U, 0x00FFU));   // ori r3, r2, 255
    (void)memory.write32(12U, 0x0000000DU);                       // break

    const auto result = cpu.run(memory, 10U);
    check(result.status == pcsx360::EeStepStatus::Halted, "BREAK halts the EE interpreter");
    check(cpu.reg(1U) == 41U && cpu.reg(2U) == 42U, "ADDIU arithmetic works");
    check(cpu.reg(3U) == 255U, "ORI immediate works");
    check(cpu.reg(0U) == 0U, "GPR zero remains immutable");
}

void test_branch_delay_slot() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    (void)memory.write32(0U, encode_i(0x04U, 0U, 0U, 2U));       // beq r0, r0, +2
    (void)memory.write32(4U, encode_i(0x09U, 0U, 1U, 7U));       // delay slot: addiu r1, r0, 7
    (void)memory.write32(8U, encode_i(0x09U, 0U, 2U, 99U));      // skipped
    (void)memory.write32(12U, encode_i(0x09U, 0U, 3U, 11U));     // target: addiu r3, r0, 11
    (void)memory.write32(16U, 0x0000000DU);                      // break

    const auto result = cpu.run(memory, 10U);
    check(result.status == pcsx360::EeStepStatus::Halted, "branch program halts");
    check(cpu.reg(1U) == 7U, "branch delay slot executes");
    check(cpu.reg(2U) == 0U, "instruction after delay slot is skipped");
    check(cpu.reg(3U) == 11U, "branch target executes");
}

void test_load_store() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    (void)memory.write32(0U, encode_i(0x09U, 0U, 1U, 0x100U));   // addiu r1, r0, 0x100
    (void)memory.write32(4U, encode_i(0x09U, 0U, 2U, 0x1234U));  // addiu r2, r0, 0x1234
    (void)memory.write32(8U, encode_i(0x2BU, 1U, 2U, 0U));       // sw r2, 0(r1)
    (void)memory.write32(12U, encode_i(0x23U, 1U, 3U, 0U));      // lw r3, 0(r1)
    (void)memory.write32(16U, 0x0000000DU);

    const auto result = cpu.run(memory, 10U);
    check(result.status == pcsx360::EeStepStatus::Halted, "load/store program halts");
    check(cpu.reg(3U) == 0x1234U, "SW/LW round-trip succeeds");
}

} // namespace

int main() {
    test_memory_endianness_and_aliases();
    test_integer_execution();
    test_branch_delay_slot();
    test_load_store();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }
    std::cout << "PCSX360 core tests passed\n";
    return 0;
}
