#pragma once

#include "pcsx360/dmac.hpp"
#include "pcsx360/gs.hpp"
#include "pcsx360/vif.hpp"
#include "pcsx360/memory.hpp"
#include "pcsx360/vu.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace pcsx360 {

// The EE has 128-bit general registers. The two 64-bit halves are kept explicit
// so the interpreter also builds on the Xbox 360's 32-bit PowerPC ABI.
struct U128 {
    std::uint64_t lo{};
    std::uint64_t hi{};

    friend constexpr bool operator==(const U128&, const U128&) = default;
};

enum class EeStepStatus : std::uint8_t {
    Executed,
    Halted,
    ExceptionRaised,
    UnsupportedInstruction,
    MemoryFault,
};

enum class EeExceptionCode : std::uint8_t {
    Interrupt = 0,
    TlbModification = 1,
    TlbLoad = 2,
    TlbStore = 3,
    AddressLoad = 4,
    AddressStore = 5,
    Syscall = 8,
    Breakpoint = 9,
    ReservedInstruction = 10,
    CoprocessorUnusable = 11,
    Overflow = 12,
    Trap = 13,
    FloatingPoint = 15,
};

struct EeRunResult {
    EeStepStatus status{EeStepStatus::Executed};
    std::size_t instructions{};
    std::size_t exceptions{};
};

class EeCpu final {
public:
    EeCpu() noexcept;
    static constexpr std::uint32_t kCp0Status = 12;
    static constexpr std::uint32_t kCp0Cause = 13;
    static constexpr std::uint32_t kCp0Epc = 14;
    static constexpr std::uint32_t kCp0BadVAddr = 8;

    void reset(std::uint32_t entry_point = 0) noexcept;
    // Starts guest execution with virtual translation active; KSEG0/KSEG1 remain direct-mapped.
    void reset_for_guest_boot(std::uint32_t entry_point) noexcept;
    // PS2 EE power-on state and reset vector used when executing a real BIOS ROM.
    void reset_for_bios_boot() noexcept;
    [[nodiscard]] EeStepStatus step(Ps2Memory& memory) noexcept;
    [[nodiscard]] EeRunResult run(Ps2Memory& memory, std::size_t instruction_budget) noexcept;
    // Continue through BIOS exception vectors, stopping on a repeated fault at the same vector.
    [[nodiscard]] EeRunResult run_guest(Ps2Memory& memory, std::size_t instruction_budget) noexcept;

    // Compatibility accessor returns the low 64 bits. reg128() exposes all lanes.
    [[nodiscard]] std::uint64_t reg(std::size_t index) const noexcept;
    [[nodiscard]] U128 reg128(std::size_t index) const noexcept;
    void set_reg(std::size_t index, std::uint64_t value) noexcept;
    void set_reg128(std::size_t index, U128 value) noexcept;

    [[nodiscard]] U128 hi128() const noexcept;
    [[nodiscard]] U128 lo128() const noexcept;
    [[nodiscard]] std::uint64_t hi() const noexcept;
    [[nodiscard]] std::uint64_t lo() const noexcept;

    [[nodiscard]] std::uint32_t cp0(std::size_t index) const noexcept;
    void set_interrupt_line(unsigned int line, bool asserted) noexcept;
    [[nodiscard]] bool interrupt_pending() const noexcept;
    // Flat-memory mode keeps unit tests and the bootstrap harness simple.
    // Enable this for guest execution to enforce EE TLB mappings for kuseg/sseg/kseg2.
    void set_tlb_translation_enabled(bool enabled) noexcept;
    [[nodiscard]] bool tlb_translation_enabled() const noexcept;

    [[nodiscard]] std::uint32_t fpr(std::size_t index) const noexcept;
    [[nodiscard]] std::uint32_t fcr31() const noexcept;
    [[nodiscard]] EeExceptionCode last_exception() const noexcept;
    [[nodiscard]] std::uint64_t exception_count() const noexcept;

