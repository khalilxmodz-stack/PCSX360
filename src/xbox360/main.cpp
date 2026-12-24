#include "pcsx360/ee_cpu.hpp"

#include "xsdk/log.h"

#include <cstdint>

int main() {
    xsdk_log_write("================================");
    xsdk_log_write("PCSX360 Xbox 360 BIOS bootstrap");
    xsdk_log_write("Version: 0.2.0-dev");
    xsdk_log_write("Output: native Xbox 360 XEX");
    xsdk_log_write("EE core: R5900 interpreter");
    xsdk_log_write("BIOS physical ROM: 0x1FC00000");
    xsdk_log_write("BIOS reset vector: 0xBFC00000");

    // The OpenPak SDK guarantees game:\ as the folder from which the title was launched.
    const char* bios_path = "game:\\bios.bin";
    pcsx360::Ps2Memory memory;
    if (!memory.load_bios_file(bios_path)) {
        xsdk_log_write("BIOS load: FAILED");
        xsdk_log_write("Place bios.bin beside pcsx360.xex in the launch folder.");
        return 2;
    }

    xsdk_log_write("BIOS load: PASS");
    xsdk_log_write("BIOS path: %s", bios_path);
    xsdk_log_write("BIOS bytes: %u", static_cast<unsigned int>(memory.bios_size()));

    pcsx360::EeCpu cpu;
    cpu.reset_for_bios_boot();
    xsdk_log_write("EE PC: 0x%08X", static_cast<unsigned int>(cpu.pc()));
    xsdk_log_write("EE CP0 Status: 0x%08X",
                   static_cast<unsigned int>(cpu.cp0(pcsx360::EeCpu::kCp0Status)));
    xsdk_log_write("EE TLB translation: %s", cpu.tlb_translation_enabled() ? "ON" : "OFF");

    // The current interpreter is a bring-up core: execute one real BIOS instruction
    // to verify ROM mapping and the reset-vector fetch without claiming full boot.
    const pcsx360::EeRunResult result = cpu.run(memory, 1U);
    const bool fetched = result.status == pcsx360::EeStepStatus::Executed &&
                         result.instructions == 1U;
    xsdk_log_write("BIOS first instruction fetch: %s", fetched ? "PASS" : "FAIL");
    xsdk_log_write("EE PC after first instruction: 0x%08X",
                   static_cast<unsigned int>(cpu.pc()));
    xsdk_log_write("Exception count: %u", static_cast<unsigned int>(cpu.exception_count()));
    xsdk_log_write("Next milestone: continue BIOS execution and complete EE device/timing support");

    return fetched ? 0 : 1;
}
