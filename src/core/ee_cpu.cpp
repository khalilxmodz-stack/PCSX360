#include "pcsx360/ee_cpu.hpp"

#include <bit>
#include <cstdint>
#include <limits>

namespace pcsx360 {
namespace {

constexpr std::uint32_t kOpMask = 0xFC000000U;
constexpr std::uint32_t kRsMask = 0x03E00000U;
constexpr std::uint32_t kRtMask = 0x001F0000U;
constexpr std::uint32_t kRdMask = 0x0000F800U;
constexpr std::uint32_t kSaMask = 0x000007C0U;
constexpr std::uint32_t kFunMask = 0x0000003FU;
constexpr std::uint32_t kImmMask = 0x0000FFFFU;

constexpr std::uint32_t op(std::uint32_t word) { return (word & kOpMask) >> 26U; }
constexpr std::uint32_t rs(std::uint32_t word) { return (word & kRsMask) >> 21U; }
constexpr std::uint32_t rt(std::uint32_t word) { return (word & kRtMask) >> 16U; }
constexpr std::uint32_t rd(std::uint32_t word) { return (word & kRdMask) >> 11U; }
constexpr std::uint32_t sa(std::uint32_t word) { return (word & kSaMask) >> 6U; }
constexpr std::uint32_t fn(std::uint32_t word) { return word & kFunMask; }
constexpr std::uint32_t imm(std::uint32_t word) { return word & kImmMask; }
constexpr std::int64_t sx16(std::uint32_t value) {
    return static_cast<std::int64_t>(static_cast<std::int16_t>(value & kImmMask));
}

} // namespace

void EeCpu::reset(std::uint32_t entry_point) noexcept {
    gpr_.fill(0);
    hi_ = 0;
    lo_ = 0;
    pc_ = entry_point;
    next_pc_ = entry_point + 4U;
    cycles_ = 0;
    halted_ = false;
}

std::int64_t EeCpu::sign_extend16(std::uint32_t value) noexcept {
    return sx16(value);
}

void EeCpu::write_reg(std::uint32_t index, std::uint64_t value) noexcept {
    if (index != 0U && index < gpr_.size()) {
        gpr_[index] = value;
    }
}

void EeCpu::set_reg(std::size_t index, std::uint64_t value) noexcept {
    if (index > 0 && index < gpr_.size()) {
        gpr_[index] = value;
    }
}

std::uint64_t EeCpu::reg(std::size_t index) const noexcept {
    return index < gpr_.size() ? gpr_[index] : 0;
}

std::uint32_t EeCpu::pc() const noexcept { return pc_; }
std::uint64_t EeCpu::cycles() const noexcept { return cycles_; }
bool EeCpu::halted() const noexcept { return halted_; }

EeStepStatus EeCpu::step(Ps2Memory& memory) noexcept {
    if (halted_) {
        return EeStepStatus::Halted;
    }

    const std::uint32_t instruction_pc = pc_;
    std::uint32_t instruction = 0;
    if (!memory.read32(instruction_pc, instruction)) {
        return EeStepStatus::MemoryFault;
    }

    pc_ = next_pc_;
    next_pc_ += 4U;
    ++cycles_;

    const std::uint32_t opcode = op(instruction);
    const std::uint32_t source = rs(instruction);
    const std::uint32_t target = rt(instruction);
    const std::uint32_t destination = rd(instruction);
    const std::uint32_t shift = sa(instruction);
    const std::uint64_t lhs = gpr_[source];
    const std::uint64_t rhs = gpr_[target];
    const std::int64_t immediate = sign_extend16(instruction);

    if (opcode == 0U) {
        switch (fn(instruction)) {
        case 0x00: // SLL
            write_reg(target, static_cast<std::uint32_t>(rhs) << shift);
            return EeStepStatus::Executed;
        case 0x02: // SRL
            write_reg(target, static_cast<std::uint32_t>(rhs) >> shift);
            return EeStepStatus::Executed;
        case 0x03: // SRA
            write_reg(target, static_cast<std::uint32_t>(static_cast<std::int32_t>(rhs) >> shift));
            return EeStepStatus::Executed;
        case 0x08: // JR
            next_pc_ = static_cast<std::uint32_t>(lhs);
            return EeStepStatus::Executed;
        case 0x09: // JALR
            write_reg(destination == 0U ? 31U : destination, static_cast<std::uint64_t>(instruction_pc) + 8U);
            next_pc_ = static_cast<std::uint32_t>(lhs);
            return EeStepStatus::Executed;
        case 0x10: // MFHI
            write_reg(destination, hi_);
            return EeStepStatus::Executed;
        case 0x11: // MTHI
            hi_ = lhs;
            return EeStepStatus::Executed;
        case 0x12: // MFLO
            write_reg(destination, lo_);
            return EeStepStatus::Executed;
        case 0x13: // MTLO
            lo_ = lhs;
            return EeStepStatus::Executed;
        case 0x21: // ADDU
            write_reg(destination, static_cast<std::uint32_t>(lhs + rhs));
            return EeStepStatus::Executed;
        case 0x23: // SUBU
            write_reg(destination, static_cast<std::uint32_t>(lhs - rhs));
            return EeStepStatus::Executed;
        case 0x24: // AND
            write_reg(destination, lhs & rhs);
            return EeStepStatus::Executed;
        case 0x25: // OR
            write_reg(destination, lhs | rhs);
            return EeStepStatus::Executed;
        case 0x26: // XOR
            write_reg(destination, lhs ^ rhs);
            return EeStepStatus::Executed;
        case 0x27: // NOR
            write_reg(destination, ~(lhs | rhs));
            return EeStepStatus::Executed;
        case 0x2A: // SLT
            write_reg(destination, static_cast<std::int64_t>(lhs) < static_cast<std::int64_t>(rhs));
            return EeStepStatus::Executed;
        case 0x2B: // SLTU
            write_reg(destination, lhs < rhs);
            return EeStepStatus::Executed;
        case 0x2C: // DADD (overflow trapping not yet modelled)
        case 0x2D: // DADDU
            write_reg(destination, lhs + rhs);
            return EeStepStatus::Executed;
        case 0x2E: // DSUB (overflow trapping not yet modelled)
        case 0x2F: // DSUBU
            write_reg(destination, lhs - rhs);
            return EeStepStatus::Executed;
        case 0x0D: // BREAK
            halted_ = true;
            return EeStepStatus::Halted;
        default:
            return EeStepStatus::UnsupportedInstruction;
        }
    }

    switch (opcode) {
    case 0x02: { // J
        const std::uint32_t destination_pc = (instruction_pc + 4U) & 0xF0000000U;
        next_pc_ = destination_pc | ((instruction & 0x03FFFFFFU) << 2U);
        return EeStepStatus::Executed;
    }
    case 0x03: { // JAL
        write_reg(31U, static_cast<std::uint64_t>(instruction_pc) + 8U);
        const std::uint32_t destination_pc = (instruction_pc + 4U) & 0xF0000000U;
        next_pc_ = destination_pc | ((instruction & 0x03FFFFFFU) << 2U);
        return EeStepStatus::Executed;
    }
    case 0x04: // BEQ
    case 0x05: // BNE
    case 0x06: // BLEZ
    case 0x07: // BGTZ
        if ((opcode == 0x04U && lhs == rhs) ||
            (opcode == 0x05U && lhs != rhs) ||
            (opcode == 0x06U && static_cast<std::int64_t>(lhs) <= 0) ||
            (opcode == 0x07U && static_cast<std::int64_t>(lhs) > 0)) {
            next_pc_ = instruction_pc + 4U + static_cast<std::uint32_t>(immediate * 4);
        }
        return EeStepStatus::Executed;
    case 0x09: // ADDIU
        write_reg(target, static_cast<std::uint32_t>(lhs + static_cast<std::uint64_t>(immediate)));
        return EeStepStatus::Executed;
    case 0x19: // DADDIU
        write_reg(target, lhs + static_cast<std::uint64_t>(immediate));
        return EeStepStatus::Executed;
    case 0x0C: // ANDI
        write_reg(target, lhs & imm(instruction));
        return EeStepStatus::Executed;
    case 0x0D: // ORI
        write_reg(target, lhs | imm(instruction));
        return EeStepStatus::Executed;
    case 0x0E: // XORI
        write_reg(target, lhs ^ imm(instruction));
        return EeStepStatus::Executed;
    case 0x0F: // LUI
        write_reg(target, static_cast<std::uint32_t>(imm(instruction) << 16U));
        return EeStepStatus::Executed;
    case 0x0A: // SLTI
        write_reg(target, static_cast<std::int64_t>(lhs) < immediate);
        return EeStepStatus::Executed;
    case 0x0B: // SLTIU
        write_reg(target, lhs < static_cast<std::uint64_t>(immediate));
        return EeStepStatus::Executed;
    case 0x23: { // LW (sign-extends on the 64-bit EE)
        const std::uint32_t address = static_cast<std::uint32_t>(lhs + static_cast<std::uint64_t>(immediate));
        std::uint32_t value = 0;
        if (!memory.read32(address, value)) {
            return EeStepStatus::MemoryFault;
        }
        write_reg(target, static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(value))));
        return EeStepStatus::Executed;
    }
    case 0x2B: { // SW
        const std::uint32_t address = static_cast<std::uint32_t>(lhs + static_cast<std::uint64_t>(immediate));
        return memory.write32(address, static_cast<std::uint32_t>(rhs))
            ? EeStepStatus::Executed : EeStepStatus::MemoryFault;
    }
    case 0x37: { // LD
        const std::uint32_t address = static_cast<std::uint32_t>(lhs + static_cast<std::uint64_t>(immediate));
        std::uint64_t value = 0;
        if (!memory.read64(address, value)) {
            return EeStepStatus::MemoryFault;
        }
        write_reg(target, value);
        return EeStepStatus::Executed;
    }
    case 0x3F: { // SD
        const std::uint32_t address = static_cast<std::uint32_t>(lhs + static_cast<std::uint64_t>(immediate));
        return memory.write64(address, rhs) ? EeStepStatus::Executed : EeStepStatus::MemoryFault;
    }
    default:
        return EeStepStatus::UnsupportedInstruction;
    }
}

EeRunResult EeCpu::run(Ps2Memory& memory, std::size_t instruction_budget) noexcept {
    EeRunResult result{};
    for (; result.instructions < instruction_budget; ++result.instructions) {
        result.status = step(memory);
        if (result.status != EeStepStatus::Executed) {
            ++result.instructions;
            return result;
        }
    }
    result.status = halted_ ? EeStepStatus::Halted : EeStepStatus::Executed;
    return result;
}

} // namespace pcsx360