    [[nodiscard]] std::uint32_t pc() const noexcept;
    [[nodiscard]] std::uint64_t cycles() const noexcept;
    [[nodiscard]] bool halted() const noexcept;
    [[nodiscard]] std::uint32_t last_instruction() const noexcept;
    [[nodiscard]] std::uint32_t last_instruction_pc() const noexcept;
    void service_graphics(std::size_t gif_qword_budget = 32U) noexcept;
    [[nodiscard]] std::size_t service_dma(Ps2Memory& memory,
                                          std::size_t qword_budget = 32U) noexcept;
    [[nodiscard]] Dmac& dmac() noexcept { return dmac_; }
    [[nodiscard]] Vif1& vif1() noexcept { return vif1_; }
    [[nodiscard]] GraphicsSynthesizer& gs() noexcept;
    [[nodiscard]] const GraphicsSynthesizer& gs() const noexcept;

    [[nodiscard]] VectorUnit& vu0() noexcept;
    [[nodiscard]] const VectorUnit& vu0() const noexcept;
    [[nodiscard]] VectorUnit& vu1() noexcept;
    [[nodiscard]] const VectorUnit& vu1() const noexcept;

private:
    struct TlbEntry {
        std::uint32_t page_mask{};
        std::uint32_t entry_hi{};
        std::uint32_t entry_lo0{};
        std::uint32_t entry_lo1{};
    };

    void write_reg64(std::uint32_t index, std::uint64_t value) noexcept;
    void write_reg32_sign_extended(std::uint32_t index, std::uint32_t value) noexcept;
    void write_reg128(std::uint32_t index, U128 value) noexcept;
    void raise_exception(EeExceptionCode code, std::uint32_t instruction_pc,
                         bool in_delay_slot, std::uint32_t bad_address = 0,
                         bool tlb_refill = false) noexcept;
    void raise_translation_exception(EeExceptionCode code, std::uint32_t virtual_address,
                                     std::uint32_t instruction_pc, bool in_delay_slot,
                                     bool refill) noexcept;
    [[nodiscard]] bool translate_address(std::uint32_t virtual_address, bool write,
                                         std::uint32_t& physical_address,
                                         EeExceptionCode& failure, bool& refill) const noexcept;
    void schedule_branch(std::uint32_t target) noexcept;
    void annul_delay_slot() noexcept;
    [[nodiscard]] bool coprocessor_usable(unsigned int coprocessor) const noexcept;
    [[nodiscard]] bool add_overflow64(std::uint64_t lhs, std::uint64_t rhs,
                                      std::uint64_t result) const noexcept;
    [[nodiscard]] bool sub_overflow64(std::uint64_t lhs, std::uint64_t rhs,
                                      std::uint64_t result) const noexcept;
    [[nodiscard]] EeStepStatus execute_mmi(std::uint32_t instruction) noexcept;
    [[nodiscard]] EeStepStatus execute_cop0(std::uint32_t instruction, std::uint32_t instruction_pc, bool in_delay_slot) noexcept;
    [[nodiscard]] EeStepStatus execute_cop1(std::uint32_t instruction, std::uint32_t instruction_pc, bool in_delay_slot) noexcept;
    [[nodiscard]] EeStepStatus execute_cop2(std::uint32_t instruction, std::uint32_t instruction_pc, bool in_delay_slot) noexcept;
    [[nodiscard]] EeStepStatus execute_memory(Ps2Memory& memory, std::uint32_t instruction,
                                               std::uint32_t instruction_pc,
                                               bool in_delay_slot) noexcept;
    void update_tlb_probe() noexcept;

    std::array<U128, 32> gpr_{};
    U128 hi_{};
    U128 lo_{};
    std::array<std::uint32_t, 32> cp0_{};
    std::array<TlbEntry, 48> tlb_{};
    std::array<std::uint32_t, 32> fpr_{};
    VectorUnit vu0_{false};
    VectorUnit vu1_{true};
    GraphicsSynthesizer gs_{};
    Vif1 vif1_{};
    Dmac dmac_{};
    std::uint32_t last_instruction_{};
    std::uint32_t last_instruction_pc_{};
    std::uint32_t fcr31_{0x01000001U};
    float fpu_accumulator_{};
    std::uint32_t sa_{};

    std::uint32_t pc_{};
    std::uint32_t next_pc_{4};
    std::uint64_t cycles_{};
    std::uint64_t exception_count_{};
    EeExceptionCode last_exception_{EeExceptionCode::ReservedInstruction};
    bool branch_delay_pending_{};
    bool halted_{};
    bool tlb_translation_enabled_{};
};

} // namespace pcsx360
