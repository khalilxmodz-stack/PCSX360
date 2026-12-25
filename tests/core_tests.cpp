#include "pcsx360/ee_cpu.hpp"
#include "pcsx360/gif.hpp"
#include "pcsx360/gs_memory.hpp"
#include "pcsx360/memory.hpp"
#include "pcsx360/vu.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <string_view>
#include <utility>
#include <vector>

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
                       std::uint32_t rd, std::uint32_t function,
                       std::uint32_t shift = 0) {
    return (rs << 21U) | (rt << 16U) | (rd << 11U) | (shift << 6U) | function;
}

std::uint32_t encode_mmi(std::uint32_t rs, std::uint32_t rt,
                         std::uint32_t rd, std::uint32_t sub,
                         std::uint32_t outer) {
    return (0x1CU << 26U) | (rs << 21U) | (rt << 16U) |
           (rd << 11U) | (sub << 6U) | outer;
}

std::uint32_t encode_cop0(std::uint32_t move, std::uint32_t rt, std::uint32_t rd) {
    return (0x10U << 26U) | (move << 21U) | (rt << 16U) | (rd << 11U);
}

std::uint32_t encode_cop1_move(std::uint32_t move, std::uint32_t rt, std::uint32_t fs) {
    return (0x11U << 26U) | (move << 21U) | (rt << 16U) | (fs << 11U);
}

std::uint32_t encode_add_s(std::uint32_t fd, std::uint32_t fs, std::uint32_t ft) {
    return (0x11U << 26U) | (16U << 21U) | (ft << 16U) |
           (fs << 11U) | (fd << 6U);
}

std::uint32_t encode_cop1_operation(std::uint32_t fd, std::uint32_t fs,
                                       std::uint32_t ft, std::uint32_t function) {
    return (0x11U << 26U) | (16U << 21U) | (ft << 16U) |
           (fs << 11U) | (fd << 6U) | function;
}

std::uint32_t encode_cop1_convert(std::uint32_t fd, std::uint32_t fs,
                                 std::uint32_t function) {
    return (0x11U << 26U) | (16U << 21U) | (fs << 11U) |
           (fd << 6U) | function;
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

    check(memory.write128(0x40U, 0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL),
          "write128 succeeds");
    std::uint64_t low = 0, high = 0;
    check(memory.read128(0x40U, low, high) &&
          low == 0x0123456789ABCDEFULL && high == 0xFEDCBA9876543210ULL,
          "128-bit memory round-trip preserves both halves");
    check(!memory.read128(0x44U, low, high), "unaligned 128-bit read is rejected");
    check(!memory.read64(0x400U, low), "64-bit read beyond configured RAM is rejected");
}

void test_128bit_gprs_and_scalar_write_preservation() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg128(1U, {5U, 0x1111222233334444ULL});
    cpu.set_reg128(2U, {7U, 0x5555666677778888ULL});
    cpu.set_reg128(3U, {0U, 0xAABBCCDDEEFF0011ULL});
    (void)memory.write32(0U, encode_r(1U, 2U, 3U, 0x2DU)); // DADDU r3,r1,r2

    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed, "DADDU executes");
    check(cpu.reg128(3U).lo == 12U, "DADDU updates the low 64-bit lane");
    check(cpu.reg128(3U).hi == 0xAABBCCDDEEFF0011ULL,
          "scalar EE operations do not destroy the upper 64-bit lane");
    check(cpu.reg128(1U).hi == 0x1111222233334444ULL,
          "GPR upper halves are independently addressable");
    check(cpu.reg128(0U) == pcsx360::U128{}, "128-bit GPR zero remains immutable");
}

void test_integer_execution_and_delay_slot() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    (void)memory.write32(0U, encode_i(0x09U, 0U, 1U, 41U));       // addiu r1,r0,41
    (void)memory.write32(4U, encode_i(0x09U, 1U, 2U, 1U));        // addiu r2,r1,1
    (void)memory.write32(8U, encode_i(0x04U, 0U, 0U, 2U));        // beq r0,r0,+2
    (void)memory.write32(12U, encode_i(0x09U, 0U, 3U, 7U));       // delay slot
    (void)memory.write32(16U, encode_i(0x09U, 0U, 4U, 99U));      // skipped
    (void)memory.write32(20U, encode_i(0x09U, 0U, 5U, 11U));      // branch target
    (void)memory.write32(24U, 0x0000000DU);                        // BREAK -> exception

    auto result = cpu.run(memory, 5U);
    check(result.status == pcsx360::EeStepStatus::Executed && result.instructions == 5U,
          "run respects a finite instruction budget");
    check(cpu.reg(1U) == 41U && cpu.reg(2U) == 42U, "ADDIU arithmetic works");
    check(cpu.reg(3U) == 7U, "branch delay slot executes");
    check(cpu.reg(4U) == 0U, "instruction after delay slot is skipped");
    check(cpu.reg(5U) == 11U, "branch target executes");
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised,
          "BREAK raises a MIPS breakpoint exception instead of acting as a fake halt");
    check(cpu.last_exception() == pcsx360::EeExceptionCode::Breakpoint,
          "BREAK reports the breakpoint exception code");
}

void test_load_store() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    (void)memory.write32(0U, encode_i(0x09U, 0U, 1U, 0x100U));   // addiu r1,r0,0x100
    (void)memory.write32(4U, encode_i(0x09U, 0U, 2U, 0x1234U));  // addiu r2,r0,0x1234
    (void)memory.write32(8U, encode_i(0x2BU, 1U, 2U, 0U));       // sw r2,0(r1)
    (void)memory.write32(12U, encode_i(0x23U, 1U, 3U, 0U));      // lw r3,0(r1)
    (void)memory.write128(0x110U, 0x1020304050607080ULL, 0x90A0B0C0D0E0F000ULL);
    (void)memory.write32(16U, encode_i(0x1EU, 1U, 4U, 0x10U));   // lq r4,0x10(r1)
    (void)memory.write32(20U, encode_i(0x1FU, 1U, 4U, 0x20U));   // sq r4,0x20(r1)
    const auto result = cpu.run(memory, 6U);
    std::uint32_t value = 0;
    std::uint64_t low = 0, high = 0;
    check(result.instructions == 6U, "load/store test executes expected instructions");
    check(memory.read32(0x100U, value) && value == 0x1234U, "SW stores a word");
    check(cpu.reg(3U) == 0x1234U, "LW loads and sign-extends a word");
    check(memory.read128(0x120U, low, high) &&
          low == 0x1020304050607080ULL && high == 0x90A0B0C0D0E0F000ULL,
          "SQ stores the full 128-bit register");
}

void test_hi_lo_multiply_divide_and_banks() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, static_cast<std::uint64_t>(static_cast<std::int64_t>(-7)));
    cpu.set_reg(2U, 3U);
    (void)memory.write32(0U, encode_r(1U, 2U, 0U, 0x18U)); // MULT
    (void)memory.write32(4U, encode_r(0U, 0U, 3U, 0x12U)); // MFLO r3
    check(cpu.run(memory, 2U).instructions == 2U, "MULT and MFLO execute");
    check(cpu.lo() == 0xFFFFFFFFFFFFFFEBULL, "MULT writes signed low product to LO");
    check(cpu.hi() == 0xFFFFFFFFFFFFFFFFULL, "MULT writes signed high product to HI");
    check(cpu.reg(3U) == cpu.lo(), "MFLO copies the LO bank");

    cpu.reset(0U);
    cpu.set_reg(1U, 17U);
    cpu.set_reg(2U, 5U);
    (void)memory.write32(0U, encode_r(1U, 2U, 0U, 0x1AU)); // DIV
    (void)cpu.step(memory);
    check(cpu.lo() == 3U && cpu.hi() == 2U, "DIV writes quotient to LO and remainder to HI");

    cpu.reset(0U);
    cpu.set_reg128(1U, {0x0000000300000007ULL, 0xCAFEBABE12345678ULL});
    (void)memory.write32(0U, encode_mmi(1U, 0U, 0U, 0U, 0x11U)); // MTHI1
    (void)cpu.step(memory);
    check(cpu.hi128().hi == 0x0000000300000007ULL,
          "MTHI1 updates the independent upper HI accumulator bank");
}

void test_mmi_packed_word_operations() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg128(1U, {0x0000000200000001ULL, 0x7FFFFFFF00000005ULL});
    cpu.set_reg128(2U, {0x0000000A00000003ULL, 0x0000000100000006ULL});
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 0U, 0x08U)); // PADDW
    (void)cpu.step(memory);
    const auto sum = cpu.reg128(3U);
    check(static_cast<std::uint32_t>(sum.lo) == 4U, "PADDW adds word lane 0");
    check(static_cast<std::uint32_t>(sum.lo >> 32U) == 12U, "PADDW adds word lane 1");
    check(static_cast<std::uint32_t>(sum.hi) == 11U, "PADDW adds word lane 2");
    check(static_cast<std::uint32_t>(sum.hi >> 32U) == 0x80000000U,
          "PADDW wraps word lane 3 at 32 bits");

    cpu.reset(0U);
    cpu.set_reg128(1U, {9ULL | (9ULL << 32U), 0U});
    cpu.set_reg128(2U, {3ULL | (7ULL << 32U), 0U});
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 2U, 0x08U)); // PCGTW
    (void)cpu.step(memory);
    check(static_cast<std::uint32_t>(cpu.reg128(3U).lo) == 0xFFFFFFFFU,
          "PCGTW emits an all-ones mask for true lane 0");
    check(static_cast<std::uint32_t>(cpu.reg128(3U).lo >> 32U) == 0xFFFFFFFFU,
          "PCGTW emits an all-ones mask for true lane 1");
}

void test_mmi_table_coverage_against_pcsx2_layout() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    const auto check_instruction = [&](std::uint32_t outer, std::uint32_t sub,
                                       std::string_view label) {
        cpu.reset(0U);
        cpu.set_reg128(1U, {0xFEDCBA9876543210ULL, 0x0123456789ABCDEFULL});
        cpu.set_reg128(2U, {0x1111222233334444ULL, 0x5555666677778888ULL});
        (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, sub, outer));
        check(cpu.step(memory) == pcsx360::EeStepStatus::Executed, label);
    };

    constexpr std::array<std::uint32_t, 25> mmi0 = {
        0,1,2,3,4,5,6,7,8,9,10,16,17,18,19,20,21,22,23,24,25,26,27,30,31
    };
    constexpr std::array<std::uint32_t, 18> mmi1 = {
        1,2,3,4,5,6,7,10,16,17,18,20,21,22,24,25,26,27
    };
    constexpr std::array<std::uint32_t, 22> mmi2 = {
        0,2,3,4,8,9,10,12,13,14,16,17,18,19,20,21,26,27,28,29,30,31
    };
    constexpr std::array<std::uint32_t, 13> mmi3 = {
        0,3,8,9,10,12,13,14,18,19,26,27,30
    };

    for (auto sub : mmi0) check_instruction(0x08U, sub, "MMI0 table entry executes");
    for (auto sub : mmi1) check_instruction(0x28U, sub, "MMI1 table entry executes");
    for (auto sub : mmi2) check_instruction(0x09U, sub, "MMI2 table entry executes");
    for (auto sub : mmi3) check_instruction(0x29U, sub, "MMI3 table entry executes");

    constexpr std::array<std::uint32_t, 25> primary = {
        0x00,0x01,0x04,0x08,0x09,0x10,0x11,0x12,0x13,0x18,0x19,0x1A,0x1B,
        0x20,0x21,0x29,0x30,0x31,0x34,0x36,0x37,0x3C,0x3E,0x3F
    };
    for (auto outer : primary) check_instruction(outer, 0U, "primary MMI opcode-table entry executes");

    cpu.reset(0U);
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 11U, 0x08U));
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::ReservedInstruction,
          "reserved MMI0 table slot raises Reserved Instruction");
}

void test_mmi_semantics_and_lane_order() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg128(1U, {0xFFFFFFFF00000001ULL, 0x0000000000000000ULL});
    cpu.set_reg128(2U, {0x0000000100000002ULL, 0x0000000000000000ULL});
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 16U, 0x28U)); // PADDUW
    (void)cpu.step(memory);
    check(static_cast<std::uint32_t>(cpu.reg128(3U).lo) == 3U,
          "PADDUW adds the low word");
    check(static_cast<std::uint32_t>(cpu.reg128(3U).lo >> 32U) == 0xFFFFFFFFU,
          "PADDUW saturates overflowing unsigned word lanes");

    cpu.reset(0U);
    cpu.set_reg128(1U, {0x0001000200030004ULL, 0x0005000600070008ULL});
    cpu.set_reg128(2U, {0x0002000300040005ULL, 0x0006000700080009ULL});
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 21U, 0x28U)); // PSUBUH
    (void)cpu.step(memory);
    check(static_cast<std::uint16_t>(cpu.reg128(3U).lo) == 0U,
          "PSUBUH clamps unsigned halfword underflow to zero");
    check(static_cast<std::uint16_t>(cpu.reg128(3U).lo >> 16U) == 0U,
          "PSUBUH clamps each lane independently");

    cpu.reset(0U);
    cpu.set_reg128(1U, {0x0706050403020100ULL, 0x0F0E0D0C0B0A0908ULL});
    cpu.set_reg128(2U, {0x1716151413121110ULL, 0x1F1E1D1C1B1A1918ULL});
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 26U, 0x28U)); // PEXTUB
    (void)cpu.step(memory);
    check(cpu.reg128(3U) == pcsx360::U128{0x0B1B0A1A09190818ULL, 0x0F1F0E1E0D1D0C1CULL},
          "PEXTUB interleaves source bytes 8 through 15 in the architectural order");

    cpu.reset(0U);
    cpu.set_reg128(1U, {0x1111111122222222ULL, 0xAAAAAAAA55555555ULL});
    cpu.set_reg128(2U, {0x3333333344444444ULL, 0xCCCCCCCC66666666ULL});
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 14U, 0x09U)); // PCPYLD
    (void)cpu.step(memory);
    check(cpu.reg128(3U) == pcsx360::U128{0x3333333344444444ULL, 0x1111111122222222ULL},
          "PCPYLD takes Rt.low64 then Rs.low64");

    cpu.reset(0U);
    cpu.set_reg(1U, 1U);
    cpu.set_reg128(2U, {0x0807060504030201ULL, 0x100F0E0D0C0B0A09ULL});
    cpu.set_reg128(3U, {0x1817161514131211ULL, 0x201F1E1D1C1B1A19ULL});
    (void)memory.write32(0U, encode_r(1U, 0U, 0U, 0x29U)); // MTSA r1
    (void)memory.write32(4U, encode_mmi(2U, 3U, 4U, 27U, 0x28U)); // QFSRV r4,r2,r3
    (void)cpu.step(memory);
    (void)cpu.step(memory);
    check(cpu.reg128(4U) == pcsx360::U128{
        0x1918171615141312ULL, 0x01201F1E1D1C1B1AULL
    }, "QFSRV uses the SA register as a byte shift across concatenated 128-bit inputs");
}

void test_missing_r5900_integer_instructions() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, 7U);
    cpu.set_reg(2U, 3U);
    (void)memory.write32(0U, encode_r(1U, 2U, 3U, 0x18U)); // MULT r3,r1,r2
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed && cpu.reg(3U) == 21U,
          "MULT writes the LO result to rd as the EE does");

    cpu.reset(0U);
    cpu.set_reg(1U, 5U);
    (void)memory.write32(0U, encode_i(0x01U, 1U, 24U, 5U)); // MTSAB r1,5
    (void)memory.write32(4U, encode_r(0U, 0U, 2U, 0x28U)); // MFSA r2
    check(cpu.run(memory, 2U).instructions == 2U && cpu.reg(2U) == 0U,
          "MTSAB computes the byte-alignment difference and MFSA reads SA");

    cpu.reset(0U);
    cpu.set_reg(1U, 6U);
    (void)memory.write32(0U, encode_i(0x01U, 1U, 25U, 1U)); // MTSAH r1,1
    (void)memory.write32(4U, encode_r(0U, 0U, 2U, 0x28U)); // MFSA r2
    (void)cpu.run(memory, 2U);
    check(cpu.reg(2U) == 14U, "MTSAH computes a halfword alignment shift");

    cpu.reset(0U);
    cpu.set_reg(1U, 5U);
    (void)memory.write32(0U, encode_i(0x01U, 1U, 8U, 5U)); // TGEI r1,5
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::Trap,
          "TGEI raises the Trap exception when its predicate is true");

    cpu.reset(0U);
    cpu.set_reg(1U, 0x7FFFFFFFFFFFFFFFULL);
    (void)memory.write32(0U, encode_i(0x18U, 1U, 2U, 1U)); // DADDI r2,r1,1
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::Overflow,
          "DADDI detects signed 64-bit overflow");
}

void test_unaligned_r5900_memory_instructions() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, 0x100U);
    cpu.set_reg(2U, 0xAABBCCDDU);
    (void)memory.write32(0x100U, 0x11223344U);
    (void)memory.write32(0U, encode_i(0x22U, 1U, 2U, 1U)); // LWL r2,1(r1)
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.reg(2U) == 0x3344CCDDU,
          "LWL merges the addressed left bytes and sign-extends the word");

    cpu.reset(0U);
    cpu.set_reg(1U, 0x100U);
    cpu.set_reg(2U, 0x12345678AABBCCDDULL);
    (void)memory.write32(0U, encode_i(0x26U, 1U, 2U, 1U)); // LWR r2,1(r1)
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.reg(2U) == 0x12345678AA112233ULL,
          "LWR merges right bytes while preserving the untouched upper word");

    cpu.reset(0U);
    cpu.set_reg(1U, 0x100U);
    cpu.set_reg(2U, 0xAABBCCDDEEFF0011ULL);
    (void)memory.write64(0x108U, 0x1122334455667788ULL);
    (void)memory.write32(0U, encode_i(0x1AU, 1U, 2U, 9U)); // LDL r2,9(r1)
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.reg(2U) == 0x7788CCDDEEFF0011ULL,
          "LDL merges the left bytes of an aligned doubleword");

    cpu.reset(0U);
    cpu.set_reg(1U, 0x100U);
    cpu.set_reg(2U, 0xAABBCCDDEEFF0011ULL);
    (void)memory.write32(0U, encode_i(0x1BU, 1U, 2U, 9U)); // LDR r2,9(r1)
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.reg(2U) == 0xAA11223344556677ULL,
          "LDR merges the right bytes of an aligned doubleword");

    cpu.reset(0U);
    cpu.set_reg(1U, 0x100U);
    (void)memory.write128(0x110U, 0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL);
    (void)memory.write32(0U, encode_i(0x1EU, 1U, 2U, 0x11U)); // LQ r2,0x11(r1)
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.reg128(2U) == pcsx360::U128{0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL},
          "LQ aligns unaligned quadword effective addresses down to 16 bytes");
}

void test_branch_likely_annuls_delay_slot() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, 1U);
    cpu.set_reg(2U, 2U);
    (void)memory.write32(0U, encode_i(0x14U, 1U, 2U, 2U)); // BEQL, not taken
    (void)memory.write32(4U, encode_i(0x09U, 0U, 3U, 99U)); // annulled slot
    (void)memory.write32(8U, encode_i(0x09U, 0U, 4U, 7U));  // next instruction
    (void)cpu.run(memory, 2U);
    check(cpu.reg(3U) == 0U && cpu.reg(4U) == 7U,
          "not-taken BEQL annuls its delay slot");
}

