#pragma once

#include "pcsx360/memory.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace pcsx360 {

enum class EeStepStatus : std::uint8_t {
    Executed,
    Halted,
    UnsupportedInstruction,
    MemoryFault,
};

struct EeRunResult {
    EeStepStatus status{EeStepStatus::Executed};
    std::size_t instructions{};
};

class EeCpu final {
public:
    void reset(std::uint32_t entry_point = 0) noexcept;
    [[nodiscard]] EeStepStatus step(Ps2Memory& memory) noexcept;
    [[nodiscard]] EeRunResult run(Ps2Memory& memory, std::size_t instruction_budget) noexcept;

    [[nodiscard]] std::uint64_t reg(std::size_t index) const noexcept;
    void set_reg(std::size_t index, std::uint64_t value) noexcept;

    [[nodiscard]] std::uint32_t pc() const noexcept;
    [[nodiscard]] std::uint64_t cycles() const noexcept;
    [[nodiscard]] bool halted() const noexcept;

private:
    [[nodiscard]] static std::int64_t sign_extend16(std::uint32_t value) noexcept;
    void write_reg(std::uint32_t index, std::uint64_t value) noexcept;

    std::array<std::uint64_t, 32> gpr_{};
    std::uint64_t hi_{};
    std::uint64_t lo_{};
    std::uint32_t pc_{};
    std::uint32_t next_pc_{4};
    std::uint64_t cycles_{};
    bool halted_{};
};

} // namespace pcsx360
