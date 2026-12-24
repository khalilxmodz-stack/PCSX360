#include "pcsx360/ee_cpu.hpp"
#include "pcsx360/memory.hpp"

#include <bit>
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
    cpu.set_reg128(1U, {static_cast<std::uint64_t>(static_cast<std::uint32_t>(-9)) |
                        (static_cast<std::uint64_t>(4U) << 32U), 0U});
    cpu.set_reg128(2U, {static_cast<std::uint64_t>(static_cast<std::uint32_t>(-3)) |
                        (static_cast<std::uint64_t>(7U) << 32U), 0U});
    (void)memory.write32(0U, encode_mmi(1U, 2U, 3U, 2U, 0x08U)); // PCGTW
    (void)cpu.step(memory);
    check(static_cast<std::uint32_t>(cpu.reg128(3U).lo) == 0xFFFFFFFFU,
          "PCGTW emits an all-ones mask for true lane 0");
    check(static_cast<std::uint32_t>(cpu.reg128(3U).lo >> 32U) == 0xFFFFFFFFU,
          "PCGTW emits an all-ones mask for true lane 1");
}

void test_cop0_registers_and_exceptions() {
    pcsx360::Ps2Memory memory(4096U);
    pcsx360::EeCpu cpu;
    cpu.reset(0U);
    cpu.set_reg(1U, 0x12345678U);
    (void)memory.write32(0U, encode_cop0(4U, 1U, 16U)); // MTC0 r1,Config
    (void)memory.write32(4U, encode_cop0(0U, 2U, 16U)); // MFC0 r2,Config
    (void)cpu.run(memory, 2U);
    check(cpu.reg(2U) == 0x12345678U, "MTC0/MFC0 transfer CP0 state");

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
}

} // namespace

int main() {
    test_memory_endianness_and_aliases();
    test_128bit_gprs_and_scalar_write_preservation();
    test_integer_execution_and_delay_slot();
    test_load_store();
    test_hi_lo_multiply_divide_and_banks();
    test_mmi_packed_word_operations();
    test_cop0_registers_and_exceptions();
    test_delay_slot_exception_and_interrupts();
    test_cop1_single_precision();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }
    std::cout << "PCSX360 EE core tests passed\n";
    return 0;
}