void test_mmi_halfword_accumulator_lane_order() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);

    const pcsx360::U128 rs{
        0x0004000300020001ULL,
        0x0008000700060005ULL
    };
    const pcsx360::U128 rt{
        0x0028001E0014000AULL,
        0x00500046003C0032ULL
    };
    cpu.set_reg128(1U, rs);
    cpu.set_reg128(2U, rt);

    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 16U, 0x09U)); // PMADDH
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed, "PMADDH executes");
    auto result = cpu.reg128(3U);
    check(static_cast<std::uint32_t>(result.lo) == 10U, "PMADDH lane 0 accumulates into LO word 0");
    check(static_cast<std::uint32_t>(result.lo >> 32U) == 90U, "PMADDH lane 2 accumulates into HI word 0");
    check(static_cast<std::uint32_t>(result.hi) == 250U, "PMADDH lane 4 accumulates into LO word 2");
    check(static_cast<std::uint32_t>(result.hi >> 32U) == 490U, "PMADDH lane 6 accumulates into HI word 2");

    cpu.reset(0U);
    cpu.set_reg128(1U, rs);
    cpu.set_reg128(2U, rt);
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 20U, 0x09U)); // PMSUBH
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed, "PMSUBH executes");
    result = cpu.reg128(3U);
    check(static_cast<std::uint32_t>(result.lo) == 0xFFFFFFF6U, "PMSUBH lane 0 subtracts into LO word 0");
    check(static_cast<std::uint32_t>(result.lo >> 32U) == 0xFFFFFFA6U, "PMSUBH lane 2 subtracts into HI word 0");
    check(static_cast<std::uint32_t>(result.hi) == 0xFFFFFF06U, "PMSUBH lane 4 subtracts into LO word 2");
    check(static_cast<std::uint32_t>(result.hi >> 32U) == 0xFFFFFE16U, "PMSUBH lane 6 subtracts into HI word 2");

    cpu.reset(0U);
    cpu.set_reg128(1U, rs);
    cpu.set_reg128(2U, rt);
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 28U, 0x09U)); // PMULTH
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed, "PMULTH executes");
    result = cpu.reg128(3U);
    check(static_cast<std::uint32_t>(result.lo) == 10U, "PMULTH returns product lane 0");
    check(static_cast<std::uint32_t>(result.lo >> 32U) == 90U, "PMULTH returns product lane 2");
    check(static_cast<std::uint32_t>(result.hi) == 250U, "PMULTH returns product lane 4");
    check(static_cast<std::uint32_t>(result.hi >> 32U) == 490U, "PMULTH returns product lane 6");
}

void test_mmi_div1_does_not_write_rd() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, 17U);
    cpu.set_reg(2U, 5U);
    cpu.set_reg(3U, 0xA5A5A5A5A5A5A5A5ULL);
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 0U, 0x1AU)); // DIV1
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed, "DIV1 executes");
    check(cpu.reg(3U) == 0xA5A5A5A5A5A5A5A5ULL, "DIV1 leaves the encoded rd field untouched");
    check(cpu.lo128().hi == 3U && cpu.hi128().hi == 2U, "DIV1 updates upper LO1/HI1 bank");

    cpu.reset(0U);
    cpu.set_reg(1U, 7U);
    cpu.set_reg(2U, 3U);
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 0U, 0x18U)); // MULT1
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed, "MULT1 executes");
    check(cpu.reg(3U) == 21U, "MULT1 writes its LO1 result to rd");
}

void test_pdiv_instructions_preserve_rd() {
    pcsx360::Ps2Memory memory(4096U);
    const std::uint64_t marker = 0xDEADBEEFCAFEBABEULL;
    const auto check_preserved = [&](std::uint32_t outer, std::uint32_t sub,
                                     std::string_view label) {
        pcsx360::EeCpu cpu;
        cpu.reset(0U);
        cpu.set_reg(1U, 17U);
        cpu.set_reg(2U, 5U);
        cpu.set_reg(3U, marker);
        (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, sub, outer));
        check(cpu.step(memory) == pcsx360::EeStepStatus::Executed, label);
        check(cpu.reg(3U) == marker, "packed divide operation preserves rd");
    };
    check_preserved(0x09U, 13U, "PDIVW executes");
    check_preserved(0x09U, 29U, "PDIVBW executes");
    check_preserved(0x29U, 13U, "PDIVUW executes");
}

void test_jalr_uses_encoded_rd_field() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, 0x20U);
    cpu.set_reg(31U, 0xCAFEBABEULL);
    (void)memory.write32(0U, encode_r(1U, 0U, 0U, 0x09U)); // jalr zero,r1
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed, "JALR rd=zero executes");
    check(cpu.reg(31U) == 0xCAFEBABEULL, "JALR rd=zero does not alias to ra");

    cpu.reset(0U);
    cpu.set_reg(1U, 0x20U);
    (void)memory.write32(0U, encode_r(1U, 0U, 31U, 0x09U)); // jalr ra,r1
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed, "JALR rd=31 executes");
    check(cpu.reg(31U) == 8U, "JALR rd=31 writes the instruction-after-delay-slot address");
}

void test_ee_tlb_translation_and_fault_classes() {
    pcsx360::Ps2Memory memory(0x10000U);
    pcsx360::EeCpu cpu;
    cpu.reset(0x80000000U);
    cpu.set_tlb_translation_enabled(true);
    cpu.set_reg(1U, 0x0040005AU); // EntryHi: VPN2 0x00400000, ASID 0x5A.
    cpu.set_reg(2U, 7U);          // EntryLo0: G | V | D, PFN 0.
    cpu.set_reg(3U, (2U << 6U) | 7U); // EntryLo1: G | V | D, PFN 2.
    cpu.set_reg(6U, 0x00400000U);
    (void)memory.write32(0U, encode_cop0(4U, 1U, 10U)); // MTC0 EntryHi
    (void)memory.write32(4U, encode_cop0(4U, 2U, 2U));  // MTC0 EntryLo0
    (void)memory.write32(8U, encode_cop0(4U, 3U, 3U));  // MTC0 EntryLo1
    (void)memory.write32(12U, 0x42000002U);             // TLBWI
    (void)memory.write32(16U, encode_i(0x23U, 6U, 7U, 0x1234U)); // LW odd page
    (void)memory.write32(0x2234U, 0x12345678U);

    const auto loaded = cpu.run(memory, 5U);
    check(loaded.status == pcsx360::EeStepStatus::Executed && loaded.instructions == 5U,
          "TLBWI installs an entry and virtual load completes");
    check(cpu.reg(7U) == 0x12345678U,
          "odd virtual page selects EntryLo1 and translates PFN plus page offset");
    check(cpu.tlb_translation_enabled(), "EE TLB translation can be enabled for guest execution");

    // 16 KiB pages exercise PageMask pair matching and PFN alignment.
    cpu.reset(0x80000000U);
    cpu.set_tlb_translation_enabled(true);
    cpu.set_reg(1U, 0x6000U); // PageMask
    cpu.set_reg(2U, 0x0040005AU); // EntryHi / ASID 0x5A
    cpu.set_reg(3U, (5U << 6U) | 6U); // PFN 5, V and D, non-global
    cpu.set_reg(4U, (9U << 6U) | 6U); // PFN 9, V and D, non-global
    cpu.set_reg(6U, 0x00400000U);
    (void)memory.write32(0U, encode_cop0(4U, 1U, 5U));  // PageMask
    (void)memory.write32(4U, encode_cop0(4U, 2U, 10U)); // EntryHi
    (void)memory.write32(8U, encode_cop0(4U, 3U, 2U));  // EntryLo0
    (void)memory.write32(12U, encode_cop0(4U, 4U, 3U)); // EntryLo1
    (void)memory.write32(16U, 0x42000002U); // TLBWI
    (void)memory.write32(20U, encode_i(0x23U, 6U, 7U, 0x2344U));
    (void)memory.write32(0x6344U, 0x76543210U);
    const auto large_page = cpu.run(memory, 6U);
    check(large_page.status == pcsx360::EeStepStatus::Executed &&
          cpu.reg(7U) == 0x76543210U,
          "TLB PageMask maps 16 KiB pages and aligns the physical PFN");

    cpu.reset(0x80000000U);
    cpu.set_tlb_translation_enabled(true);
    cpu.set_reg(1U, 0x00800000U);
    (void)memory.write32(0U, encode_i(0x23U, 1U, 2U, 0U)); // Unmapped LW
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::TlbLoad,
          "unmapped virtual load raises a TLB-load refill exception");
    check(cpu.cp0(pcsx360::EeCpu::kCp0BadVAddr) == 0x00800000U &&
          cpu.cp0(pcsx360::EeCpu::kCp0Epc) == 0x80000000U &&
          cpu.pc() == 0x80000000U,
          "TLB refill records BadVAddr and EPC and selects the refill vector");
    check((cpu.cp0(10U) & 0xFFFFE000U) == 0x00800000U,
          "TLB refill updates the EntryHi VPN2 field");

    cpu.reset(0x80000000U);
    cpu.set_tlb_translation_enabled(true);
    cpu.set_reg(1U, 0x0040005AU);
    cpu.set_reg(2U, 5U); // G | D, but V=0.
    cpu.set_reg(3U, 7U);
    cpu.set_reg(6U, 0x00400000U);
    (void)memory.write32(0U, encode_cop0(4U, 1U, 10U));
    (void)memory.write32(4U, encode_cop0(4U, 2U, 2U));
    (void)memory.write32(8U, encode_cop0(4U, 3U, 3U));
    (void)memory.write32(12U, 0x42000002U);
    (void)memory.write32(16U, encode_i(0x23U, 6U, 7U, 0U));
    (void)cpu.run(memory, 4U);
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::TlbLoad &&
          cpu.pc() == 0x80000180U,
          "matching invalid TLB entry raises a general TLB-load exception");

    cpu.reset(0x80000000U);
    cpu.set_tlb_translation_enabled(true);
    cpu.set_reg(1U, 0x0040005AU);
    cpu.set_reg(2U, 3U); // G | V, D=0 (read-only page).
    cpu.set_reg(3U, 7U);
    cpu.set_reg(6U, 0x00400000U);
    cpu.set_reg(7U, 0xAABBCCDDU);
    (void)memory.write32(0U, encode_cop0(4U, 1U, 10U));
    (void)memory.write32(4U, encode_cop0(4U, 2U, 2U));
    (void)memory.write32(8U, encode_cop0(4U, 3U, 3U));
    (void)memory.write32(12U, 0x42000002U);
    (void)memory.write32(16U, encode_i(0x2BU, 6U, 7U, 0U)); // SW
    (void)cpu.run(memory, 4U);
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::TlbModification,
          "store to a valid clean TLB page raises TLB Modification");
    check(cpu.cp0(pcsx360::EeCpu::kCp0BadVAddr) == 0x00400000U,
          "TLB Modification retains the faulting virtual address");
}



template <std::size_t N>
void store_le32(std::array<std::uint8_t, N>& image, std::size_t offset,
                std::uint32_t value) {
    for (unsigned int lane = 0; lane < 4U; ++lane)
        image[offset + lane] = static_cast<std::uint8_t>(value >> (lane * 8U));
}


void test_bios_reset_stub_runs_through_branch_and_jump() {
    pcsx360::Ps2Memory memory;
    std::array<std::uint8_t, 0x900> bios{};
    store_le32(bios, 0x000U, encode_cop0(0U, 26U, pcsx360::EeCpu::kCp0Status)); // MFC0 k0,Status
    store_le32(bios, 0x004U, 0U);                                             // NOP
    store_le32(bios, 0x008U, encode_i(0x0AU, 26U, 1U, 0x59U));                 // SLTI at,k0,0x59
    store_le32(bios, 0x00CU, encode_i(0x05U, 1U, 0U, 5U));                    // BNE at,zero,+5
    store_le32(bios, 0x010U, 0U);                                             // Delay slot
    store_le32(bios, 0x014U, encode_i(0x0FU, 0U, 26U, 0xBFC0U));              // LUI k0,0xBFC0
    store_le32(bios, 0x018U, encode_i(0x0DU, 26U, 26U, 0x0800U));             // ORI k0,k0,0x800
    store_le32(bios, 0x01CU, encode_r(26U, 0U, 0U, 0x08U));                    // JR k0
    store_le32(bios, 0x020U, 0U);                                             // JR delay slot
    check(memory.load_bios(bios), "synthetic reset-vector stub loads into BIOS ROM");

    pcsx360::EeCpu cpu;
    cpu.reset_for_bios_boot();
    const auto result = cpu.run_guest(memory, 9U);
    check(result.instructions == 9U && result.exceptions == 0U &&
          result.status == pcsx360::EeStepStatus::Executed,
          "guest runner continues through normal BIOS branches and delay slots");
    check(cpu.pc() == 0xBFC00800U,
          "BIOS reset stub branches to its second-stage entry at 0xBFC00800");
    check(cpu.last_instruction_pc() == 0xBFC00020U && cpu.last_instruction() == 0U,
          "EE exposes the last fetched BIOS instruction for startup diagnostics");
}


void test_ee_cop2_register_transfers_macro_and_lqc2_sqc2() {
    pcsx360::Ps2Memory memory;
    pcsx360::EeCpu cpu;
    cpu.reset(0U);

    const pcsx360::U128 input{0x4040000040000000ULL, 0x40A0000040800000ULL};
    cpu.set_reg128(1U, input);
    cpu.vu0().set_vf(1U, {{0x3F800000U, 0x40000000U, 0x40400000U, 0x40800000U}});
    cpu.vu0().set_vf(2U, {{0x40000000U, 0x40400000U, 0x40800000U, 0x40A00000U}});
    cpu.set_reg(6U, 0x1000U);
    cpu.set_reg(7U, 0x2000U);
    cpu.set_reg(3U, 0x12345U);

    const std::uint64_t source_low = 0x3F80000040000000ULL;
    const std::uint64_t source_high = 0x4040000040800000ULL;
    (void)memory.write128(0x1000U, source_low, source_high);

    // QMTC2 r1,VF4; QMFC2 r2,VF4.
    (void)memory.write32(0U, (0x12U << 26U) | (5U << 21U) | (1U << 16U) | (4U << 11U));
    (void)memory.write32(4U, (0x12U << 26U) | (1U << 21U) | (2U << 16U) | (4U << 11U));
    // VADD.xyzw VF3,VF1,VF2.
    (void)memory.write32(8U, (0x12U << 26U) | (31U << 21U) | (2U << 16U) |
                               (1U << 11U) | (3U << 6U) | 40U);
    // LQC2 VF5,0(r6); SQC2 VF5,0(r7).
    (void)memory.write32(12U, encode_i(0x36U, 6U, 5U, 0U));
    (void)memory.write32(16U, encode_i(0x3EU, 7U, 5U, 0U));
    // CTC2 r3,R; CFC2 r4,R.
    (void)memory.write32(20U, (0x12U << 26U) | (6U << 21U) | (3U << 16U) | (20U << 11U));
    (void)memory.write32(24U, (0x12U << 26U) | (2U << 21U) | (4U << 16U) | (20U << 11U));

    const auto result = cpu.run(memory, 7U);
    check(result.status == pcsx360::EeStepStatus::Executed && result.instructions == 7U,
          "EE executes COP2 transfers, VU0 macro arithmetic and LQC2/SQC2");
    check(cpu.reg128(2U) == input,
          "QMTC2 and QMFC2 preserve all 128 bits across EE/VU register transfer");
    check(cpu.vu0().vf(3U).lane == std::array<std::uint32_t, 4>{
              0x40400000U, 0x40A00000U, 0x40E00000U, 0x41100000U},
          "EE COP2 dispatch executes the VU0 VADD macro operation");
    check(cpu.vu0().vf(5U).lane == std::array<std::uint32_t, 4>{
              0x40000000U, 0x3F800000U, 0x40800000U, 0x40400000U},
          "LQC2 loads the 128-bit quadword into the VU register file");
    std::uint64_t stored_low = 0U, stored_high = 0U;
    check(memory.read128(0x2000U, stored_low, stored_high) &&
          stored_low == source_low && stored_high == source_high,
          "SQC2 stores the VU register's complete 128-bit value to EE memory");
    check(cpu.reg(4U) == 0x12345U,
          "CTC2/CFC2 round-trip the VU0 R control register");
}





void test_vu_micro_halfword_memory_and_decrement_addressing() {
    pcsx360::VectorUnit vu(false);
    vu.set_vi(1U, 2U);
    vu.set_vi(5U, 0x1357U);
    (void)vu.write_data32(0x30U, 0xABCDEF12U);
    (void)vu.write_data32(0x34U, 0x87654321U);
    std::array<std::uint8_t, 16> integer_program{};
    const std::uint32_t ilw = (4U << 25U) | (4U << 16U) | (1U << 11U) |
                              (1U << 21U) | 1U; // ILW VI4,1( VI1 ), X lane
    const std::uint32_t isw = (5U << 25U) | (5U << 16U) | (1U << 11U) |
                              (2U << 21U) | 1U; // ISW VI5,1( VI1 ), X lane
    store_le32(integer_program, 0U, ilw);
    store_le32(integer_program, 4U, 0U);
    store_le32(integer_program, 8U, isw);
    store_le32(integer_program, 12U, 0U);
    check(vu.load_micro_program(integer_program), "VU ILW/ISW microprogram loads");
    (void)vu.step_micro();
    (void)vu.step_micro();
    std::uint32_t stored_halfword = 0U;
    check(vu.vi(4U) == 0xEF12U,
          "ILW reads the selected low halfword from the VU data memory");
    check(vu.read_data32(0x34U, stored_halfword) && stored_halfword == 0x1357U,
          "ISW writes the selected VI halfword and clears the upper halfword");

    vu.reset();
    const pcsx360::VuVector data{{0x3F800000U, 0x40000000U, 0x40400000U, 0x40800000U}};
    (void)vu.write_data128(0x30U, data);
    vu.set_vi(1U, 4U);
    vu.set_vi(2U, 5U);
    std::array<std::uint8_t, 16> decrement_program{};
    const std::uint32_t lqd = (60U << 25U) | 62U | (13U << 6U) |
                              (3U << 16U) | (1U << 11U) | (15U << 21U);
    const std::uint32_t sqd = (60U << 25U) | 63U | (13U << 6U) |
                              (2U << 16U) | (3U << 11U) | (15U << 21U);
    store_le32(decrement_program, 0U, lqd);
    store_le32(decrement_program, 4U, 0U);
    store_le32(decrement_program, 8U, sqd);
    store_le32(decrement_program, 12U, 0U);
    check(vu.load_micro_program(decrement_program), "VU LQD/SQD microprogram loads");
    (void)vu.step_micro();
    (void)vu.step_micro();
    pcsx360::VuVector stored_vector{};
    check(vu.vi(1U) == 3U && vu.vf(3U).lane == data.lane,
          "LQD decrements the VI address before loading the vector");
    check(vu.vi(2U) == 4U && vu.read_data128(0x40U, stored_vector) &&
          stored_vector.lane == data.lane,
          "SQD decrements its VI address before storing the vector");
}

void test_vu_micro_transfer_and_indexed_data_ops() {
    pcsx360::VectorUnit vu(false);
    const pcsx360::VuVector source{{0x3F800000U, 0x40000000U, 0xABCD1234U, 0x40800000U}};
    check(vu.write_data128(0x20U, source), "VU LQI source vector is stored in data memory");
    vu.set_vi(1U, 2U);

    std::array<std::uint8_t, 48> program{};
    const std::uint32_t lqi = (60U << 25U) | 60U | (13U << 6U) |
                              (3U << 16U) | (1U << 11U) | (15U << 21U);
    const std::uint32_t move = (60U << 25U) | 60U | (12U << 6U) |
                               (4U << 16U) | (3U << 11U) | (15U << 21U);
    const std::uint32_t mr32 = (60U << 25U) | 61U | (12U << 6U) |
                               (5U << 16U) | (3U << 11U) | (15U << 21U);
    const std::uint32_t mtir = (60U << 25U) | 60U | (15U << 6U) |
                               (6U << 16U) | (3U << 11U) | (2U << 21U);
    store_le32(program, 0U, lqi);
    store_le32(program, 4U, 0U);
    store_le32(program, 8U, move);
    store_le32(program, 12U, 0U);
    store_le32(program, 16U, mr32);
    store_le32(program, 20U, 0U);
    store_le32(program, 24U, mtir);
    store_le32(program, 28U, 0U);
    store_le32(program, 32U, 0U);
    store_le32(program, 36U, 0x40000000U);
    store_le32(program, 40U, 0U);
    store_le32(program, 44U, 0U);
    check(vu.load_micro_program(program), "VU indexed-load and register-transfer microprogram loads");
    for (unsigned int cycle = 0; cycle < 6U; ++cycle)
        (void)vu.step_micro();

    check(vu.vi(1U) == 3U,
          "LQI increments its base VI register after loading");
    check(vu.vf(3U).lane == source.lane && vu.vf(4U).lane == source.lane,
          "LQI and MOVE transfer all selected vector lanes");
    check(vu.vf(5U).lane == std::array<std::uint32_t, 4>{
              source.lane[1], source.lane[2], source.lane[3], source.lane[0]},
          "MR32 rotates the source vector by one lane");
    check(vu.vi(6U) == 0x1234U,
          "MTIR extracts the selected VF lane into a VI register");
}

