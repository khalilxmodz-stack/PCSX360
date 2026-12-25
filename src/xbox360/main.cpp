#include "pcsx360/ee_cpu.hpp"

#include "xsdk/gpu.h"
#include "xsdk/log.h"
#include "xsdk/present.h"

#include <algorithm>
#include <cstdint>
#include <vector>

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

// The portable GS keeps pixels as 0xAABBGGRR. The Xenos present surface uses
// 0xRRGGBBAA words; the SDK owns the linear surface, display scaling and vblank swap.
std::uint32_t gs_to_xenos_rgba(std::uint32_t color) noexcept {
    return ((color & 0x000000FFU) << 24U) |
           ((color & 0x0000FF00U) << 8U) |
           ((color & 0x00FF0000U) >> 8U) |
           ((color & 0xFF000000U) >> 24U);
}

bool present_gs_framebuffer(const std::vector<std::uint32_t>& source) {
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    const NTSTATUS gpu_status = xsdk_gpu_open();
    if (!NT_SUCCESS(gpu_status)) {
        xsdk_log_write("Xenos GPU open: FAILED (0x%08X)",
                       static_cast<unsigned int>(gpu_status));
        return false;
    }

    const NTSTATUS display_status = xsdk_present_open(
        XSDK_DISPLAY_720P, 2U, 1U, &width, &height);
    if (!NT_SUCCESS(display_status)) {
        xsdk_log_write("Xenos display open: FAILED (0x%08X)",
                       static_cast<unsigned int>(display_status));
        (void)xsdk_gpu_close();
        return false;
    }

    constexpr std::uint32_t source_width =
        pcsx360::GraphicsSynthesizer::kFramebufferWidth;
    constexpr std::uint32_t source_height =
        pcsx360::GraphicsSynthesizer::kFramebufferHeight;
    const std::size_t required = static_cast<std::size_t>(source_width) * source_height;
    if (width == 0U || height == 0U || source.size() < required) {
        xsdk_log_write("Xenos display mode or GS framebuffer dimensions are invalid");
        xsdk_present_close();
        (void)xsdk_gpu_close();
        return false;
    }

    std::uint32_t address = 0U;
    const NTSTATUS begin_status = xsdk_present_begin(&address, 1000U);
    if (!NT_SUCCESS(begin_status)) {
        xsdk_log_write("Xenos front buffer unavailable (0x%08X)",
                       static_cast<unsigned int>(begin_status));
        xsdk_present_close();
        (void)xsdk_gpu_close();
        return false;
    }

    volatile std::uint32_t* const output = xsdk_present_pixels(address);
    if (output == nullptr) {
        xsdk_log_write("Xenos present buffer mapping returned null");
        xsdk_present_close();
        (void)xsdk_gpu_close();
        return false;
    }

    for (std::uint32_t y = 0U; y < height; ++y) {
        const std::uint32_t source_y = (y * source_height) / height;
        for (std::uint32_t x = 0U; x < width; ++x) {
            const std::uint32_t source_x = (x * source_width) / width;
            const std::size_t source_index =
                static_cast<std::size_t>(source_y) * source_width + source_x;
            output[static_cast<std::size_t>(y) * width + x] =
                gs_to_xenos_rgba(source[source_index]);
        }
    }
    __asm__ volatile("sync" ::: "memory");
    xsdk_present_end();
    xsdk_log_write("Xenos present queued: %ux%u (CPU GS framebuffer, SDK linear front buffer)",
                   static_cast<unsigned int>(width), static_cast<unsigned int>(height));

    xsdk_present_close();
    const NTSTATUS close_status = xsdk_gpu_close();
    if (!NT_SUCCESS(close_status))
        xsdk_log_write("Xenos GPU close returned 0x%08X",
                       static_cast<unsigned int>(close_status));
    return true;
}

} // namespace

int main() {
    xsdk_log_write("================================");
    xsdk_log_write("PCSX360 Xbox 360 BIOS bootstrap");
    xsdk_log_write("Version: 0.3.0-dev");
    xsdk_log_write("Output: native Xbox 360 XEX");
    xsdk_log_write("EE core: R5900 interpreter");
    xsdk_log_write("VU: VU0 macro + VU0/VU1 micro bring-up");
    xsdk_log_write("BIOS physical ROM: 0x1FC00000");
    xsdk_log_write("BIOS reset vector: 0xBFC00000");

    // The OpenPak SDK guarantees game:\\ as the folder from which the title was launched.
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

    // Execute a bounded BIOS slice, then present the most recent software GS framebuffer.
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
    xsdk_log_write("GS local-memory, CLUT, bilinear, alpha/depth and blend paths initialized");
    (void)present_gs_framebuffer(cpu.gs().framebuffer());
    xsdk_log_write("Xenos receives the software GS framebuffer through the SDK present path");
    xsdk_log_write("CDVD, SPU2 and IOP remain incomplete");

    return result.instructions != 0U ? 0 : 1;
}
