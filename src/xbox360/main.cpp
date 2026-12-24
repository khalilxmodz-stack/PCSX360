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
    xsdk_log_write("Version: 0.1.0-dev");
    xsdk_log_write("Output: native Xbox 360 XEX");
    xsdk_log_write("EE interpreter: scalar bring-up subset");

    pcsx360::Ps2Memory memory;
    pcsx360::EeCpu cpu;
    cpu.reset(0);

    // Bring-up program: r1 = 40; r2 = r1 + 2; BREAK.
    (void)memory.write32(0x00U, encode_i(0x09U, 0U, 1U, 40U));
    (void)memory.write32(0x04U, encode_i(0x09U, 1U, 2U, 2U));
    (void)memory.write32(0x08U, 0x0000000DU);

    const pcsx360::EeRunResult result = cpu.run(memory, 16U);
    const bool passed = result.status == pcsx360::EeStepStatus::Halted &&
                        cpu.reg(1U) == 40U && cpu.reg(2U) == 42U;

    xsdk_log_write("EE smoke test: %s", passed ? "PASS" : "FAIL");
    xsdk_log_write("EE instructions: %u", static_cast<unsigned int>(result.instructions));
    xsdk_log_write("EE r2: %u", static_cast<unsigned int>(cpu.reg(2U)));
    xsdk_log_write("Next milestone: import and adapt PCSX2 EE/VU components");

    return passed ? 0 : 1;
}