void test_vu_micro_lowerop_integer_decode() {
    pcsx360::VectorUnit vu(false);
    vu.set_vi(1U, 7U);
    vu.set_vi(2U, 9U);
    std::array<std::uint8_t, 16> micro{};
    const std::uint32_t lower_iadd = (60U << 25U) | (2U << 16U) |
                                     (1U << 11U) | (3U << 6U) | 48U;
    store_le32(micro, 0U, lower_iadd);
    store_le32(micro, 4U, 0x40000000U); // E bit, upper NOP.
    store_le32(micro, 8U, 0U);
    store_le32(micro, 12U, 0U);
    check(vu.load_micro_program(micro), "VU LowerOP IADD program loads");
    const auto first = vu.step_micro();
    const auto second = vu.step_micro();
    check(first == pcsx360::VuStepStatus::Executed &&
          second == pcsx360::VuStepStatus::Ended && vu.vi(3U) == 16U,
          "VU dispatches IADD using the LowerOP subopcode table, not a primary opcode");
}


void test_vu_branch_inside_branch_delay_slot() {
    pcsx360::VectorUnit vu(false);
    std::array<std::uint8_t, 64> program{};
    const std::uint32_t outer_branch = (32U << 25U) | 3U; // target PC=32
    const std::uint32_t inner_branch = (32U << 25U) | 4U; // target PC=48, in outer delay slot
    const std::uint32_t delay_instruction = (8U << 25U) | (1U << 16U) | 1U;
    const std::uint32_t final_target = (8U << 25U) | (2U << 16U) | 2U;
    store_le32(program, 0U, outer_branch);
    store_le32(program, 4U, 0U);
    store_le32(program, 8U, inner_branch);
    store_le32(program, 12U, 0U);
    store_le32(program, 32U, delay_instruction);
    store_le32(program, 36U, 0U);
    store_le32(program, 48U, final_target);
    store_le32(program, 52U, 0x40000000U); // E bit at the queued branch target.
    store_le32(program, 56U, 0U);
    store_le32(program, 60U, 0U);
    check(vu.load_micro_program(program), "nested VU branch microprogram loads");
    for (unsigned int cycle = 0; cycle < 5U; ++cycle)
        (void)vu.step_micro();
    check(vu.vi(1U) == 1U && vu.vi(2U) == 2U,
          "VU preserves the first branch delay slot and then takes the queued second branch");
    check(!vu.micro_running(),
          "VU E-bit retires after the delayed branch target executes");
}

void test_vu_micro_branch_delay_and_immediate_issue() {
    pcsx360::VectorUnit vu(false);
    std::array<std::uint8_t, 48> program{};
    const std::uint32_t branch = (32U << 25U) | 3U; // B to TPC + 24 bytes.
    const std::uint32_t delay = (8U << 25U) | (1U << 16U) | 7U;
    const std::uint32_t skipped = (8U << 25U) | (2U << 16U) | 99U;
    const std::uint32_t target = (8U << 25U) | (3U << 16U) | 11U;
    const std::uint32_t ebit = 0x40000000U;
    store_le32(program, 0U, branch);
    store_le32(program, 4U, 0U);
    store_le32(program, 8U, delay);
    store_le32(program, 12U, 0U);
    store_le32(program, 16U, skipped);
    store_le32(program, 20U, 0U);
    store_le32(program, 24U, skipped);
    store_le32(program, 28U, 0U);
    store_le32(program, 32U, target);
    store_le32(program, 36U, ebit);
    store_le32(program, 40U, 0U);
    store_le32(program, 44U, 0U);
    check(vu.load_micro_program(program), "VU branch-delay program loads");
    const auto a = vu.step_micro();
    const auto b = vu.step_micro();
    check(a == pcsx360::VuStepStatus::Executed &&
          b == pcsx360::VuStepStatus::Executed && vu.micro_pc() == 32U,
          "VU relative branch takes effect after exactly one delay-slot microinstruction");
    const auto c = vu.step_micro();
    const auto d = vu.step_micro();
    check(c == pcsx360::VuStepStatus::Executed && d == pcsx360::VuStepStatus::Ended,
          "VU branch target executes and the E-bit drains its delay cycle");
    check(vu.vi(1U) == 7U && vu.vi(2U) == 0U && vu.vi(3U) == 11U,
          "VU branch executes delay and target instructions while skipping fall-through code");

    pcsx360::VectorUnit immediate_vu(false);
    std::array<std::uint8_t, 8> immediate_program{};
    constexpr std::uint32_t immediate_word = 0x89ABCDEFU;
    store_le32(immediate_program, 0U, immediate_word);
    store_le32(immediate_program, 4U, 0x80000000U); // Upper I bit: lower word is immediate data.
    check(immediate_vu.load_micro_program(immediate_program),
          "VU immediate microinstruction program loads");
    check(immediate_vu.step_micro() == pcsx360::VuStepStatus::Executed &&
          immediate_vu.control(21U) == immediate_word,
          "VU upper I flag transfers the lower word into VI[I] instead of decoding it");
}

void test_ee_bc2_condition_uses_vpu_status_bit() {
    pcsx360::Ps2Memory memory;
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.vu0().set_vi(29U, 1U << 8U); // PCSX2 CP2COND bit.
    (void)memory.write32(0U, (0x12U << 26U) | (8U << 21U) | (1U << 16U) | 2U); // BC2T +2
    (void)memory.write32(4U, 0U);
    (void)memory.write32(8U, encode_i(0x09U, 0U, 1U, 1U));
    (void)memory.write32(12U, encode_i(0x09U, 0U, 2U, 2U));
    const auto result = cpu.run(memory, 3U);
    check(result.status == pcsx360::EeStepStatus::Executed &&
          cpu.reg(1U) == 0U && cpu.reg(2U) == 2U,
          "BC2T reads VPU_STAT bit 8 and follows the COP2 delay-slot branch");
}

void test_vu_macro_and_micro_execution() {
    pcsx360::VectorUnit vu0(false);
    pcsx360::VectorUnit vu1(true);
    check(vu0.data_memory_size() == 0x1000U && vu0.program_memory_size() == 0x1000U,
          "VU0 exposes its 4 KiB data and microprogram memories");
    check(vu1.data_memory_size() == 0x4000U && vu1.program_memory_size() == 0x4000U,
          "VU1 exposes its 16 KiB data and microprogram memories");

    vu0.set_vf(1U, {{0x3F800000U, 0x40000000U, 0x40400000U, 0x40800000U}});
    vu0.set_vf(2U, {{0x40000000U, 0x40400000U, 0x40800000U, 0x40A00000U}});
    const std::uint32_t vadd = (31U << 21U) | (2U << 16U) | (1U << 11U) |
                               (3U << 6U) | 40U;
    check(vu0.execute_macro(vadd) == pcsx360::VuStepStatus::Executed,
          "VU0 executes the PCSX2-indexed VADD macro instruction");
    check(vu0.vf(3U).lane == std::array<std::uint32_t, 4>{
              0x40400000U, 0x40A00000U, 0x40E00000U, 0x41100000U},
          "VU0 VADD writes all four destination lanes");

    vu0.set_vi(1U, 0U);
    std::array<std::uint8_t, 16> micro{};
    const std::uint32_t lower_iaddiu = (8U << 25U) | (1U << 16U) | 7U;
    const std::uint32_t upper_e = 0x40000000U; // E bit, upper NOP with no destination mask.
    for (unsigned int b = 0; b < 4U; ++b) {
        micro[b] = static_cast<std::uint8_t>(lower_iaddiu >> (b * 8U));
        micro[4U + b] = static_cast<std::uint8_t>(upper_e >> (b * 8U));
    }
    check(vu0.load_micro_program(micro), "VU0 accepts a two-cycle microprogram");
    const auto first = vu0.step_micro();
    const auto second = vu0.step_micro();
    check(first == pcsx360::VuStepStatus::Executed &&
          second == pcsx360::VuStepStatus::Ended && !vu0.micro_running(),
          "VU0 micro interpreter retires the delay cycle after the E-bit");
    check(vu0.vi(1U) == 7U && vu0.micro_cycles() == 2U,
          "VU0 micro interpreter executes IADDIU and updates its VI register");

    check(vu1.write_data32(0x1000U, 0x12345678U),
          "VU1 can address its extended data-memory range");
    std::uint32_t vu1_word = 0U;
    check(vu1.read_data32(0x1000U, vu1_word) && vu1_word == 0x12345678U,
          "VU1 reads from its extended data-memory range");

    vu1.set_vi(1U, 0U);
    check(vu1.load_micro_program(micro), "VU1 accepts the same shared microcode format");
    const auto vu1_first = vu1.step_micro();
    const auto vu1_second = vu1.step_micro();
    check(vu1_first == pcsx360::VuStepStatus::Executed &&
          vu1_second == pcsx360::VuStepStatus::Ended && vu1.vi(1U) == 7U,
          "VU1 executes the shared micro-interpreter against its larger program space");
}



void test_vu_conversion_flags_and_full_micro_memory() {
    pcsx360::VectorUnit vu0(false);
    vu0.set_vf(1U, {{4U, static_cast<std::uint32_t>(-8), 16U, static_cast<std::uint32_t>(-32)}});

    std::array<std::uint8_t, 8> conversion_program{};
    const std::uint32_t itof0 = 60U | (4U << 6U) | (1U << 11U) |
                                (2U << 16U) | (15U << 21U);
    store_le32(conversion_program, 0U, 0U);
    store_le32(conversion_program, 4U, itof0);
    check(vu0.load_micro_program(conversion_program), "VU ITOF0 microinstruction loads");
    check(vu0.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu0.vf(2U).lane == std::array<std::uint32_t, 4>{
              0x40800000U, 0xC1000000U, 0x41800000U, 0xC2000000U},
          "VU ITOF0 writes signed integer lanes as IEEE floats");

    vu0.set_vf(2U, {{0x3FC00000U, 0xC0300000U, 0x40500000U, 0xC0900000U}});
    const std::uint32_t ftoi4 = 61U | (5U << 6U) | (2U << 11U) |
                                (3U << 16U) | (15U << 21U);
    store_le32(conversion_program, 0U, 0U);
    store_le32(conversion_program, 4U, ftoi4);
    check(vu0.load_micro_program(conversion_program), "VU FTOI4 microinstruction loads");
    check(vu0.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu0.vf(3U).lane == std::array<std::uint32_t, 4>{24U, 0xFFFFFFD4U, 52U, 0xFFFFFFB8U},
          "VU FTOI4 scales and truncates signed fixed-point values");

    vu0.set_vf(1U, {{0U, 0U, 0x7F7FFFFFU, 0x3F800000U}});
    vu0.set_vf(2U, {{0U, 0xBF800000U, 0x7F7FFFFFU, 0x3F800000U}});
    const std::uint32_t vadd = (15U << 21U) | (2U << 16U) | (1U << 11U) |
                               (3U << 6U) | 40U;
    check(vu0.execute_macro(vadd) == pcsx360::VuStepStatus::Executed,
          "VU VADD executes with MAC flag generation");
    check(vu0.mac_flags() == 0x2048U,
          "VU MAC flags identify zero, sign and overflow by X/Y/Z lane");
    check((vu0.control(16U) & 0x0FFFU) == 0x02CBU,
          "VU STATUS records current and sticky MAC conditions");

    vu0.reset();
    const std::uint32_t div = (60U << 25U) | 60U | (14U << 6U) |
                              (1U << 16U) | (2U << 11U);
    store_le32(conversion_program, 0U, div);
    store_le32(conversion_program, 4U, 0U);
    vu0.set_vf(2U, {{0x3F800000U, 0U, 0U, 0U}});
    vu0.set_vf(1U, {{0U, 0U, 0U, 0U}});
    check(vu0.load_micro_program(conversion_program), "VU DIV microinstruction loads");
    check(vu0.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu0.q() == 0U && (vu0.control(16U) & 0x830U) == 0U,
          "VU DIV by zero holds Q and D/I status until FDIV retirement");
    store_le32(conversion_program, 0U, (60U << 25U) | (14U << 6U) | 63U); // WAITQ
    check(vu0.load_micro_program(conversion_program) &&
          vu0.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu0.q() == 0x7F7FFFFFU && (vu0.control(16U) & 0x830U) == 0x820U &&
          vu0.micro_cycles() >= 8U,
          "VU WAITQ retires Q and its D/I sticky flags after seven cycles");

    vu0.reset();
    check(vu0.write_micro32(0x0FF8U, 0U) &&
          vu0.write_micro32(0x0FFCU, 0x40000000U),
          "VU0 microcode RAM accepts aligned writes at its final instruction slot");
    vu0.start_micro(0x0FF8U);
    check(vu0.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu0.micro_pc() == 0U,
          "VU0 micro PC wraps at the physical 4 KiB microcode boundary");
    check(vu0.step_micro() == pcsx360::VuStepStatus::Ended,
          "VU0 executes zero-filled microcode after wrapping until E-bit retirement");

    pcsx360::VectorUnit vu1(true);
    check(vu1.write_micro32(0x3FF8U, 0U) &&
          vu1.write_micro32(0x3FFCU, 0x40000000U),
          "VU1 microcode RAM accepts writes at its final 16 KiB instruction slot");
    vu1.start_micro(0x3FF8U);
    check(vu1.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu1.micro_pc() == 0U,
          "VU1 micro PC wraps at its independent 16 KiB boundary");
}


