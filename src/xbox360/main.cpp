#include "pcsx360/ee_cpu.hpp"

#include "xsdk/log.h"

#include <cstdint>

namespace {

const char* step_status_name(pcsx360::EeStepStatus status) {
    switch (status) {
    case pcsx360::EeStepStatus::Executed: return "budget reached";
    case pcsx360::EeStepStatus::Halted: return "halted";
    case pcsx360::EeStepStatus::ExceptionRaised: return "stopped at repeated exception vector";
    case pcsx360::EeStepStatus::UnsupportedInstruction: return "unsupported instruction";
    case pcsx360::EeStepStatus::MemoryFault: return "memory fault";
    }
    return "unknown";
}

} // namespace

int main() {
    xsdk_log_write("================================");
    xsdk_log_write("PCSX360 Xbox 360 BIOS bootstrap");
    xsdk_log_write("Version: 0.2.0-dev");
    xsdk_log_write("Output: native Xbox 360 XEX");
    xsdk_log_write("EE core: R5900 interpreter");
    xsdk_log_write("VU: VU0 macro + VU0/VU1 micro bring-up");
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

    // Execute a bounded BIOS slice. Exceptions redirect to their BIOS vectors and are
    // serviced by the same interpreter; a repeated fault at one vector is reported as a
    // lock-up instead of spinning forever when an unimplemented device is accessed.
    constexpr std::size_t kBiosInstructionBudget = 2U * 1000U * 1000U;
    const pcsx360::EeRunResult result = cpu.run_guest(memory, kBiosInstructionBudget);
    xsdk_log_write("BIOS execution: %s", step_status_name(result.status));
    xsdk_log_write("EE instructions: %u", static_cast<unsigned int>(result.instructions));
    xsdk_log_write("EE exceptions: %u", static_cast<unsigned int>(result.exceptions));
    xsdk_log_write("EE PC: 0x%08X", static_cast<unsigned int>(cpu.pc()));
    xsdk_log_write("Last instruction: 0x%08X @ 0x%08X",
                   static_cast<unsigned int>(cpu.last_instruction()),
                   static_cast<unsigned int>(cpu.last_instruction_pc()));
    xsdk_log_write("CP0 Cause: 0x%08X EPC: 0x%08X BadVAddr: 0x%08X",
                   static_cast<unsigned int>(cpu.cp0(pcsx360::EeCpu::kCp0Cause)),
                   static_cast<unsigned int>(cpu.cp0(pcsx360::EeCpu::kCp0Epc)),
                   static_cast<unsigned int>(cpu.cp0(pcsx360::EeCpu::kCp0BadVAddr)));
    xsdk_log_write("MMIO reads: %u writes: %u registers: %u last: 0x%08X",
                   static_cast<unsigned int>(memory.mmio_read_count()),
                   static_cast<unsigned int>(memory.mmio_write_count()),
                   static_cast<unsigned int>(memory.mmio_registers_used()),
                   static_cast<unsigned int>(memory.last_mmio_address()));
    xsdk_log_write("MMIO unmapped reads: %u last: 0x%08X capacity faults: %u last: 0x%08X",
                   static_cast<unsigned int>(memory.mmio_unmapped_read_count()),
                   static_cast<unsigned int>(memory.last_unmapped_mmio_address()),
                   static_cast<unsigned int>(memory.mmio_capacity_fault_count()),
                   static_cast<unsigned int>(memory.last_mmio_capacity_fault_address()));
    xsdk_log_write("VIF1/DMAC/GIF paths and software GS texture bring-up initialized");
    xsdk_log_write("GS Xenos display backend, CDVD, SPU2 and IOP are not implemented yet");

    return result.instructions != 0U ? 0 : 1;
}
