#include "pcsx360/ee_cpu.hpp"

#include "xsdk/log.h"

#include <cstdint>

namespace {

constexpr std::uint32_t encode_i(std::uint32_t opcode, std::uint32_t rs,
                                 std::uint32_t rt, std::uint16_t immediate) {
    return (opcode << 26U) | (rs << 21U) | (rt << 16U) | immediate;
}

} // namespace

int main() {
    xsdk_log_write("================================");
    xsdk_log_write("PCSX360 Xbox 360 bootstrap");
    xsdk_log_write("Version: 0.2.0-dev");
    xsdk_log_write("Output: native Xbox 360 XEX");
    xsdk_log_write("EE GPR: 128-bit register file");
    xsdk_log_write("EE core: R5900 interpreter bring-up");
    xsdk_log_write("EE guest TLB translation: enabled");

    pcsx360::Ps2Memory memory;
    pcsx360::EeCpu cpu;
    // Guest mode enables TLB translation before the first fetch. KSEG0 remains direct-mapped.
    cpu.reset_for_guest_boot(0x80000000U);

    // Tiny EE program: r1 = 40; r2 = r1 + 2.
    (void)memory.write32(0x00U, encode_i(0x09U, 0U, 1U, 40U));
    (void)memory.write32(0x04U, encode_i(0x09U, 1U, 2U, 2U));

    const pcsx360::EeRunResult result = cpu.run(memory, 2U);
    const bool passed = result.status == pcsx360::EeStepStatus::Executed &&
                        result.instructions == 2U &&
                        cpu.reg(1U) == 40U && cpu.reg(2U) == 42U;

    xsdk_log_write("EE scalar smoke test: %s", passed ? "PASS" : "FAIL");
    xsdk_log_write("EE instructions: %u", static_cast<unsigned int>(result.instructions));
    xsdk_log_write("EE r2: %u", static_cast<unsigned int>(cpu.reg(2U)));
    xsdk_log_write("128-bit GPR high lane: 0x%08X%08X",
                   static_cast<unsigned int>(cpu.reg128(2U).hi >> 32U),
                   static_cast<unsigned int>(cpu.reg128(2U).hi));
    xsdk_log_write("Exception count: %u", static_cast<unsigned int>(cpu.exception_count()));
    xsdk_log_write("EE guest TLB enabled: %s", cpu.tlb_translation_enabled() ? "YES" : "NO");
    xsdk_log_write("Next milestone: BIOS ROM mapping, COP0/COP1 differential coverage and VU bring-up");

    return passed ? 0 : 1;
}