void test_vu_status_clip_rng_and_vif_registers() {
    pcsx360::VectorUnit vu0(false);
    std::array<std::uint8_t, 8> program{};

    const auto encode_lower = [](std::uint32_t op, std::uint32_t ft, std::uint32_t fs,
                                 std::uint32_t mask, std::uint32_t low = 0U) {
        return (op << 25U) | ((mask & 15U) << 21U) | ((ft & 31U) << 16U) |
               ((fs & 31U) << 11U) | (low & 0x7FFU);
    };
    const auto run_lower = [&](std::uint32_t lower) {
        store_le32(program, 0U, lower);
        store_le32(program, 4U, 0U);
        check(vu0.load_micro_program(program), "VU lower test instruction loads");
        return vu0.step_micro();
    };

    vu0.set_vif_top(0x345U);
    vu0.set_vif_itop(0x2ABU);
    check(run_lower(encode_lower(60U, 3U, 0U, 15U, (26U << 6U) | 60U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(3U) == 0x345U,
          "VU0 XTOP transfers the VIF TOP register into VI");
    check(run_lower(encode_lower(60U, 4U, 0U, 15U, (26U << 6U) | 61U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(4U) == 0xABU,
          "VU0 XITOP transfers the low 8-bit VIF ITOP value");

    vu0.set_vf(1U, {{0x3F123456U, 0U, 0U, 0U}});
    check(run_lower(encode_lower(60U, 0U, 1U, 0U, (16U << 6U) | 62U)) ==
              pcsx360::VuStepStatus::Executed &&
          (vu0.control(20U) & 0x007FFFFFU) == 0x00123456U,
          "VU RINIT initializes the 23-bit random state from VF");
    const std::uint32_t r_before = vu0.control(20U);
    check(run_lower(encode_lower(60U, 5U, 0U, 15U, (16U << 6U) | 60U)) ==
              pcsx360::VuStepStatus::Executed &&
          vu0.vf(5U).lane == std::array<std::uint32_t,4>{vu0.control(20U),vu0.control(20U),vu0.control(20U),vu0.control(20U)} &&
          vu0.control(20U) != r_before,
          "VU RNEXT advances the LFSR and copies the new R value to selected VF lanes");

    const std::uint32_t r_current = vu0.control(20U);
    check(run_lower(encode_lower(60U, 6U, 0U, 15U, (16U << 6U) | 61U)) ==
              pcsx360::VuStepStatus::Executed &&
          vu0.vf(6U).lane == std::array<std::uint32_t,4>{r_current,r_current,r_current,r_current},
          "VU RGET copies current random state without advancing it");

    vu0.set_control(16U, 0x000000A5U);
    check(run_lower(encode_lower(22U, 7U, 0U, 0U, 0x005U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(7U) == 0x0005U,
          "VU FSAND reads the low 12 bits of STATUS with a 12-bit immediate");
    check(run_lower(encode_lower(23U, 8U, 0U, 0U, 0x010U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(8U) == 0x00B5U,
          "VU FSOR combines STATUS with an immediate");
    check(run_lower(encode_lower(21U, 0U, 0U, 0U, 0x040U)) ==
              pcsx360::VuStepStatus::Executed && (vu0.control(16U) & 0x0FFFU) == 0x065U,
          "VU FSSET replaces bits 6..11 and preserves bits 0..5");
    vu0.set_control(16U, 0x08A5U);
    check(run_lower(encode_lower(22U, 12U, 0U, 1U, 0U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(12U) == 0x0800U,
          "VU FSAND decodes immediate bit 11 and masks STATUS");
    check(run_lower(encode_lower(23U, 13U, 0U, 0U, 0x100U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(13U) == 0x09A5U,
          "VU FSOR merges an immediate with all twelve STATUS bits");
    check(run_lower(encode_lower(21U, 0U, 0U, 1U, 0x040U)) ==
              pcsx360::VuStepStatus::Executed && (vu0.control(16U) & 0x0FFFU) == 0x0865U,
          "VU FSSET decodes immediate bit 11 and preserves lower six bits");

    const auto encode_clip = [](std::uint32_t op, std::uint32_t value) {
        return (op << 25U) | (value & 0x00FFFFFFU);
    };
    check(run_lower(encode_clip(17U, 0x000155U)) ==
              pcsx360::VuStepStatus::Executed && vu0.control(18U) == 0x155U,
          "VU FCSET updates all 24 CLIP bits");
    check(run_lower(encode_lower(28U, 1U, 0U, 0U, 0U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(1U) == 0x155U,
          "VU FCGET returns the lower 12 CLIP bits in VI[It]");
    check(run_lower(encode_clip(16U, 0x000155U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(1U) == 1U,
          "VU FCEQ compares CLIP with the 24-bit encoded immediate into VI1");
    check(run_lower(encode_clip(18U, 0x000100U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(1U) == 1U,
          "VU FCAND writes VI1 when any selected CLIP bit is set");
    check(run_lower(encode_clip(19U, 0xFFFFAAU)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(1U) == 1U,
          "VU FCOR tests whether CLIP OR the immediate fills all 24 bits");

    vu0.set_vf(1U, {{0U, 0U, 0x7F7FFFFFU, 0x3F800000U}});
    vu0.set_vf(2U, {{0U, 0xBF800000U, 0x7F7FFFFFU, 0x3F800000U}});
    const std::uint32_t vadd = (15U << 21U) | (2U << 16U) | (1U << 11U) |
                               (3U << 6U) | 40U;
    check(vu0.execute_macro(vadd) == pcsx360::VuStepStatus::Executed &&
          vu0.mac_flags() == 0x2048U,
          "VU arithmetic produces the MAC flags used by FM instructions");
    vu0.set_vi(2U, 0x2048U);
    check(run_lower(encode_lower(24U, 9U, 2U, 0U, 0U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(9U) == 1U,
          "VU FMEQ compares VI with the 16-bit MAC flag register");
    vu0.set_vi(2U, 0x000FU);
    check(run_lower(encode_lower(26U, 10U, 2U, 0U, 0U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(10U) == 0x0008U,
          "VU FMAND combines a VI register with MAC flags");
    check(run_lower(encode_lower(27U, 11U, 2U, 0U, 0U)) ==
              pcsx360::VuStepStatus::Executed && vu0.vi(11U) == 0x204FU,
          "VU FMOR combines a VI register with MAC flags");

    vu0.reset();
    vu0.set_vf(1U, {{0U, 0U, 0x7F7FFFFFU, 0x3F800000U}});
    vu0.set_vf(2U, {{0U, 0xBF800000U, 0x7F7FFFFFU, 0x3F800000U}});
    const std::uint32_t mac_probe = (15U << 21U) | (2U << 16U) |
                                    (1U << 11U) | (3U << 6U) | 40U;
    check(vu0.execute_macro(mac_probe) == pcsx360::VuStepStatus::Executed &&
          vu0.mac_flags() == 0x2048U && (vu0.control(16U) & 0x0F0FU) != 0U,
          "VU MAC flag generation records per-lane zero, sign and sticky state");

    std::array<std::uint8_t, 8> clip_program{};
    vu0.set_vf(1U, {{0x40400000U, 0xC0400000U, 0x3F800000U, 0U}});
    vu0.set_vf(2U, {{0U, 0U, 0U, 0x40000000U}});
    const std::uint32_t clip_upper = (15U << 21U) | (2U << 16U) |
                                     (1U << 11U) | (7U << 6U) | 63U;
    store_le32(clip_program, 0U, 0U);
    store_le32(clip_program, 4U, clip_upper);
    check(vu0.load_micro_program(clip_program) &&
          vu0.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu0.clip_flags() == 0x09U,
          "VU CLIP appends positive-X and negative-Y out-of-range flags");
}


void test_gif_path1_decode_modes_and_vu1_wrapping() {
    constexpr std::size_t kMemoryBytes = 0x4000U;
    std::vector<std::uint8_t> memory(kMemoryBytes, 0U);

    const auto make_tag = [](std::uint16_t nloop, bool eop, std::uint32_t format,
                             std::uint32_t nreg, std::uint64_t registers,
                             bool pre = false, std::uint32_t prim = 0U) {
        const std::uint32_t encoded_nreg = nreg == 16U ? 0U : (nreg & 0xFU);
        const std::uint32_t word0 = static_cast<std::uint32_t>(nloop) |
                                   (eop ? 0x8000U : 0U);
        const std::uint32_t word1 = (pre ? (1U << 14U) : 0U) |
                                   ((prim & 0x7FFU) << 15U) |
                                   ((format & 3U) << 26U) |
                                   (encoded_nreg << 28U);
        return pcsx360::GifQword{{word0, word1,
            static_cast<std::uint32_t>(registers),
            static_cast<std::uint32_t>(registers >> 32U)}};
    };
    const auto put_qword = [&](std::uint32_t address, const pcsx360::GifQword& value) {
        for (std::size_t lane = 0; lane < value.size(); ++lane) {
            for (unsigned int byte = 0; byte < 4U; ++byte) {
                const std::size_t offset =
                    (static_cast<std::size_t>(address) + lane * 4U + byte) % memory.size();
                memory[offset] = static_cast<std::uint8_t>(value[lane] >> (byte * 8U));
            }
        }
    };
    const auto clear_memory = [&] { std::fill(memory.begin(), memory.end(), 0U); };
    const pcsx360::GifQword payload_a{{0x01234567U, 0x89ABCDEFU, 0x10203040U, 0x50607080U}};
    const pcsx360::GifQword payload_b{{0xA1A2A3A4U, 0xB1B2B3B4U, 0xC1C2C3C4U, 0xD1D2D3D4U}};
    pcsx360::GifTransfer transfer{};

    clear_memory();
    put_qword(0x100U, make_tag(1U, true, 0U, 2U, 0x12U, true, 0x245U));
    put_qword(0x110U, payload_a);
    put_qword(0x120U, payload_b);
    const auto packed_status = pcsx360::GifPath1::decode(memory, 0x100U, transfer);
    check(packed_status == pcsx360::GifDecodeStatus::Complete &&
          transfer.qword_count == 3U && transfer.end_address == 0x130U &&
          transfer.packets.size() == 1U &&
          transfer.packets[0].tag.format == pcsx360::GifFormat::Packed &&
          transfer.packets[0].tag.nreg == 2U &&
          transfer.packets[0].tag.pre && transfer.packets[0].tag.prim == 0x245U &&
          transfer.packets[0].tag.registers[0] == 2U &&
          transfer.packets[0].tag.registers[1] == 1U &&
          transfer.packets[0].payload.size() == 2U &&
          transfer.packets[0].payload[0] == payload_a &&
          transfer.packets[0].payload[1] == payload_b,
          "GIF PACKED tags decode register descriptors and preserve every payload qword");

    clear_memory();
    put_qword(0x200U, make_tag(1U, true, 1U, 3U, 0x210U));
    put_qword(0x210U, payload_a);
    put_qword(0x220U, payload_b);
    const auto reglist_status = pcsx360::GifPath1::decode(memory, 0x200U, transfer);
    check(reglist_status == pcsx360::GifDecodeStatus::Complete &&
          transfer.packets[0].tag.format == pcsx360::GifFormat::RegisterList &&
          transfer.packets[0].tag.payload_qwords == 2U &&
          transfer.packets[0].payload.size() == 2U,
          "GIF REGLIST rounds an odd 64-bit register count up to whole qwords");

    clear_memory();
    put_qword(0x300U, make_tag(2U, true, 3U, 0U, 0U));
    put_qword(0x310U, payload_a);
    put_qword(0x320U, payload_b);
    const auto image_status = pcsx360::GifPath1::decode(memory, 0x300U, transfer);
    check(image_status == pcsx360::GifDecodeStatus::Complete &&
          transfer.packets[0].tag.format == pcsx360::GifFormat::Image2 &&
          transfer.packets[0].tag.nreg == 16U &&
          transfer.packets[0].tag.payload_qwords == 2U &&
          transfer.packets[0].payload.size() == 2U,
          "GIF IMAGE2 consumes NLOOP image qwords and decodes NREG zero as sixteen");

    clear_memory();
    put_qword(0x340U, make_tag(2U, true, 2U, 1U, 0U));
    put_qword(0x350U, payload_a);
    put_qword(0x360U, payload_b);
    const auto image_only_status = pcsx360::GifPath1::decode(memory, 0x340U, transfer);
    check(image_only_status == pcsx360::GifDecodeStatus::Complete &&
          transfer.packets[0].tag.format == pcsx360::GifFormat::Image &&
          transfer.packets[0].payload.size() == 2U,
          "GIF IMAGE uses NLOOP as its payload qword count");

    clear_memory();
    put_qword(0x400U, make_tag(0U, false, 2U, 1U, 0U));
    put_qword(0x410U, make_tag(1U, true, 2U, 1U, 0U));
    put_qword(0x420U, payload_b);
    const auto chained_status = pcsx360::GifPath1::decode(memory, 0x400U, transfer);
    check(chained_status == pcsx360::GifDecodeStatus::Complete &&
          transfer.packets.size() == 2U && transfer.qword_count == 3U &&
          !transfer.packets[0].tag.eop && transfer.packets[1].tag.eop &&
          transfer.packets[1].payload[0] == payload_b,
          "GIF Path 1 continues through chained tags until EOP is asserted");

    clear_memory();
    put_qword(0x3FF0U, make_tag(1U, true, 0U, 1U, 0xEU));
    put_qword(0x0000U, payload_a);
    const auto wrap_status = pcsx360::GifPath1::decode(memory, 0x3FF0U, transfer);
    check(wrap_status == pcsx360::GifDecodeStatus::Complete &&
          transfer.start_address == 0x3FF0U && transfer.end_address == 0x0010U &&
          transfer.qword_count == 2U && transfer.packets[0].payload[0] == payload_a,
          "GIF Path 1 payload reads wrap at the 16 KiB VU1 data-memory boundary");

    clear_memory();
    const auto unterminated_status = pcsx360::GifPath1::decode(memory, 0U, transfer);
    check(unterminated_status == pcsx360::GifDecodeStatus::Unterminated,
          "GIF Path 1 rejects a full VU1 ring without an EOP terminator");
    check(pcsx360::GifPath1::decode(memory, 1U, transfer) ==
              pcsx360::GifDecodeStatus::InvalidMemory,
          "GIF Path 1 rejects a non-qword-aligned XGKICK address");
}

void test_vu_efu_pipelines_xgkick_and_control_flags() {
    pcsx360::VectorUnit vu0(false);
    pcsx360::VectorUnit vu1(true);
    std::array<std::uint8_t, 8> program{};

    vu1.set_vf(1U, {{0x40400000U, 0x40800000U, 0x41400000U, 0x3F800000U}});
    const std::uint32_t esadd = (60U << 25U) | (28U << 6U) | (1U << 11U) | 60U;
    store_le32(program, 0U, esadd);
    store_le32(program, 4U, 0U);
    check(vu1.load_micro_program(program) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed && vu1.p() == 0U,
          "VU1 ESADD schedules P without publishing it before EFU latency");
    const std::uint32_t waitp = (60U << 25U) | (30U << 6U) | 63U;
    store_le32(program, 0U, waitp);
    check(vu1.load_micro_program(program) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu1.p() == 0x43290000U && vu1.micro_cycles() >= 12U,
          "VU1 WAITP stalls until the 11-cycle ESADD result is visible");

    const std::array<std::uint32_t, 13> efu_instructions{{
        (60U << 25U) | (28U << 6U) | (1U << 11U) | 60U,
        (60U << 25U) | (29U << 6U) | (1U << 11U) | 60U,
        (60U << 25U) | (30U << 6U) | (1U << 11U) | 60U,
        (60U << 25U) | (31U << 6U) | (1U << 11U) | 60U,
        (60U << 25U) | (28U << 6U) | (1U << 11U) | 61U,
        (60U << 25U) | (29U << 6U) | (1U << 11U) | 61U,
        (60U << 25U) | (30U << 6U) | (1U << 11U) | 61U,
        (60U << 25U) | (31U << 6U) | (1U << 11U) | 61U,
        (60U << 25U) | (28U << 6U) | (1U << 11U) | 62U,
        (60U << 25U) | (29U << 6U) | (1U << 11U) | 62U,
        (60U << 25U) | (30U << 6U) | (1U << 11U) | 62U,
        (60U << 25U) | (31U << 6U) | (1U << 11U) | 62U,
        (60U << 25U) | (28U << 6U) | (1U << 11U) | 63U
    }};
    for (const auto instruction : efu_instructions) {
        store_le32(program, 0U, instruction);
        check(vu1.load_micro_program(program) &&
              vu1.step_micro() == pcsx360::VuStepStatus::Executed,
              "VU1 decodes every EFU table entry without an unsupported-opcode fault");
    }

    vu1.set_vi(3U, 0x0123U);
    const pcsx360::GifQword xgkick_tag{{0x8001U, 1U << 28U, 0xEU, 0U}};
    const pcsx360::GifQword xgkick_payload{{
        0xDEADBEEFU, 0x01234567U, 0x89ABCDEFU, 0x0BADF00DU
    }};
    check(vu1.write_data128(0x1230U, {{xgkick_tag[0], xgkick_tag[1],
                                      xgkick_tag[2], xgkick_tag[3]}}) &&
          vu1.write_data128(0x1240U, {{xgkick_payload[0], xgkick_payload[1],
                                      xgkick_payload[2], xgkick_payload[3]}}),
          "VU1 test places a real GIFtag and payload in data memory");
    const std::uint32_t xgkick = (60U << 25U) | (27U << 6U) | (3U << 11U) | 60U;
    store_le32(program, 0U, xgkick);
    check(vu1.load_micro_program(program) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu1.xgkick_pending() && vu1.xgkick_address() == 0x1230U &&
          vu1.xgkick_status() == pcsx360::GifDecodeStatus::Complete &&
          vu1.xgkick_transfer() != nullptr &&
          vu1.xgkick_transfer()->qword_count == 2U &&
          vu1.xgkick_transfer()->packets.size() == 1U &&
          vu1.xgkick_transfer()->packets[0].payload[0] == xgkick_payload &&
          (vu1.control(29U) & (1U << 12U)) != 0U,
          "VU1 XGKICK decodes and snapshots the actual GIF packet from VU1 memory");
    vu1.complete_xgkick();
    check(!vu1.xgkick_pending() && (vu1.control(29U) & (1U << 12U)) == 0U,
          "VU1 XGKICK busy status clears after the GIF consumer acknowledges completion");

    check(vu1.write_data128(0x1230U, {{0U, 0U, 0U, 0U}}) &&
          vu1.load_micro_program(program) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed &&
          !vu1.xgkick_pending() &&
          vu1.xgkick_status() == pcsx360::GifDecodeStatus::Unterminated &&
          (vu1.control(29U) & (1U << 12U)) == 0U,
          "VU1 XGKICK reports malformed streams and does not set BUSY without an EOP");

    store_le32(program, 0U, xgkick);
    store_le32(program, 0U, xgkick);
    check(vu0.load_micro_program(program) &&
          vu0.step_micro() == pcsx360::VuStepStatus::Executed && !vu0.xgkick_pending(),
          "VU0 XGKICK slot remains a no-op");

    store_le32(program, 0U, 0U);
    store_le32(program, 4U, 0x20000000U);
    check(vu0.load_micro_program(program) && vu0.run_micro(8U) == 1U &&
          vu0.micro_running(),
          "VU0 M flag yields one execution slice without ending the microprogram");

    vu0.reset();
    vu0.set_control(28U, 0x0004U);
    store_le32(program, 4U, 0x10000000U);
    check(vu0.load_micro_program(program) &&
          vu0.step_micro() == pcsx360::VuStepStatus::Ended &&
          (vu0.control(29U) & 0x2U) != 0U,
          "VU0 D flag raises its enabled event and ends the execution slice");

    vu0.reset();
    vu0.set_control(28U, 0x0008U);
    store_le32(program, 4U, 0x08000000U);
    check(vu0.load_micro_program(program) &&
          vu0.step_micro() == pcsx360::VuStepStatus::Ended &&
          (vu0.control(29U) & 0x4U) != 0U,
          "VU0 T flag raises its enabled event and ends the execution slice");

    vu1.set_control(28U, 0x0400U);
    store_le32(program, 4U, 0x10000000U);
    check(vu1.load_micro_program(program) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Ended &&
          (vu1.control(29U) & 0x200U) != 0U,
          "VU1 D flag uses the VU1-specific FBRST enable and event bit");
}

void test_gs_renders_triangle_from_vu1_xgkick() {
    pcsx360::EeCpu ee;
    ee.reset();

    const std::uint32_t word0 = 3U | 0x8000U;
    const std::uint32_t word1 = (1U << 14U) | (3U << 15U) | (2U << 28U);
    const pcsx360::GifQword tag{{word0, word1, 0x51U, 0U}};
    check(ee.vu1().write_data128(0U, {{tag[0], tag[1], tag[2], tag[3]}}),
          "VU1 stores a PRE triangle GIFtag with RGBAQ/XYZ2 descriptors");

    const std::array<std::uint32_t, 3> xs{{1600U, 3200U, 1600U}};
    const std::array<std::uint32_t, 3> ys{{1600U, 1600U, 3200U}};
    for (std::size_t vertex = 0; vertex < 3U; ++vertex) {
        const std::uint32_t address = static_cast<std::uint32_t>((vertex * 2U + 1U) * 16U);
        const std::uint32_t xy = xs[vertex] | (ys[vertex] << 16U);
        check(ee.vu1().write_data128(address, {{0xFF0000FFU, 0U, 0U, 0U}}) &&
              ee.vu1().write_data128(address + 16U, {{xy, 0U, 0U, 0U}}),
              "VU1 stores one red RGBAQ and one XYZ2 value for each triangle vertex");
    }

    ee.vu1().set_vi(3U, 0U);
    std::array<std::uint8_t, 8> program{};
    const std::uint32_t xgkick = (60U << 25U) | (27U << 6U) | (3U << 11U) | 60U;
    store_le32(program, 0U, xgkick);
    check(ee.vu1().load_micro_program(program) &&
          ee.vu1().step_micro() == pcsx360::VuStepStatus::Executed &&
          ee.vu1().xgkick_pending(),
          "VU1 XGKICK queues the decoded Path 1 transfer");
    ee.service_graphics(64U);

    check(ee.gs().pixel(120U, 120U) == 0xFF0000FFU,
          "GS rasterizes the interior of the XGKICK triangle with RGBAQ colour");
    check(ee.gs().pixel(190U, 190U) == 0U,
          "GS clips pixels outside the XGKICK triangle");
    check(ee.gs().counters().primitives == 1U,
          "GS assembles the three XYZ2 vertices into one triangle primitive");
    check(ee.gs().counters().fragments > 0U,
          "GS emits raster fragments for the triangle");
    check(!ee.vu1().xgkick_pending() &&
          (ee.vu0().control(29U) & (1U << 12U)) == 0U,
          "GS completion acknowledges Path 1 and releases VU1 XGKICK BUSY");
}

void test_gif_path_arbitration_priority_and_non_preemption() {
    pcsx360::GraphicsSynthesizer gs;
    const auto make_transfer = [](std::uint64_t id) {
        pcsx360::GifTransfer transfer{};
        transfer.id = id;
        pcsx360::GifPacket packet{};
        packet.tag.eop = true;
        packet.tag.format = pcsx360::GifFormat::Image2;
        packet.tag.nreg = 1U;
        transfer.packets.push_back(packet);
        return transfer;
    };

    const auto path3_transfer = make_transfer(3U);
    const auto path2_transfer = make_transfer(2U);
    const auto path1_transfer = make_transfer(1U);
    check(gs.submit(pcsx360::GifPathId::Path3, path3_transfer) &&
          gs.submit(pcsx360::GifPathId::Path2, path2_transfer) &&
          gs.submit(pcsx360::GifPathId::Path1, path1_transfer),
          "GIF Path 1/2/3 accept bounded transfer submissions");
    check(gs.service(1U) == 1U,
          "GIF arbiter starts the highest-priority waiting path");
    const auto later_path1_transfer = make_transfer(4U);
    check(gs.submit(pcsx360::GifPathId::Path1, later_path1_transfer),
          "Path 1 can queue while a lower path is not yet active");
    (void)gs.service(16U);

    const auto& history = gs.completion_history();
    check(history.size() == 4U &&
          history[0] == pcsx360::GifPathId::Path1 &&
          history[1] == pcsx360::GifPathId::Path1 &&
          history[2] == pcsx360::GifPathId::Path2 &&
          history[3] == pcsx360::GifPathId::Path3,
          "GIF arbiter preserves active transfers and selects Path 1 before Path 2 before Path 3");
}

void test_vif1_direct_and_dmac_vif1_path2() {
    pcsx360::Ps2Memory memory;
    pcsx360::EeCpu ee;
    ee.reset();

    std::array<std::uint32_t, 28> gif_words{};
    gif_words[0] = 3U | 0x8000U;
    gif_words[1] = (1U << 14U) | (3U << 15U) | (2U << 28U);
    gif_words[2] = 0x51U;
    const std::array<std::uint32_t, 3> xs{{1600U, 3200U, 1600U}};
    const std::array<std::uint32_t, 3> ys{{1600U, 1600U, 3200U}};
    for (std::size_t vertex = 0; vertex < 3U; ++vertex) {
        const std::size_t rgba = 4U + vertex * 8U;
        const std::size_t xyz = rgba + 4U;
        gif_words[rgba] = 0xFF0000FFU;
        gif_words[xyz] = xs[vertex] | (ys[vertex] << 16U);
    }

    std::array<std::uint8_t, 128> vif_stream{};
    store_le32(vif_stream, 0U, 0x50000007U); // DIRECT QWC=7
    for (std::size_t i = 0; i < gif_words.size(); ++i)
        store_le32(vif_stream, 4U + i * 4U, gif_words[i]);

    constexpr std::uint32_t source_address = 0x1000U;
    for (std::size_t qword = 0; qword < vif_stream.size() / 16U; ++qword) {
        std::uint64_t low = 0U;
        std::uint64_t high = 0U;
        for (unsigned int byte = 0; byte < 8U; ++byte) {
            low |= static_cast<std::uint64_t>(vif_stream[qword * 16U + byte]) << (byte * 8U);
            high |= static_cast<std::uint64_t>(vif_stream[qword * 16U + 8U + byte]) << (byte * 8U);
        }
        check(memory.write128(source_address + static_cast<std::uint32_t>(qword * 16U),
                              low, high),
              "test VIF command stream is written to EE RAM");
    }

    check(memory.write32(pcsx360::Dmac::kVif1ChannelBase, pcsx360::Dmac::kChcrStr) &&
          memory.write32(pcsx360::Dmac::kVif1ChannelBase + 0x10U, source_address) &&
          memory.write32(pcsx360::Dmac::kVif1ChannelBase + 0x20U, 8U),
          "EE programs VIF1 DMA channel CHCR/MADR/QWC registers");
    check(ee.service_dma(memory, 16U) == 8U,
          "DMAC transfers eight qwords from RAM into the VIF1 command parser");
    std::uint32_t chcr = 0U;
    check(memory.read32(pcsx360::Dmac::kVif1ChannelBase, chcr) &&
          (chcr & pcsx360::Dmac::kChcrStr) == 0U,
          "VIF1 DMA clears STR after the programmed QWC completes");

    ee.service_graphics(64U);
    check(ee.vif1().counters().direct_commands == 1U &&
          ee.vif1().counters().direct_qwords == 7U,
          "VIF1 DIRECT forwards its GIF payload onto GIF Path 2");
    check(ee.gs().pixel(120U, 120U) == 0xFF0000FFU &&
          ee.gs().counters().primitives == 1U,
          "VIF1 Path 2 reaches the GS consumer and rasterizes its triangle");
    check(ee.dmac().counters().vif1_qwords == 8U,
          "DMAC exposes the completed VIF1 transfer count");
}


void append_le16(std::vector<std::uint8_t>& bytes, std::uint16_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value));
    bytes.push_back(static_cast<std::uint8_t>(value >> 8U));
}

void append_le32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    for (unsigned int lane = 0U; lane < 4U; ++lane)
        bytes.push_back(static_cast<std::uint8_t>(value >> (lane * 8U)));
}

void append_vif_command(std::vector<std::uint8_t>& bytes, std::uint8_t opcode,
                        std::uint8_t num, std::uint16_t immediate) {
    append_le32(bytes, (static_cast<std::uint32_t>(opcode) << 24U) |
                       (static_cast<std::uint32_t>(num) << 16U) | immediate);
}

void test_gs_local_memory_swizzle_reference_points() {
    using pcsx360::gs_detail::pixel_location;
    check(pixel_location(0U, 0U, 0U, 1U, 0x00U).byte == 0U,
          "GS CT32 pixel origin follows the PCSX2 swizzle table");
    check(pixel_location(1U, 0U, 0U, 1U, 0x00U).byte == 4U &&
          pixel_location(2U, 0U, 0U, 1U, 0x00U).byte == 16U,
          "GS CT32 column addresses match PCSX2's non-linear 32-bit column");
    check(pixel_location(8U, 0U, 0U, 1U, 0x00U).byte == 256U &&
          pixel_location(0U, 8U, 0U, 1U, 0x00U).byte == 512U,
          "GS CT32 block permutation matches PCSX2's 8 KiB page layout");
    check(pixel_location(0U, 32U, 0U, 1U, 0x00U).byte == 8192U,
          "GS CT32 page stepping advances by one 8 KiB page");
    check(pixel_location(1U, 0U, 0U, 1U, 0x02U).byte == 4U &&
          pixel_location(0U, 1U, 0U, 1U, 0x02U).byte == 8U,
          "GS CT16 uses its 16-bit-specific column table");
    check(pixel_location(32U, 0U, 0U, 1U, 0x02U).byte == 2048U &&
          pixel_location(32U, 0U, 0U, 1U, 0x0AU).byte == 4096U,
          "GS CT16 and CT16S use their distinct block permutations");
    check(pixel_location(1U, 0U, 0U, 2U, 0x13U).byte == 4U &&
          pixel_location(0U, 16U, 0U, 2U, 0x13U).byte == 512U,
          "GS T8 uses the PCSX2 128x64 page and 16x16 column layout");
    const auto t4_even = pixel_location(0U, 0U, 0U, 2U, 0x14U);
    const auto t4_odd = pixel_location(1U, 0U, 0U, 2U, 0x14U);
    check(t4_even.bits == 4U && t4_odd.bits == 4U &&
          t4_even.byte == 0U && t4_odd.byte == 4U,
          "GS T4 addresses packed nibbles using the 4-bit swizzle table");
    const auto z32 = pixel_location(0U, 0U, 0U, 1U, 0x30U);
    const auto z16 = pixel_location(0U, 0U, 0U, 1U, 0x32U);
    const auto high8 = pixel_location(0U, 0U, 0U, 1U, 0x1BU);
    const auto high4l = pixel_location(0U, 0U, 0U, 1U, 0x24U);
    const auto high4h = pixel_location(0U, 0U, 0U, 1U, 0x2CU);
    check(z32.byte == 0x1800U && z16.byte == 0x1800U && high8.bits == 8U && high8.shift == 24U &&
          high4l.bits == 4U && high4l.shift == 24U &&
          high4h.bits == 4U && high4h.shift == 28U,
          "GS depth and high-index formats apply the PCSX2 XOR and bit-lane offsets");
    check(pcsx360::gs_detail::clutTableT32I8[2] == 4U &&
          pcsx360::gs_detail::clutTableT32I4[2] == 4U &&
          pcsx360::gs_detail::clutTableT16I8[2] == 8U,
          "GS CLUT permutations are sourced from PCSX2 reference tables");
}

void test_vif1_unpack_scalar_vector_formats_mask_and_modes() {
    pcsx360::EeCpu ee;
    ee.reset();
    ee.vu1().set_vf(0U, {});
    check(ee.vu1().write_data128(5U * 16U, {{0xDEADBEEFU, 2U, 3U, 4U}}) &&
          ee.vu1().write_data128(6U * 16U, {{0xAAAAAAAAU, 0U, 0U, 0U}}),
          "VIF UNPACK tests seed destination vectors for write-protect and mask-column checks");

    std::vector<std::uint8_t> stream;
    append_vif_command(stream, 0x01U, 0U, 0x0101U); // STCYCL CL=1, WL=1.
    append_vif_command(stream, 0x61U, 1U, 0U);      // S-16, signed, address 0.
    append_le16(stream, 0x8001U);
    append_le16(stream, 0U);

    append_vif_command(stream, 0x66U, 1U, 0x4001U); // V2-8, unsigned, address 1.
    stream.insert(stream.end(), {0x05U, 0xFAU, 0U, 0U});

    append_vif_command(stream, 0x69U, 1U, 2U);      // V3-16, signed, address 2.
    append_le16(stream, 0xFFFEU);
    append_le16(stream, 3U);
    append_le16(stream, 4U);
    append_le16(stream, 0U);

    append_vif_command(stream, 0x6FU, 1U, 3U);      // V4-5, address 3.
    append_le32(stream, 0x0000FFFFU);

    append_vif_command(stream, 0x30U, 0U, 0U);      // STROW.
    for (std::uint32_t value : {10U, 20U, 30U, 40U})
        append_le32(stream, value);
    append_vif_command(stream, 0x05U, 0U, 1U);      // STMOD OFFSET.
    append_vif_command(stream, 0x60U, 1U, 4U);       // S-32, address 4.
    append_le32(stream, 1U);

    append_vif_command(stream, 0x05U, 0U, 0U);      // STMOD NORMAL before the masked writes.
    append_vif_command(stream, 0x20U, 0U, 0U);      // STMASK: 4-byte mask follows.
    append_le32(stream, 3U);                        // Protect X in mask cycle 0.
    append_vif_command(stream, 0x7CU, 1U, 5U);      // Masked V4-32, address 5.
    for (std::uint32_t value : {100U, 200U, 300U, 400U})
        append_le32(stream, value);

    append_vif_command(stream, 0x31U, 0U, 0U);      // STCOL.
    for (std::uint32_t value : {1000U, 2000U, 3000U, 4000U})
        append_le32(stream, value);
    append_vif_command(stream, 0x20U, 0U, 0U);      // STMASK: use COL for X.
    append_le32(stream, 2U);
    append_vif_command(stream, 0x7CU, 1U, 6U);      // Masked V4-32, address 6.
    for (std::uint32_t value : {7U, 8U, 9U, 10U})
        append_le32(stream, value);

    append_vif_command(stream, 0x62U, 1U, 7U);      // S-8 signed, address 7.
    stream.insert(stream.end(), {0xFEU, 0U, 0U, 0U});

    append_vif_command(stream, 0x6DU, 1U, 8U);      // V4-16 signed, address 8.
    for (std::uint16_t value : {1U, 2U, 3U, 4U})
        append_le16(stream, value);

    append_vif_command(stream, 0x6EU, 1U, 9U);      // V4-8 signed, address 9.
    stream.insert(stream.end(), {5U, 6U, 7U, 8U});

    append_vif_command(stream, 0x64U, 1U, 10U);     // V2-32, address 10.
    append_le32(stream, 0x12345678U);
    append_le32(stream, 0xABCDEF01U);

    append_vif_command(stream, 0x65U, 1U, 11U);     // V2-16 signed, address 11.
    append_le16(stream, 0xFFFEU);
    append_le16(stream, 3U);

    append_vif_command(stream, 0x6AU, 1U, 12U);     // V3-8 signed, address 12.
    stream.insert(stream.end(), {1U, 2U, 3U, 0U});

    append_vif_command(stream, 0x68U, 1U, 13U);     // V3-32, address 13.
    append_le32(stream, 11U);
    append_le32(stream, 22U);
    append_le32(stream, 33U);

    check(ee.vif1().feed(std::span<const std::uint8_t>(stream.data(), 19U),
                         ee.vu1(), ee.gs()),
          "VIF1 accepts a fragmented prefix of mixed UNPACK command formats");
    check(ee.vif1().feed(std::span<const std::uint8_t>(stream.data() + 19U,
                         stream.size() - 19U), ee.vu1(), ee.gs()),
          "VIF1 resumes the mixed UNPACK stream after a DMA chunk boundary");

    pcsx360::VuVector value{};
    check(ee.vu1().read_data128(0U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{0xFFFF8001U, 0xFFFF8001U,
                                                      0xFFFF8001U, 0xFFFF8001U}},
          "VIF S-16 sign-extends and broadcasts the scalar into all four lanes");
    check(ee.vu1().read_data128(16U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{5U, 250U, 5U, 250U}},
          "VIF V2-8 unsigned unpack duplicates XY into ZW");
    check(ee.vu1().read_data128(32U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{0xFFFFFFFEU, 3U, 4U, 0U}},
          "VIF V3-16 unpacks XYZ and initializes its fourth lane");
    check(ee.vu1().read_data128(48U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{248U, 248U, 248U, 128U}},
          "VIF V4-5 expands its packed 5-bit channels to the VU register format");
    check(ee.vu1().read_data128(64U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{11U, 21U, 31U, 41U}},
          "VIF STMOD OFFSET adds the STROW vector to S-32 input");
    check(ee.vu1().read_data128(80U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{0xDEADBEEFU, 200U, 300U, 400U}},
          "VIF STMASK write-protect preserves selected destination lanes");
    check(ee.vu1().read_data128(96U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{1000U, 8U, 9U, 10U}},
          "VIF STCOL mask selects the current column value for a lane");

    check(ee.vu1().read_data128(112U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{0xFFFFFFFEU, 0xFFFFFFFEU,
                                                      0xFFFFFFFEU, 0xFFFFFFFEU}},
          "VIF S-8 sign-extends and broadcasts a signed byte");
    check(ee.vu1().read_data128(128U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{1U, 2U, 3U, 4U}},
          "VIF V4-16 expands all four signed halfword components");
    check(ee.vu1().read_data128(144U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{5U, 6U, 7U, 8U}},
          "VIF V4-8 expands all four signed byte components");
    check(ee.vu1().read_data128(160U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{0x12345678U, 0xABCDEF01U,
                                                      0x12345678U, 0xABCDEF01U}},
          "VIF V2-32 duplicates the first two values into ZW");
    check(ee.vu1().read_data128(176U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{0xFFFFFFFEU, 3U,
                                                      0xFFFFFFFEU, 3U}},
          "VIF V2-16 sign-extends and duplicates both components");
    check(ee.vu1().read_data128(192U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{1U, 2U, 3U, 0U}},
          "VIF V3-8 expands XYZ from byte components");
    check(ee.vu1().read_data128(208U, value) &&
          value.lane == std::array<std::uint32_t, 4>{{11U, 22U, 33U, 0U}},
          "VIF V3-32 expands XYZ from 32-bit components");
    check(ee.vif1().counters().unpack_commands == 14U &&
          ee.vif1().counters().unpack_vectors == 14U &&
          ee.vif1().counters().unsupported_commands == 0U,
          "VIF1 reports all implemented unpack formats without unsupported commands");
}

void test_gs_clut8_sampling_and_bilinear_filter() {
    pcsx360::GraphicsSynthesizer gs;
    pcsx360::GifTransfer transfer{};
    transfer.id = 0x556U;
    const auto ad = [](std::uint64_t value, std::uint8_t address) {
        return pcsx360::GifQword{{static_cast<std::uint32_t>(value),
            static_cast<std::uint32_t>(value >> 32U), address, 0U}};
    };
    const auto make_ad_packet = [&](const std::vector<std::pair<std::uint8_t, std::uint64_t>>& regs) {
        pcsx360::GifPacket packet{};
        packet.tag.format = pcsx360::GifFormat::Packed;
        packet.tag.nloop = static_cast<std::uint16_t>(regs.size());
        packet.tag.nreg = 1U;
        packet.tag.registers[0] = 0x0EU;
        packet.tag.payload_qwords = regs.size();
        for (const auto& [address, value] : regs)
            packet.payload.push_back(ad(value, address));
        return packet;
    };

    const std::uint64_t palette_blit =
        (100ULL << 32U) | (1ULL << 48U); // DBP=100, DBW=1, PSMCT32.
    const std::uint64_t palette_region = 16ULL | (1ULL << 32U);
    const std::uint64_t texture_blit =
        (1ULL << 32U) | (2ULL << 48U) | (0x13ULL << 56U); // DBP=1, DBW=2, PSMT8.
    const std::uint64_t texture_region = 2ULL | (2ULL << 32U);

    pcsx360::GifPacket palette_image{};
    palette_image.tag.format = pcsx360::GifFormat::Image;
    palette_image.tag.nloop = 4U;
    palette_image.tag.payload_qwords = 4U;
    std::array<std::uint32_t, 16> palette{};
    palette[0] = 0xFFFF0000U; // Blue.
    palette[1] = 0xFF00FF00U; // Green.
    palette[4] = 0xFF0000FFU; // Red (T32I8 index 2 permutes to CLUT slot 4).
    palette[5] = 0xFFFFFFFFU;
    for (std::size_t qword = 0; qword < 4U; ++qword)
        palette_image.payload.push_back({palette[qword * 4U], palette[qword * 4U + 1U],
                                         palette[qword * 4U + 2U], palette[qword * 4U + 3U]});

    pcsx360::GifPacket texture_image{};
    texture_image.tag.format = pcsx360::GifFormat::Image;
    texture_image.tag.nloop = 1U;
    texture_image.tag.payload_qwords = 1U;
    texture_image.payload.push_back({0x03020100U, 0U, 0U, 0U});

    pcsx360::GifPacket triangle{};
    triangle.tag.format = pcsx360::GifFormat::Packed;
    triangle.tag.nloop = 3U;
    triangle.tag.nreg = 3U;
    triangle.tag.pre = true;
    triangle.tag.prim = 3U | (1U << 4U);
    triangle.tag.registers[0] = 1U; // RGBAQ
    triangle.tag.registers[1] = 3U; // UV
    triangle.tag.registers[2] = 5U; // XYZ2
    triangle.tag.payload_qwords = 9U;
    const std::array<std::uint32_t, 3> xy{{
        1600U | (1600U << 16U), 2112U | (1600U << 16U), 1600U | (2112U << 16U)
    }};
    const std::array<std::uint32_t, 3> uv{{0U, 32U, 32U << 16U}};
    for (std::size_t vertex = 0; vertex < 3U; ++vertex) {
        triangle.payload.push_back({0xFFFFFFFFU, 0U, 0U, 0U});
        triangle.payload.push_back({uv[vertex], 0U, 0U, 0U});
        triangle.payload.push_back({xy[vertex], 0U, 0U, 0U});
    }

    const std::uint64_t tex0 = 1ULL | (2ULL << 14U) | (0x13ULL << 20U) |
        (1ULL << 26U) | (1ULL << 30U) | (1ULL << 34U) | (100ULL << 37U);
    transfer.packets = {
        make_ad_packet({{0x50U, palette_blit}, {0x51U, 0U},
                        {0x52U, palette_region}, {0x53U, 0U}}),
        palette_image,
        make_ad_packet({{0x50U, texture_blit}, {0x51U, 0U},
                        {0x52U, texture_region}, {0x53U, 0U}}),
        texture_image,
        make_ad_packet({{0x06U, tex0}, {0x14U, 0U}}),
        triangle
    };
    (void)gs.submit(pcsx360::GifPathId::Path1, transfer);
    (void)gs.service(128U);
    check(gs.pixel(123U, 102U) == 0xFF00FF00U,
          "PSMT8 texture sampling resolves indices through the CSM1 CLUT permutation");
    check(gs.counters().texture_upload_bytes == 68U,
          "PSMT8 and its CT32 palette are uploaded into swizzled GS local memory");

    pcsx360::GifTransfer linear{};
    linear.id = 0x557U;
    linear.packets = {
        make_ad_packet({{0x14U, 1ULL << 5U}}), // TEX1 MMAG=linear.
        triangle
    };
    (void)gs.submit(pcsx360::GifPathId::Path1, linear);
    (void)gs.service(64U);
    const std::uint32_t filtered = gs.pixel(108U, 108U);
    check((filtered & 0x000000FFU) != 0U &&
          ((filtered >> 8U) & 0xFFU) != 0U &&
          ((filtered >> 16U) & 0xFFU) != 0U,
          "GS bilinear filtering interpolates the four neighboring CLUT-resolved texels");
}

void test_gs_depth_test_alpha_test_and_blending() {
    const auto ad = [](std::uint64_t value, std::uint8_t address) {
        return pcsx360::GifQword{{static_cast<std::uint32_t>(value),
            static_cast<std::uint32_t>(value >> 32U), address, 0U}};
    };
    const auto make_ad_packet = [&](const std::vector<std::pair<std::uint8_t, std::uint64_t>>& regs) {
        pcsx360::GifPacket packet{};
        packet.tag.format = pcsx360::GifFormat::Packed;
        packet.tag.nloop = static_cast<std::uint16_t>(regs.size());
        packet.tag.nreg = 1U;
        packet.tag.registers[0] = 0x0EU;
        packet.tag.payload_qwords = regs.size();
        for (const auto& [address, value] : regs)
            packet.payload.push_back(ad(value, address));
        return packet;
    };
    const auto make_triangle = [](std::uint64_t prim, std::uint32_t color, std::uint32_t z) {
        pcsx360::GifPacket triangle{};
        triangle.tag.format = pcsx360::GifFormat::Packed;
        triangle.tag.nloop = 3U;
        triangle.tag.nreg = 2U;
        triangle.tag.pre = true;
        triangle.tag.prim = prim;
        triangle.tag.registers[0] = 1U;
        triangle.tag.registers[1] = 5U;
        triangle.tag.payload_qwords = 6U;
        const std::array<std::uint32_t, 3> xy{{
            1600U | (1600U << 16U), 3200U | (1600U << 16U), 1600U | (3200U << 16U)
        }};
        for (std::size_t vertex = 0; vertex < 3U; ++vertex) {
            triangle.payload.push_back({color, 0U, 0U, 0U});
            triangle.payload.push_back({xy[vertex], z, 0U, 0U});
        }
        return triangle;
    };

    pcsx360::GraphicsSynthesizer depth_gs;
    pcsx360::GifTransfer depth_first{};
    depth_first.id = 0x558U;
    depth_first.packets = {
        make_ad_packet({{0x4EU, 1ULL}, {0x47U, (1ULL << 16U) | (3ULL << 17U)}}),
        make_triangle(3U, 0xFF00FF00U, 100U)
    };
    check(depth_gs.submit(pcsx360::GifPathId::Path1, depth_first),
          "GS accepts depth state and first triangle transfer");
    (void)depth_gs.service(128U);
    const std::uint32_t first_depth_pixel = depth_gs.pixel(120U, 120U);
    std::cerr << "DEBUG depth-first TEST=0x" << std::hex << depth_gs.register_value(0x47U)
              << " ZBUF=0x" << depth_gs.register_value(0x4EU)
              << " FRAME=0x" << depth_gs.register_value(0x4CU)
              << " pixel=" << first_depth_pixel
              << std::dec << " fragments=" << depth_gs.counters().fragments << "\\n";
    check(first_depth_pixel == 0xFF00FF00U,
          "GS accepts the first fragment when the depth buffer is initially zero");

    pcsx360::GifTransfer depth_second{};
    depth_second.id = 0x55BU;
    depth_second.packets = {make_triangle(3U, 0xFFFF0000U, 50U)};
    check(depth_gs.submit(pcsx360::GifPathId::Path1, depth_second),
          "GS accepts a second triangle with a smaller Z value");
    (void)depth_gs.service(128U);
    check(depth_gs.pixel(120U, 120U) == 0xFF00FF00U,
          "GS GREATER depth test rejects the second triangle behind the stored depth");

    pcsx360::GraphicsSynthesizer blend_gs;
    pcsx360::GifTransfer blend_transfer{};
    blend_transfer.id = 0x559U;
    blend_transfer.packets = {
        make_ad_packet({{0x42U, 0x44U}}), // (Cs-Cd)*As/128 + Cd.
        make_triangle(3U, 0xFF00FF00U, 100U),
        make_triangle(3U | (1ULL << 6U), 0x400000FFU, 90U)
    };
    (void)blend_gs.submit(pcsx360::GifPathId::Path1, blend_transfer);
    (void)blend_gs.service(128U);
    check(blend_gs.pixel(120U, 120U) == 0x4000807FU,
          "GS ALPHA register blends source red and destination green at half alpha");

    pcsx360::GifTransfer alpha_transfer{};
    alpha_transfer.id = 0x55AU;
    alpha_transfer.packets = {
        make_ad_packet({{0x47U, 1ULL | (4ULL << 1U) | (65ULL << 4U)}}),
        make_triangle(3U, 0x40FFFF00U, 80U)
    };
    (void)blend_gs.submit(pcsx360::GifPathId::Path1, alpha_transfer);
    (void)blend_gs.service(64U);
    check(blend_gs.pixel(120U, 120U) == 0x4000807FU,
          "GS alpha test with AFAIL=KEEP rejects a fragment without changing the framebuffer");
}


void test_vif1_stcycl_skips_unwritten_destination_vectors() {
    pcsx360::EeCpu ee;
    ee.reset();
    pcsx360::VuVector sentinel{{0xAAAAAAAAU, 0xBBBBBBBBU, 0xCCCCCCCCU, 0xDDDDDDDDU}};
    check(ee.vu1().write_data128(20U * 16U, {{0U, 0U, 0U, 0U}}) &&
          ee.vu1().write_data128(21U * 16U, sentinel) &&
          ee.vu1().write_data128(22U * 16U, {{0U, 0U, 0U, 0U}}),
          "STCYCL test seeds sequential VU1 destination vectors");

    std::array<std::uint8_t, 40> stream{};
    store_le32(stream, 0U, 0x01000102U); // STCYCL CL=2, WL=1.
    store_le32(stream, 4U, 0x6C020014U); // UNPACK V4_32, NUM=2, address=20.
    for (std::size_t lane = 0U; lane < 4U; ++lane) {
        store_le32(stream, 8U + lane * 4U, static_cast<std::uint32_t>(lane + 1U));
        store_le32(stream, 24U + lane * 4U, static_cast<std::uint32_t>(lane + 11U));
    }
    check(ee.vif1().feed(stream, ee.vu1(), ee.gs()),
          "VIF1 accepts STCYCL with a one-vector write window and two-vector cycle");
    pcsx360::VuVector first{}, skipped{}, second{};
    check(ee.vu1().read_data128(20U * 16U, first) &&
          first.lane == std::array<std::uint32_t, 4>{{1U, 2U, 3U, 4U}},
          "STCYCL writes the first vector at the starting address");
    check(ee.vu1().read_data128(21U * 16U, skipped) &&
          skipped.lane == sentinel.lane,
          "STCYCL leaves the CL-WL skipped VU1 vector untouched");
    check(ee.vu1().read_data128(22U * 16U, second) &&
          second.lane == std::array<std::uint32_t, 4>{{11U, 12U, 13U, 14U}},
          "STCYCL advances the destination by CL before writing the next vector");
}

void test_vif1_unpack_v4_32_to_vu1_data_memory() {
    pcsx360::EeCpu ee;
    ee.reset();
    std::array<std::uint8_t, 20> stream{};
    store_le32(stream, 0U, 0x6C010005U); // UNPACK V4_32, NUM=1, address=5
    store_le32(stream, 4U, 0x3F800000U);
    store_le32(stream, 8U, 0x40000000U);
    store_le32(stream, 12U, 0x40400000U);
    store_le32(stream, 16U, 0x40800000U);
    check(ee.vif1().feed(stream, ee.vu1(), ee.gs()),
          "VIF1 accepts a V4_32 UNPACK command");
    pcsx360::VuVector value{};
    check(ee.vu1().read_data128(0x50U, value) &&
          value.lane[0] == 0x3F800000U &&
          value.lane[1] == 0x40000000U &&
          value.lane[2] == 0x40400000U &&
          value.lane[3] == 0x40800000U &&
          ee.vif1().counters().unpack_vectors == 1U,
          "VIF1 UNPACK writes one complete vector into VU1 data memory");
}

void test_dmac_gif_chain_path3() {
    pcsx360::Ps2Memory memory;
    pcsx360::EeCpu ee;
    ee.reset();

    std::array<std::uint32_t, 28> gif_words{};
    gif_words[0] = 3U | 0x8000U;
    gif_words[1] = (1U << 14U) | (3U << 15U) | (2U << 28U);
    gif_words[2] = 0x51U;
    const std::array<std::uint32_t, 3> xs{{1600U, 3200U, 1600U}};
    const std::array<std::uint32_t, 3> ys{{1600U, 1600U, 3200U}};
    for (std::size_t vertex = 0; vertex < 3U; ++vertex) {
        gif_words[4U + vertex * 8U] = 0xFF00FF00U;
        gif_words[8U + vertex * 8U] =
            xs[vertex] | (ys[vertex] << 16U);
    }

    constexpr std::uint32_t chain_base = 0x2000U;
    check(memory.write128(chain_base, 7U | (1U << 28U), 0U),
          "DMAC CNT chain tag declares seven following GIF qwords");
    for (std::size_t qword = 0; qword < 7U; ++qword) {
        const std::size_t offset = qword * 4U;
        const std::uint64_t low = static_cast<std::uint64_t>(gif_words[offset]) |
                                  (static_cast<std::uint64_t>(gif_words[offset + 1U]) << 32U);
        const std::uint64_t high = static_cast<std::uint64_t>(gif_words[offset + 2U]) |
                                   (static_cast<std::uint64_t>(gif_words[offset + 3U]) << 32U);
        check(memory.write128(chain_base + 16U + static_cast<std::uint32_t>(qword * 16U),
                              low, high),
              "DMAC chain payload qword is stored in main RAM");
    }
    const std::uint32_t end_tag_address = chain_base + 16U + 7U * 16U;
    check(memory.write128(end_tag_address, 7U << 28U, 0U),
          "DMAC chain terminates at an END tag");

    check(memory.write32(pcsx360::Dmac::kGifChannelBase,
                         pcsx360::Dmac::kChcrStr | (1U << 2U)) &&
          memory.write32(pcsx360::Dmac::kGifChannelBase + 0x30U, chain_base),
          "EE starts GIF channel DMA in chain mode");
    check(ee.service_dma(memory, 32U) == 7U,
          "GIF DMA follows CNT payload qwords and consumes the END tag");
    ee.service_graphics(64U);
    check(ee.dmac().counters().chain_tags == 2U &&
          ee.dmac().counters().gif_qwords == 7U,
          "DMAC processes both CNT and END chain tags");
    check(ee.gs().pixel(120U, 120U) == 0xFF00FF00U &&
          ee.gs().counters().primitives == 1U,
          "GIF channel Path 3 feeds the GS and draws a green triangle");
}

void test_gs_texture_upload_and_sampling() {
    pcsx360::GraphicsSynthesizer gs;
    pcsx360::GifTransfer transfer{};
    transfer.id = 0x555U;

    pcsx360::GifPacket setup{};
    setup.tag.format = pcsx360::GifFormat::Packed;
    setup.tag.nloop = 5U;
    setup.tag.nreg = 1U;
    setup.tag.registers[0] = 0x0EU; // A+D
    setup.tag.payload_qwords = 5U;
    const auto ad = [](std::uint64_t value, std::uint8_t address) {
        return pcsx360::GifQword{{
            static_cast<std::uint32_t>(value),
            static_cast<std::uint32_t>(value >> 32U),
            address, 0U
        }};
    };
    const std::uint64_t bitbltbuf = 1ULL << 48U; // DBW=1, PSMCT32, DBP=0.
    const std::uint64_t trxreg = 2ULL | (2ULL << 32U);
    const std::uint64_t tex0 = (1ULL << 14U) | (1ULL << 26U) |
                              (1ULL << 30U) | (1ULL << 34U);
    setup.payload = {
        ad(bitbltbuf, 0x50U),
        ad(0U, 0x51U),
        ad(trxreg, 0x52U),
        ad(0U, 0x53U),
        ad(tex0, 0x06U)
    };

    pcsx360::GifPacket image{};
    image.tag.format = pcsx360::GifFormat::Image;
    image.tag.nloop = 1U;
    image.tag.payload_qwords = 1U;
    image.payload.push_back({0xFF0000FFU, 0xFF00FF00U,
                             0xFFFF0000U, 0xFFFFFFFFU});

    pcsx360::GifPacket triangle{};
    triangle.tag.format = pcsx360::GifFormat::Packed;
    triangle.tag.nloop = 3U;
    triangle.tag.nreg = 3U;
    triangle.tag.pre = true;
    triangle.tag.prim = 3U | (1U << 4U); // Triangle list + texture mapping.
    triangle.tag.registers[0] = 1U; // RGBAQ
    triangle.tag.registers[1] = 3U; // UV
    triangle.tag.registers[2] = 5U; // XYZ2
    triangle.tag.payload_qwords = 9U;
    const std::array<std::uint32_t, 3> xy{{
        1600U | (1600U << 16U),
        2112U | (1600U << 16U),
        1600U | (2112U << 16U)
    }};
    const std::array<std::uint32_t, 3> uv{{0U, 32U, 32U << 16U}};
    for (std::size_t vertex = 0; vertex < 3U; ++vertex) {
        triangle.payload.push_back({0xFFFFFFFFU, 0U, 0U, 0U});
        triangle.payload.push_back({uv[vertex], 0U, 0U, 0U});
        triangle.payload.push_back({xy[vertex], 0U, 0U, 0U});
    }

    transfer.packets = {setup, image, triangle};
    transfer.qword_count = 1U + 5U + 1U + 1U + 9U;
    check(gs.submit(pcsx360::GifPathId::Path1, transfer),
          "GS accepts A+D texture setup, IMAGE upload and textured triangle packets");
    (void)gs.service(64U);
    check(gs.counters().texture_upload_bytes == 16U,
          "IMAGE payload uploads all four RGBA32 texels into GS local memory");
    check(gs.counters().texture_samples > 0U,
          "textured rasterization invokes the GS texture sampler");
    check(gs.pixel(123U, 102U) == 0xFF00FF00U,
          "UV interpolation samples the green texel in the uploaded texture");
}

void test_vu_xgkick_cycle_budget_and_end_interlock() {
    pcsx360::VectorUnit vu1(true);
    const pcsx360::GifQword tag{{0x8002U, 1U << 28U, 0xEU, 0U}};
    const pcsx360::GifQword payload{{1U, 2U, 3U, 4U}};
    check(vu1.write_data128(0U, {{tag[0], tag[1], tag[2], tag[3]}}) &&
          vu1.write_data128(0x10U, {{payload[0], payload[1], payload[2], payload[3]}}) &&
          vu1.write_data128(0x20U, {{payload[0], payload[1], payload[2], payload[3]}}),
          "VU1 stores a three-qword GIF transfer");
    vu1.set_vi(3U, 0U);

    std::array<std::uint8_t, 24> program{};
    const std::uint32_t xgkick = (60U << 25U) | (27U << 6U) | (3U << 11U) | 60U;
    store_le32(program, 0U, xgkick);
    store_le32(program, 12U, 0x40000000U);
    check(vu1.load_micro_program(program) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed,
          "VU1 issues XGKICK and begins the transfer cycle reservation");
    const std::uint64_t after_kick_issue = vu1.micro_cycles();
    check(vu1.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu1.step_micro() == pcsx360::VuStepStatus::Ended &&
          vu1.micro_cycles() >= after_kick_issue + 6U,
          "VU end waits for the two-cycle-per-qword XGKICK transfer timing");
}

void test_vu1_xgkick_uses_shared_ee_vpu_status() {
    pcsx360::EeCpu ee;
    ee.reset();

    const pcsx360::GifQword gif_tag{{0x8001U, 1U << 28U, 0xEU, 0U}};
    const pcsx360::GifQword gif_payload{{0x11112222U, 0x33334444U,
                                         0x55556666U, 0x77778888U}};
    check(ee.vu1().write_data128(0U, {{gif_tag[0], gif_tag[1], gif_tag[2], gif_tag[3]}}) &&
          ee.vu1().write_data128(0x10U, {{gif_payload[0], gif_payload[1],
                                         gif_payload[2], gif_payload[3]}}),
          "EE-owned VU1 stores the GIFtag and payload in its private data memory");
    ee.vu1().set_vi(3U, 0U);

    std::array<std::uint8_t, 8> program{};
    const std::uint32_t xgkick = (60U << 25U) | (27U << 6U) | (3U << 11U) | 60U;
    store_le32(program, 0U, xgkick);
    check(ee.vu1().load_micro_program(program) &&
          (ee.vu0().control(29U) & 0x0100U) != 0U,
          "VU1 start marks the shared EE VPU_STAT VU1-running bit");
    check(ee.vu1().step_micro() == pcsx360::VuStepStatus::Executed &&
          ee.vu1().xgkick_pending() &&
          (ee.vu0().control(29U) & (1U << 12U)) != 0U &&
          ee.vu1().control(29U) == ee.vu0().control(29U),
          "VU1 XGKICK raises the shared EE-visible VPU_STAT BUSY bit");
    ee.service_graphics(16U);
    check(!ee.vu1().xgkick_pending() &&
          (ee.vu0().control(29U) & (1U << 12U)) == 0U,
          "GIF acknowledgement clears the shared VPU_STAT BUSY bit");
}

void test_vu_vf_interlocks_and_dual_issue_bypass() {
    pcsx360::VectorUnit vu1(true);
    std::array<std::uint8_t, 16> program{};
    const std::uint32_t vadd = (15U << 21U) | (2U << 16U) |
                               (1U << 11U) | (3U << 6U) | 40U;
    const std::uint32_t sq_fs3 = (1U << 25U) | (15U << 21U) | (3U << 11U);
    store_le32(program, 0U, 0U);
    store_le32(program, 4U, vadd);
    store_le32(program, 8U, sq_fs3);
    store_le32(program, 12U, 0U);
    vu1.set_vf(1U, {{0x3F800000U, 0x40000000U, 0x40400000U, 0x40800000U}});
    vu1.set_vf(2U, {{0x40000000U, 0x40400000U, 0x40800000U, 0x40A00000U}});
    check(vu1.load_micro_program(program) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed,
          "VU1 issues an upper FMAC operation");
    const std::uint64_t after_issue = vu1.micro_cycles();
    check(vu1.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu1.micro_cycles() >= after_issue + 4U,
          "VU1 VF read-after-write interlock charges the FMAC latency");

    // A dependent ADDq must wait for DIV to publish the new Q value.
    vu1.reset();
    std::array<std::uint8_t, 8> div_program{};
    const std::uint32_t div = (60U << 25U) | (14U << 6U) |
                              (2U << 16U) | (1U << 11U) | 60U;
    store_le32(div_program, 0U, div);
    store_le32(div_program, 4U, 0U);
    vu1.set_vf(1U, {{0x40C00000U, 0U, 0U, 0U}});
    vu1.set_vf(2U, {{0x40000000U, 0U, 0U, 0U}});
    check(vu1.load_micro_program(div_program) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed && vu1.q() == 0U,
          "VU1 DIV holds Q in the FDIV pipe before a dependent upper operation");
    std::array<std::uint8_t, 8> addq_program{};
    const std::uint32_t addq = (15U << 21U) | (1U << 11U) |
                               (3U << 6U) | 32U; // ADDq VF3,VF1,Q
    store_le32(addq_program, 0U, 0U);
    store_le32(addq_program, 4U, addq);
    check(vu1.load_micro_program(addq_program) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu1.q() == 0x40400000U && vu1.vf(3U).lane[0] == 0x41100000U &&
          vu1.micro_cycles() == 8U,
          "VU1 upper ADDq stalls exactly until Q's eight-cycle retirement boundary");

    // Lower-table upper operations read only the selected VF scalar lane.
    vu1.reset();
    std::array<std::uint8_t, 8> addx_program{};
    const std::uint32_t addx = (15U << 21U) | (3U << 16U) |
                               (1U << 11U) | 60U; // ADDx ACC, VF1, VF3.x
    store_le32(addx_program, 0U, 0U);
    store_le32(addx_program, 4U, vadd);
    vu1.set_vf(1U, {{0x3F800000U, 0x40000000U, 0x40400000U, 0x40800000U}});
    vu1.set_vf(2U, {{0x40000000U, 0x40400000U, 0x40800000U, 0x40A00000U}});
    check(vu1.load_micro_program(addx_program) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed,
          "VU1 upper FMAC produces the VF source used by a T3 upper instruction");
    const std::uint64_t before_addx = vu1.micro_cycles();
    std::array<std::uint8_t, 8> addx_consumer{};
    store_le32(addx_consumer, 0U, 0U);
    store_le32(addx_consumer, 4U, addx);
    check(vu1.load_micro_program(addx_consumer) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu1.micro_cycles() >= before_addx + 4U,
          "VU1 T3 upper scalar-lane read stalls on the matching VF writeback");

    // A STATUS producer followed by FSEQ observes the retired value, not stale flags.
    vu1.reset();
    std::array<std::uint8_t, 16> status_program{};
    const std::uint32_t fsset_status = (21U << 25U) | 0x040U;
    const std::uint32_t fseq_status = (20U << 25U) | (2U << 16U) | 0x040U;
    store_le32(status_program, 0U, fsset_status);
    store_le32(status_program, 4U, 0U);
    store_le32(status_program, 8U, fseq_status);
    store_le32(status_program, 12U, 0U);
    check(vu1.load_micro_program(status_program) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed,
          "VU1 FSSET writes the STATUS pipeline");
    const std::uint64_t before_fseq = vu1.micro_cycles();
    check(vu1.step_micro() == pcsx360::VuStepStatus::Executed &&
          vu1.vi(2U) == 1U && vu1.micro_cycles() >= before_fseq + 4U,
          "VU1 FSEQ interlocks with STATUS writeback and sees the new flag word");

    vu1.reset();
    std::array<std::uint8_t, 8> dual{};
    const std::uint32_t sq = (1U << 25U) | (15U << 21U) | (3U << 11U);
    store_le32(dual, 0U, sq);
    store_le32(dual, 4U, vadd);
    vu1.set_vf(1U, {{0x3F800000U, 0x40000000U, 0x40400000U, 0x40800000U}});
    vu1.set_vf(2U, {{0x40000000U, 0x40400000U, 0x40800000U, 0x40A00000U}});
    vu1.set_vf(3U, {{0x41200000U, 0x41400000U, 0x41600000U, 0x41800000U}});
    check(vu1.load_micro_program(dual) &&
          vu1.step_micro() == pcsx360::VuStepStatus::Executed,
          "VU dual-issue upper/lower pair executes");
    std::uint32_t stored = 0U;
    check(vu1.read_data32(0U, stored) && stored == 0x41200000U &&
          vu1.vf(3U).lane[0] == 0x40400000U,
          "VU lower SQ reads the pre-issue VF value while upper writes the new value");
}

void test_guest_runner_continues_through_bios_exception_vector() {
    pcsx360::Ps2Memory memory;
    std::array<std::uint8_t, 0x500> bios{};
    store_le32(bios, 0x000U, encode_cop0(4U, 1U, pcsx360::EeCpu::kCp0Status));
    store_le32(bios, 0x004U, 0x42000000U); // Reserved COP0 function.
    store_le32(bios, 0x380U, encode_i(0x09U, 0U, 2U, 9U));
    store_le32(bios, 0x384U, 0U);
    check(memory.load_bios(bios), "exception-continuation BIOS image loads");
    pcsx360::EeCpu cpu;
    cpu.reset_for_bios_boot();
    cpu.set_reg(1U, 0x70400000U);
    const auto result = cpu.run_guest(memory, 4U);
    check(result.instructions == 4U && result.exceptions == 1U &&
          result.status == pcsx360::EeStepStatus::Executed,
          "BIOS guest runner catches an exception and continues at the vector");
    check(cpu.reg(2U) == 9U && cpu.pc() == 0xBFC00388U,
          "BIOS exception handler executes after Reserved Instruction entry");
}


void test_sparse_mmio_aliases_and_early_gs_csr_stub() {
    pcsx360::Ps2Memory memory(0x1000U);
    check(memory.write32(0x10003C10U, 0x12345678U),
          "EE MMIO accepts register writes outside main RAM");
    std::uint32_t value = 0U;
    check(memory.read32(0xB0003C10U, value) && value == 0x12345678U,
          "EE MMIO register is visible through the KSEG1 alias");
    check(memory.write16(0xB0003C12U, 0xABCDU) &&
          memory.read32(0x10003C10U, value) && value == 0xABCD5678U,
          "MMIO subword writes merge into the correct register lanes");

    check(memory.write64(0xB2001000U, 0x200U),
          "GS CSR reset write is accepted through KSEG1");
    check(memory.read32(0x12001000U, value) && value == 0x00010200U,
          "early BIOS sees GS CSR.SIGNAL asserted while other written bits are preserved");
    check(memory.mmio_read_count() >= 3U && memory.mmio_write_count() == 3U &&
          memory.mmio_registers_used() == 2U &&
          memory.last_mmio_address() == 0x12001000U,
          "MMIO access counters and last-address diagnostics are tracked");
    check(memory.read32(0x10003C18U, value) && value == 0U &&
          memory.mmio_unmapped_read_count() == 1U &&
          memory.last_unmapped_mmio_address() == 0x10003C18U,
          "unmapped EE MMIO reads preserve open-bus zero and expose diagnostics");

    const std::uint64_t reads_before_qword = memory.mmio_read_count();
    const std::uint64_t writes_before_qword = memory.mmio_write_count();
    std::uint64_t qword_low = 0U, qword_high = 0U;
    check(!memory.write128(0x1000FFF0U, 0x1122334455667788ULL, 0x99AABBCCDDEEFF00ULL),
          "128-bit MMIO writes are rejected before either half is changed");
    check(!memory.read128(0x1000FFF0U, qword_low, qword_high),
          "128-bit MMIO reads are rejected as a whole transaction");
    check(memory.mmio_read_count() == reads_before_qword &&
          memory.mmio_write_count() == writes_before_qword &&
          memory.read32(0x1000FFF0U, value) && value == 0U,
          "rejected qword MMIO transactions have no partial register effects");
    check(!memory.read32(0x10010000U, value),
          "addresses outside the initial EE MMIO aperture still fault");
}

void test_bios_mmio_polling_path() {
    pcsx360::Ps2Memory memory;
    std::array<std::uint8_t, 0x100> bios{};
    store_le32(bios, 0x00U, encode_i(0x0FU, 0U, 8U, 0xB200U));       // LUI t0,B200
    store_le32(bios, 0x04U, encode_i(0x0DU, 8U, 8U, 0x1000U));      // ORI t0,t0,1000
    store_le32(bios, 0x08U, encode_i(0x09U, 0U, 9U, 0x0200U));      // ADDIU t1,zero,200
    store_le32(bios, 0x0CU, encode_i(0x3FU, 8U, 9U, 0U));           // SD t1,0(t0)
    store_le32(bios, 0x10U, encode_i(0x23U, 8U, 10U, 0U));           // LW t2,0(t0)
    store_le32(bios, 0x14U, encode_r(0U, 10U, 10U, 0x02U, 16U));     // SRL t2,t2,16
    store_le32(bios, 0x18U, encode_i(0x0CU, 10U, 10U, 0x00FFU));    // ANDI t2,t2,FF
    store_le32(bios, 0x1CU, encode_i(0x09U, 0U, 11U, 1U));           // ADDIU t3,zero,1
    store_le32(bios, 0x20U, encode_i(0x05U, 10U, 11U, 2U));          // BNE t2,t3,+2
    store_le32(bios, 0x24U, 0U);                                     // Delay slot
    store_le32(bios, 0x28U, encode_i(0x09U, 0U, 4U, 42U));           // ADDIU a0,zero,42
    check(memory.load_bios(bios), "GS CSR polling BIOS stub is mapped");
    pcsx360::EeCpu cpu;
    cpu.reset_for_bios_boot();
    const auto result = cpu.run_guest(memory, 11U);
    check(result.instructions == 11U && result.exceptions == 0U &&
          cpu.reg(4U) == 42U,
          "BIOS leaves its GS CSR polling loop when the bring-up status stub signals ready");
    check(memory.mmio_read_count() != 0U && memory.mmio_write_count() != 0U,
          "BIOS guest execution records its GS MMIO traffic");
}

void test_bios_rom_mapping_and_boot() {
    pcsx360::Ps2Memory memory;
    std::array<std::uint8_t, 0x500> bios{};
    store_le32(bios, 0x000U, encode_cop0(4U, 1U, pcsx360::EeCpu::kCp0Status)); // MTC0 Status
    store_le32(bios, 0x004U, 0x42000000U); // Reserved COP0 operation after ERL is cleared
    store_le32(bios, 0x200U, encode_i(0x09U, 0U, 3U, 11U));
    store_le32(bios, 0x380U, encode_i(0x09U, 0U, 2U, 9U));
    store_le32(bios, 0x400U, 0x42000018U);                 // ERET
    check(memory.load_bios(bios), "user BIOS image is accepted into the ROM window");
    check(memory.bios_loaded() && memory.bios_size() == bios.size(),
          "BIOS image size and loaded state are exposed");

    // Exercise the same stdio-backed loader used by the Xbox title.
    constexpr const char* file_path = "pcsx360-bios-loader-test.bin";
    std::FILE* file = std::fopen(file_path, "wb");
    bool file_written = false;
    if (file != nullptr) {
        const bool bytes_written = std::fwrite(bios.data(), 1U, bios.size(), file) == bios.size();
        const bool file_closed = std::fclose(file) == 0;
        file_written = bytes_written && file_closed;
    }
    pcsx360::Ps2Memory file_memory;
    const bool file_loaded = file_written && file_memory.load_bios_file(file_path) &&
                             file_memory.bios_size() == bios.size();
    check(file_loaded, "BIOS file loader reads a user-supplied ROM image");
    (void)std::remove(file_path);

    std::uint32_t physical = 0, cached = 0, uncached = 0;
    const bool physical_read = memory.read32(pcsx360::Ps2Memory::kBiosPhysicalBase, physical);
    const bool cached_read = memory.read32(0x9FC00000U, cached);
    const bool uncached_read = memory.read32(0xBFC00000U, uncached);
    const std::uint32_t first_instruction = encode_cop0(4U, 1U, pcsx360::EeCpu::kCp0Status);
    check(physical_read && cached_read && uncached_read &&
          physical == cached && cached == uncached && physical == first_instruction,
          "BIOS ROM is visible at physical, KSEG0 and KSEG1 aliases");
    check(!memory.write32(pcsx360::Ps2Memory::kBiosPhysicalBase, 0U) &&
          !memory.write32(0xBFC00000U, 0U),
          "BIOS ROM rejects writes through physical and KSEG1 aliases");

    pcsx360::EeCpu cpu;
    cpu.reset_for_bios_boot();
    check(cpu.pc() == 0xBFC00000U && cpu.tlb_translation_enabled(),
          "BIOS reset starts at 0xBFC00000 with address translation enabled");
    check(cpu.cp0(pcsx360::EeCpu::kCp0Status) == 0x70400004U &&
          cpu.cp0(16U) == 0x00000440U && cpu.cp0(15U) == 0x00002E20U &&
          cpu.cp0(1U) == 47U && cpu.cp0(6U) == 0U,
          "BIOS reset initializes EE Status, Config, PRid, Random and Wired");
    cpu.set_reg(1U, 0x70400000U); // BIOS leaves ERL before normal exception handling.
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          (cpu.cp0(pcsx360::EeCpu::kCp0Status) & (1U << 2U)) == 0U,
          "EE fetches the reset instruction and clears ERL through MTC0 Status");
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::ReservedInstruction &&
          cpu.pc() == 0xBFC00380U,
          "BEV general exception redirects execution into the BIOS vector");
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed && cpu.reg(2U) == 9U,
          "EE fetches and executes an exception-vector instruction from BIOS ROM");

    // A TLB miss from the BIOS uses the bootstrap refill vector at BFC00200.
    bios.fill(0U);
    store_le32(bios, 0x000U, encode_i(0x23U, 5U, 4U, 0U)); // LW r4,0(r5)
    store_le32(bios, 0x200U, encode_i(0x09U, 0U, 3U, 11U));
    check(memory.load_bios(bios), "replacement BIOS image can be mapped");
    cpu.reset_for_bios_boot();
    cpu.set_reg(5U, 0x00800000U);
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::TlbLoad &&
          cpu.pc() == 0xBFC00200U,
          "BIOS TLB refill exception selects the bootstrap refill vector");
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed && cpu.reg(3U) == 11U,
          "TLB refill handler instruction is fetched from the BIOS ROM");
}

void test_tlb_all_48_entries_and_register_commands() {
    pcsx360::Ps2Memory memory;
    pcsx360::EeCpu cpu;
    cpu.reset_for_guest_boot(0x80000000U);
    std::size_t cursor = 0U;
    auto emit = [&](std::uint32_t instruction) {
        if (!memory.write32(static_cast<std::uint32_t>(cursor), instruction)) {
            check(false, "TLB test instruction is written to RAM");
            return false;
        }
        const auto status = cpu.step(memory);
        cursor += 4U;
        if (status != pcsx360::EeStepStatus::Executed)
            check(false, "TLB test instruction executes without exception");
        return status == pcsx360::EeStepStatus::Executed;
    };

    std::array<std::uint32_t, 48> entry_hi{};
    std::array<std::uint32_t, 48> entry_lo0{};
    std::array<std::uint32_t, 48> entry_lo1{};
    for (std::uint32_t index = 0; index < 48U; ++index) {
        entry_hi[index] = 0x10000000U + (index * 0x2000U) + (index + 1U);
        entry_lo0[index] = ((0x100U + index * 2U) << 6U) | 0x6U;
        entry_lo1[index] = ((0x101U + index * 2U) << 6U) | 0x6U;
        cpu.set_reg(1U, index);
        cpu.set_reg(2U, entry_hi[index]);
        cpu.set_reg(3U, entry_lo0[index]);
        cpu.set_reg(4U, entry_lo1[index]);
        if (!emit(encode_cop0(4U, 1U, 0U)) ||
            !emit(encode_cop0(4U, 2U, 10U)) ||
            !emit(encode_cop0(4U, 3U, 2U)) ||
            !emit(encode_cop0(4U, 4U, 3U)) ||
            !emit(0x42000002U)) // TLBWI
            return;
    }

    for (std::uint32_t index = 0; index < 48U; ++index) {
        cpu.set_reg(1U, entry_hi[index]);
        if (!emit(encode_cop0(4U, 1U, 10U)) || !emit(0x42000008U) ||
            !emit(encode_cop0(0U, 2U, 0U)))
            return;
        check(cpu.reg(2U) == index,
              "TLBP identifies each of the 48 independently installed TLB slots");
    }

    for (std::uint32_t index = 0; index < 48U; ++index) {
        cpu.set_reg(1U, index);
        if (!emit(encode_cop0(4U, 1U, 0U)) || !emit(0x42000001U) ||
            !emit(encode_cop0(0U, 2U, 10U)) ||
            !emit(encode_cop0(0U, 3U, 2U)) ||
            !emit(encode_cop0(0U, 4U, 3U)))
            return;
        check(cpu.reg(2U) == entry_hi[index],
              "TLBR restores EntryHi for every TLB entry");
        check(cpu.reg(3U) == entry_lo0[index] && cpu.reg(4U) == entry_lo1[index],
              "TLBR restores both EntryLo registers for every TLB entry");
    }
}

void test_tlb_asid_switching_and_page_mask_sizes() {
    pcsx360::Ps2Memory memory;
    pcsx360::EeCpu cpu;
    cpu.reset_for_guest_boot(0x80000000U);
    (void)memory.write32(0x1000U, 0x11112222U);
    (void)memory.write32(0x2000U, 0x33334444U);
    std::size_t cursor = 0U;
    auto emit = [&](std::uint32_t instruction) {
        const bool stored = memory.write32(static_cast<std::uint32_t>(cursor), instruction);
        const auto status = stored ? cpu.step(memory) : pcsx360::EeStepStatus::MemoryFault;
        cursor += 4U;
        return stored && status == pcsx360::EeStepStatus::Executed;
    };

    // Two entries share the same VPN but are selected by distinct ASIDs.
    cpu.set_reg(1U, 0U);
    cpu.set_reg(2U, 0x00400011U);
    cpu.set_reg(3U, (1U << 6U) | 0x6U);
    cpu.set_reg(4U, (1U << 6U) | 0x6U);
    check(emit(encode_cop0(4U, 1U, 0U)) &&
          emit(encode_cop0(4U, 2U, 10U)) &&
          emit(encode_cop0(4U, 3U, 2U)) &&
          emit(encode_cop0(4U, 4U, 3U)) && emit(0x42000002U),
          "first ASID-specific mapping is installed");
    cpu.set_reg(1U, 1U);
    cpu.set_reg(2U, 0x00400022U);
    cpu.set_reg(3U, (2U << 6U) | 0x6U);
    cpu.set_reg(4U, (2U << 6U) | 0x6U);
    check(emit(encode_cop0(4U, 1U, 0U)) &&
          emit(encode_cop0(4U, 2U, 10U)) &&
          emit(encode_cop0(4U, 3U, 2U)) &&
          emit(encode_cop0(4U, 4U, 3U)) && emit(0x42000002U),
          "second ASID-specific mapping is installed");

    cpu.set_reg(1U, 0x00400011U);
    cpu.set_reg(6U, 0x00400000U);
    check(emit(encode_cop0(4U, 1U, 10U)) &&
          emit(encode_i(0x23U, 6U, 7U, 0U)),
          "ASID 0x11 selects its own TLB translation");
    cpu.set_reg(1U, 0x00400022U);
    check(emit(encode_cop0(4U, 1U, 10U)) &&
          emit(encode_i(0x23U, 6U, 8U, 0U)),
          "ASID 0x22 switches to the second TLB translation");
    check(cpu.reg(7U) == 0x11112222U && cpu.reg(8U) == 0x33334444U,
          "ASID switching isolates same-VPN mappings to different physical pages");

    constexpr std::array<std::uint32_t, 7> masks{
        0x00000000U, 0x00006000U, 0x0001E000U, 0x0007E000U,
        0x001FE000U, 0x007FE000U, 0x01FFE000U
    };
    for (const std::uint32_t page_mask : masks) {
        const std::uint32_t page_size = ((page_mask | 0x1FFFU) + 1U) >> 1U;
        const std::uint32_t virtual_base = 0x04000000U;
        const std::uint32_t virtual_address = virtual_base + page_size + 0x40U;
        constexpr std::uint32_t even_pfn = 0x800U; // 8 MiB before page-size alignment.
        const std::uint32_t odd_pfn = even_pfn + (page_size >> 12U);
        const std::uint32_t physical_base = (odd_pfn << 12U) & ~(page_size - 1U);
        const std::uint32_t physical_address = physical_base + 0x40U;
        const std::uint32_t marker = 0xA5000000U | (page_size >> 12U);
        check(memory.write32(physical_address, marker),
              "physical backing word fits in the EE main RAM for each legal PageMask");

        cpu.reset_for_guest_boot(0x80000000U);
        cursor = 0U;
        cpu.set_reg(1U, page_mask);
        cpu.set_reg(2U, virtual_base | 0x34U);
        cpu.set_reg(3U, (even_pfn << 6U) | 0x6U);
        cpu.set_reg(4U, (odd_pfn << 6U) | 0x6U);
        cpu.set_reg(6U, virtual_address);
        const bool installed =
            emit(encode_cop0(4U, 1U, 5U)) &&
            emit(encode_cop0(4U, 2U, 10U)) &&
            emit(encode_cop0(4U, 3U, 2U)) &&
            emit(encode_cop0(4U, 4U, 3U)) &&
            emit(0x42000002U);
        const bool loaded = installed && emit(encode_i(0x23U, 6U, 7U, 0U));
        const std::uint64_t sign_extended_marker = 0xFFFFFFFF00000000ULL | marker;
        check(loaded && cpu.reg(7U) == sign_extended_marker,
              "legal PageMask selects the correct even/odd page and aligned PFN");
    }
}

void test_tlb_random_wired_and_tlbwr() {
    pcsx360::Ps2Memory memory;
    pcsx360::EeCpu cpu;
    cpu.reset_for_guest_boot(0x80000000U);
    std::size_t cursor = 0U;
    auto emit = [&](std::uint32_t instruction) {
        const bool stored = memory.write32(static_cast<std::uint32_t>(cursor), instruction);
        const auto status = stored ? cpu.step(memory) : pcsx360::EeStepStatus::MemoryFault;
        cursor += 4U;
        return stored && status == pcsx360::EeStepStatus::Executed;
    };

    // Install a wired entry in slot 5, then reserve slots 0 through 15.
    cpu.set_reg(1U, 5U);
    cpu.set_reg(2U, 0x22000011U);
    cpu.set_reg(3U, (0x30U << 6U) | 0x6U);
    cpu.set_reg(4U, (0x30U << 6U) | 0x6U);
    check(emit(encode_cop0(4U, 1U, 0U)) &&
          emit(encode_cop0(4U, 2U, 10U)) &&
          emit(encode_cop0(4U, 3U, 2U)) &&
          emit(encode_cop0(4U, 4U, 3U)) && emit(0x42000002U),
          "pinned TLB entry is installed with TLBWI");
    cpu.set_reg(1U, 16U);
    check(emit(encode_cop0(4U, 1U, 6U)) && cpu.cp0(6U) == 16U,
          "Wired reserves entries 0 through 15 and resets Random to the top slot");

    for (unsigned int i = 0; i < 3U; ++i) {
        cpu.set_reg(1U, i == 0U ? 0x33000033U :
                         (i == 1U ? ((0x40U << 6U) | 0x6U) : ((0x40U << 6U) | 0x6U)));
        const std::uint32_t rd = i == 0U ? 10U : (i == 1U ? 2U : 3U);
        check(emit(encode_cop0(4U, 1U, rd)),
              "TLBWR source registers are prepared");
    }
    const std::uint32_t expected_random_slot = cpu.cp0(1U) > cpu.cp0(6U)
        ? cpu.cp0(1U) - 1U : 47U;
    check(emit(0x42000006U), "TLBWR writes to the Random-selected replacement slot");

    // Probe the replacement and pinned entry after the write.
    cpu.set_reg(1U, 0x33000033U);
    check(emit(encode_cop0(4U, 1U, 10U)) &&
          emit(0x42000008U) &&
          emit(encode_cop0(0U, 2U, 0U)) &&
          cpu.reg(2U) == expected_random_slot,
          "TLBWR installs the mapping selected by the current Random value");
    cpu.set_reg(1U, 0x22000011U);
    check(emit(encode_cop0(4U, 1U, 10U)) &&
          emit(0x42000008U) &&
          emit(encode_cop0(0U, 2U, 0U)) &&
          cpu.reg(2U) == 5U,
          "TLBWR never replaces a slot below Wired");

    bool random_in_range = true;
    for (unsigned int i = 0; i < 80U; ++i) {
        if (!emit(0U))
            return;
        const std::uint32_t random = cpu.cp0(1U);
        if (random < 16U || random > 47U)
            random_in_range = false;
    }
    check(random_in_range,
          "Random cycles only through the interval Wired..47 and wraps at Wired");
}

void test_cp0_count_wrap_timer_and_eret() {
    pcsx360::Ps2Memory memory;
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, 0U);
    cpu.set_reg(2U, 0xFFFFFFFFU);
    (void)memory.write32(0U, encode_cop0(4U, 1U, 11U)); // Compare=0
    (void)memory.write32(4U, encode_cop0(4U, 2U, 9U));  // Count=FFFFFFFF
    (void)memory.write32(8U, 0U);                      // Next cycle wraps Count.
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.cp0(9U) == 0U && (cpu.cp0(13U) & (1U << 15U)) != 0U,
          "Count wraps from FFFFFFFF to zero and asserts the Compare interrupt");

    std::array<std::uint8_t, 0x500> bios{};
    store_le32(bios, 0x000U, encode_cop0(4U, 1U, 30U)); // MTC0 ErrorEPC
    store_le32(bios, 0x004U, 0x42000018U);              // ERET
    check(memory.load_bios(bios), "BIOS image loads for ERL return test");
    cpu.reset_for_bios_boot();
    cpu.set_reg(1U, 0x80123400U);
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.pc() == 0x80123400U &&
          (cpu.cp0(12U) & (1U << 2U)) == 0U,
          "ERET uses ErrorEPC and clears ERL after a power-on reset");

    // Test Count/Compare interrupt entry through the BEV vector and return by EPC.
    bios.fill(0U);
    store_le32(bios, 0x000U, encode_cop0(4U, 1U, 12U)); // MTC0 Status
    store_le32(bios, 0x004U, encode_cop0(4U, 2U, 11U)); // MTC0 Compare
    store_le32(bios, 0x008U, 0U);                       // NOP: Count reaches Compare
    store_le32(bios, 0x400U, 0x42000018U);              // ERET at BEV interrupt vector
    check(memory.load_bios(bios), "BIOS image loads for timer interrupt test");
    cpu.reset_for_bios_boot();
    cpu.set_reg(1U, 0x70418001U); // BEV, EIE, IE, IP7 mask; ERL clear.
    cpu.set_reg(2U, 3U);
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.cp0(9U) == 3U && (cpu.cp0(13U) & (1U << 15U)) != 0U,
          "Count/Compare asserts timer IP7 at the programmed cycle");
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::Interrupt &&
          cpu.pc() == 0xBFC00400U,
          "BEV timer interrupt enters the PS2 bootstrap interrupt vector");
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.pc() == 0xBFC0000CU &&
          (cpu.cp0(12U) & (1U << 1U)) == 0U,
          "ERET restores EPC and clears EXL after the BIOS interrupt handler");
}

void test_guest_boot_enables_tlb_before_kseg_entry() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    (void)memory.write32(0U, encode_i(0x09U, 0U, 1U, 40U));
    (void)memory.write32(4U, encode_i(0x09U, 1U, 2U, 2U));
    cpu.reset_for_guest_boot(0x80000000U);
    check(cpu.tlb_translation_enabled(),
          "guest boot enables translation before the first instruction fetch");
    const auto result = cpu.run(memory, 2U);
    check(result.status == pcsx360::EeStepStatus::Executed &&
          result.instructions == 2U && cpu.reg(2U) == 42U,
          "guest boot fetches through direct-mapped KSEG0 while TLB is enabled");
    cpu.reset(0U);
    check(!cpu.tlb_translation_enabled(),
          "flat reset remains available for isolated host tests");
}

void test_regimm_immediate_trap_boundaries() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    struct TrapCase { std::uint32_t selector; std::uint64_t value; std::uint16_t imm; bool traps; };
    constexpr TrapCase cases[] = {
        {8U, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFU, true},  // TGEI -1 >= -1
        {8U, 0xFFFFFFFFFFFFFFFEULL, 0xFFFFU, false},
        {9U, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFU, true}, // TGEIU compares against sign-extended -1
        {9U, 0xFFFFFFFFFFFFFFFEULL, 0xFFFFU, false},
        {10U, 0xFFFFFFFFFFFFFFFEULL, 0xFFFFU, true}, // TLTI -2 < -1
        {10U, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFU, false},
        {11U, 0xFFFFFFFFFFFFFFFEULL, 0xFFFFU, true}, // TLTIU: unsigned comparison
        {11U, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFU, false},
        {12U, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFU, true}, // TEQI
        {12U, 0U, 0xFFFFU, false},
        {14U, 0U, 0xFFFFU, true},                    // TNEI
        {14U, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFU, false},
    };

    for (const TrapCase& item : cases) {
        cpu.reset(0U);
        cpu.set_reg(1U, item.value);
        (void)memory.write32(0U, encode_i(0x01U, 1U, item.selector, item.imm));
        const auto status = cpu.step(memory);
        check((status == pcsx360::EeStepStatus::ExceptionRaised) == item.traps,
              "REGIMM immediate trap predicate matches signed/unsigned boundary case");
        if (item.traps)
            check(cpu.last_exception() == pcsx360::EeExceptionCode::Trap,
                  "REGIMM immediate trap reports Trap exception code");
    }

    cpu.reset(0U);
    cpu.set_reg(1U, 0xFFFFFFFFFFFFFFFFULL);
    (void)memory.write32(0U, encode_i(0x01U, 1U, 8U, 0xFFFFU)); // TGEI in delay slot
    (void)memory.write32(4U, encode_i(0x04U, 0U, 0U, 1U));      // Branch to make next PC delay slot
    // Swap order: branch first, then Trap instruction in its delay slot.
    (void)memory.write32(0U, encode_i(0x04U, 0U, 0U, 1U));
    (void)memory.write32(4U, encode_i(0x01U, 1U, 8U, 0xFFFFU));
    (void)cpu.step(memory);
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::Trap,
          "REGIMM immediate trap can be raised from a branch delay slot");
    check(cpu.cp0(pcsx360::EeCpu::kCp0Epc) == 0U &&
          (cpu.cp0(pcsx360::EeCpu::kCp0Cause) & 0x80000000U) != 0U,
          "REGIMM delay-slot trap sets EPC to branch PC and Cause.BD");
}

void test_cop0_registers_and_exceptions() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, 0x12345678U);
    (void)memory.write32(0U, encode_cop0(4U, 1U, 16U)); // MTC0 r1,Config
    (void)memory.write32(4U, encode_cop0(0U, 2U, 16U)); // MFC0 r2,Config
    (void)cpu.run(memory, 2U);
    check(cpu.reg(2U) == ((0x12345678U & ~0xFC0U) | 0x440U),
          "MTC0 Config protects the read-only cache-size fields");

    cpu.reset(0U);
    cpu.set_reg(1U, 0xFFFFFFFFU);
    (void)memory.write32(0U, encode_cop0(4U, 1U, pcsx360::EeCpu::kCp0Status));
    (void)memory.write32(4U, encode_cop0(0U, 2U, pcsx360::EeCpu::kCp0Status));
    (void)cpu.run(memory, 2U);
    check(cpu.reg(2U) == 0xFFFFFFFFF0C79C1FULL,
          "MFC0 Status uses the EE-visible mask and sign-extends the result");

    cpu.reset(0U);
    cpu.set_reg(1U, 0x7FFFFFFFULL);
    cpu.set_reg(2U, 1U);
    (void)memory.write32(0U, encode_r(1U, 2U, 3U, 0x20U)); // ADD
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised,
          "signed ADD overflow enters exception handling");
    check(cpu.last_exception() == pcsx360::EeExceptionCode::Overflow,
          "overflow exception has the correct cause");
    check(cpu.cp0(pcsx360::EeCpu::kCp0Epc) == 0U, "overflow EPC points at faulting instruction");
}

void test_delay_slot_exception_and_interrupts() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    (void)memory.write32(0U, encode_i(0x04U, 0U, 0U, 1U)); // beq r0,r0,+1
    (void)memory.write32(4U, 0x0000000DU);                 // BREAK in delay slot
    (void)cpu.step(memory);
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised,
          "exception raised inside a branch delay slot");
    check(cpu.cp0(pcsx360::EeCpu::kCp0Epc) == 0U, "delay-slot exception EPC points to branch");
    check((cpu.cp0(pcsx360::EeCpu::kCp0Cause) & 0x80000000U) != 0U,
          "delay-slot exception sets Cause.BD");

    cpu.reset(0U);
    cpu.set_reg(1U, 0x00010101U | (1ULL << 28U) | (1ULL << 29U) | (1ULL << 30U));
    (void)memory.write32(0U, encode_cop0(4U, 1U, pcsx360::EeCpu::kCp0Status));
    (void)cpu.step(memory);
    cpu.set_interrupt_line(0U, true);
    check(cpu.interrupt_pending(), "enabled pending interrupt is visible");
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised,
          "pending interrupt is taken before the next instruction");
    check(cpu.last_exception() == pcsx360::EeExceptionCode::Interrupt,
          "interrupt enters the interrupt exception vector");
}

void test_cop1_accumulator_rounding_and_exceptions() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, std::bit_cast<std::uint32_t>(2.5F));
    cpu.set_reg(2U, std::bit_cast<std::uint32_t>(1.5F));
    (void)memory.write32(0U, encode_cop1_move(4U, 1U, 1U)); // MTC1 f1=2.5
    (void)memory.write32(4U, encode_cop1_move(4U, 2U, 2U)); // MTC1 f2=1.5
    (void)memory.write32(8U, encode_cop1_operation(0U, 1U, 2U, 0x18U)); // ADDA.S
    (void)memory.write32(12U, encode_cop1_operation(3U, 1U, 2U, 0x1CU)); // MADD.S
    (void)memory.write32(16U, encode_cop1_operation(4U, 1U, 2U, 0x1DU)); // MSUB.S
    const auto accumulated = cpu.run(memory, 5U);
    check(accumulated.instructions == 5U && accumulated.status == pcsx360::EeStepStatus::Executed,
          "COP1 accumulator and multiply-add sequence executes");
    check(std::bit_cast<float>(cpu.fpr(3U)) == 7.75F,
          "MADD.S adds the rounded product to the ADDA.S accumulator");
    check(std::bit_cast<float>(cpu.fpr(4U)) == 0.25F,
          "MSUB.S subtracts the product from the unchanged accumulator");

    // CVT.W.S uses FCR31 RM: nearest-even, toward-zero, +infinity, -infinity.
    for (std::uint32_t mode = 0; mode < 4U; ++mode) {
        cpu.reset(0U);
        cpu.set_reg(1U, mode);
        cpu.set_reg(2U, std::bit_cast<std::uint32_t>(2.5F));
        (void)memory.write32(0U, encode_cop1_move(6U, 1U, 31U)); // CTC1 fcr31
        (void)memory.write32(4U, encode_cop1_move(4U, 2U, 1U));  // MTC1 f1
        (void)memory.write32(8U, encode_cop1_convert(2U, 1U, 0x24U)); // CVT.W.S f2,f1
        const auto converted = cpu.run(memory, 3U);
        const std::uint32_t expected = mode == 2U ? 3U : 2U;
        check(converted.status == pcsx360::EeStepStatus::Executed &&
              cpu.fpr(2U) == expected,
              "CVT.W.S follows all four FCR31 rounding modes");
    }

    cpu.reset(0U);
    cpu.set_reg(1U, std::bit_cast<std::uint32_t>(1.0F));
    cpu.set_reg(2U, 1U << 10U); // Enable divide-by-zero exception.
    (void)memory.write32(0U, encode_cop1_move(4U, 1U, 1U)); // MTC1 f1=1
    (void)memory.write32(4U, encode_cop1_move(4U, 0U, 2U)); // MTC1 f2=0
    (void)memory.write32(8U, encode_cop1_move(6U, 2U, 31U)); // CTC1 enable DZ
    (void)memory.write32(12U, encode_cop1_operation(3U, 1U, 2U, 0x03U)); // DIV.S
    (void)cpu.run(memory, 3U);
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::FloatingPoint,
          "enabled COP1 divide-by-zero raises Floating Point exception");
    check((cpu.fcr31() & (1U << 15U)) != 0U &&
          (cpu.fcr31() & (1U << 5U)) != 0U,
          "FCR31 records divide-by-zero cause and sticky flag");

    cpu.reset(0U);
    cpu.set_reg(1U, 16777217U);
    (void)memory.write32(0U, encode_cop1_move(4U, 1U, 1U)); // MTC1 integer bits to f1
    (void)memory.write32(4U, (0x11U << 26U) | (20U << 21U) |
                         (1U << 11U) | (3U << 6U) | 0x20U); // CVT.S.W f3,f1
    (void)cpu.run(memory, 2U);
    check(std::bit_cast<float>(cpu.fpr(3U)) == 16777216.0F &&
          (cpu.fcr31() & (1U << 12U)) != 0U &&
          (cpu.fcr31() & (1U << 2U)) != 0U,
          "CVT.S.W rounds unrepresentable integer and records sticky inexact state");

    cpu.reset(0U);
    cpu.set_reg(1U, 16777217U);
    cpu.set_reg(2U, 1U << 7U); // Enable inexact exception.
    (void)memory.write32(0U, encode_cop1_move(4U, 1U, 1U));
    (void)memory.write32(4U, encode_cop1_move(6U, 2U, 31U));
    (void)memory.write32(8U, (0x11U << 26U) | (20U << 21U) |
                         (1U << 11U) | (3U << 6U) | 0x20U);
    (void)cpu.run(memory, 2U);
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::FloatingPoint &&
          (cpu.fcr31() & (1U << 12U)) != 0U,
          "enabled CVT.S.W inexact condition raises Floating Point exception");

}

void test_cop0_count_compare_timer_interrupt() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, 0x10018001U); // CU0, IE, EIE and interrupt mask IP7.
    cpu.set_reg(2U, 3U);
    (void)memory.write32(0U, encode_cop0(4U, 1U, pcsx360::EeCpu::kCp0Status));
    (void)memory.write32(4U, encode_cop0(4U, 2U, 11U)); // MTC0 Compare
    (void)memory.write32(8U, 0U);
    (void)memory.write32(12U, 0U);

    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed,
          "CP0 Status enables the timer interrupt mask");
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          cpu.cp0(11U) == 3U && (cpu.cp0(pcsx360::EeCpu::kCp0Cause) & (1U << 15U)) == 0U,
          "writing Compare arms the timer and clears pending IP7");
    check(cpu.step(memory) == pcsx360::EeStepStatus::Executed &&
          (cpu.cp0(pcsx360::EeCpu::kCp0Cause) & (1U << 15U)) != 0U,
          "Count reaching Compare raises the timer pending bit");
    check(cpu.interrupt_pending(), "CP0 timer pending bit is eligible under Status mask");
    check(cpu.step(memory) == pcsx360::EeStepStatus::ExceptionRaised &&
          cpu.last_exception() == pcsx360::EeExceptionCode::Interrupt,
          "CP0 Count/Compare timer interrupt enters the EE exception path");
}

void test_cop1_single_precision() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, std::bit_cast<std::uint32_t>(1.5F));
    cpu.set_reg(2U, std::bit_cast<std::uint32_t>(2.25F));
    (void)memory.write32(0U, encode_cop1_move(4U, 1U, 1U)); // MTC1 r1,f1
    (void)memory.write32(4U, encode_cop1_move(4U, 2U, 2U)); // MTC1 r2,f2
    (void)memory.write32(8U, encode_add_s(3U, 1U, 2U));     // ADD.S f3,f1,f2
    const auto result = cpu.run(memory, 3U);
    check(result.instructions == 3U, "COP1 arithmetic executes");
    const float sum = std::bit_cast<float>(cpu.fpr(3U));
    check(sum == 3.75F, "COP1 ADD.S computes IEEE single-precision sum");

    cpu.reset(0U);
    cpu.set_reg(1U, 0x01000001U);
    (void)memory.write32(0U, encode_cop1_move(6U, 1U, 31U)); // CTC1 FCR31
    (void)memory.write32(4U, encode_cop1_move(2U, 2U, 0U));  // CFC1 revision
    (void)memory.write32(8U, encode_cop1_move(2U, 3U, 16U)); // CFC1 FCR31 view
    const auto control = cpu.run(memory, 3U);
    check(control.status == pcsx360::EeStepStatus::Executed && cpu.reg(2U) == 0x2E30U,
          "CFC1 returns the PCSX2 EE FPU revision for control register zero");
    check(cpu.reg(3U) == ((0x01000001U & 0x0083C078U) | 0x01000001U),
          "CFC1 returns the masked FCR31 view for control registers 16 and above");
}

} // namespace

int main() {
    test_memory_endianness_and_aliases();
    test_128bit_gprs_and_scalar_write_preservation();
    test_integer_execution_and_delay_slot();
    test_load_store();
    test_hi_lo_multiply_divide_and_banks();
    test_mmi_packed_word_operations();
    test_mmi_halfword_accumulator_lane_order();
    test_mmi_div1_does_not_write_rd();
    test_pdiv_instructions_preserve_rd();
    test_jalr_uses_encoded_rd_field();
    test_mmi_table_coverage_against_pcsx2_layout();
    test_mmi_semantics_and_lane_order();
    test_missing_r5900_integer_instructions();
    test_unaligned_r5900_memory_instructions();
    test_branch_likely_annuls_delay_slot();
    test_ee_tlb_translation_and_fault_classes();
    test_bios_reset_stub_runs_through_branch_and_jump();
    test_guest_runner_continues_through_bios_exception_vector();
    test_vu_macro_and_micro_execution();
    test_vu_conversion_flags_and_full_micro_memory();
    test_vu_status_clip_rng_and_vif_registers();
    test_gif_path1_decode_modes_and_vu1_wrapping();
    test_vu_efu_pipelines_xgkick_and_control_flags();
    test_gs_texture_upload_and_sampling();
    test_gs_local_memory_swizzle_reference_points();
    test_gs_clut8_sampling_and_bilinear_filter();
    test_gs_depth_test_alpha_test_and_blending();
    test_vif1_direct_and_dmac_vif1_path2();
    test_dmac_gif_chain_path3();
    test_vif1_unpack_v4_32_to_vu1_data_memory();
    test_vif1_unpack_scalar_vector_formats_mask_and_modes();
    test_vif1_stcycl_skips_unwritten_destination_vectors();
    test_gs_renders_triangle_from_vu1_xgkick();
    test_gif_path_arbitration_priority_and_non_preemption();
    test_vu_xgkick_cycle_budget_and_end_interlock();
    test_vu1_xgkick_uses_shared_ee_vpu_status();
    test_vu_vf_interlocks_and_dual_issue_bypass();
    test_vu_micro_lowerop_integer_decode();
    test_vu_micro_transfer_and_indexed_data_ops();
    test_vu_micro_halfword_memory_and_decrement_addressing();
    test_vu_branch_inside_branch_delay_slot();
    test_vu_micro_branch_delay_and_immediate_issue();
    test_ee_bc2_condition_uses_vpu_status_bit();
    test_ee_cop2_register_transfers_macro_and_lqc2_sqc2();
    test_sparse_mmio_aliases_and_early_gs_csr_stub();
    test_bios_mmio_polling_path();
    test_bios_rom_mapping_and_boot();
    test_tlb_all_48_entries_and_register_commands();
    test_tlb_asid_switching_and_page_mask_sizes();
    test_tlb_random_wired_and_tlbwr();
    test_cp0_count_wrap_timer_and_eret();
    test_guest_boot_enables_tlb_before_kseg_entry();
    test_regimm_immediate_trap_boundaries();
    test_cop0_registers_and_exceptions();
    test_delay_slot_exception_and_interrupts();
    test_cop0_count_compare_timer_interrupt();
    test_cop1_single_precision();
    test_cop1_accumulator_rounding_and_exceptions();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }
    std::cout << "PCSX360 EE core tests passed\n";
    return 0;
}
