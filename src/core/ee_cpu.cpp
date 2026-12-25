#include "pcsx360/ee_cpu.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace pcsx360 {
namespace {

constexpr std::uint32_t kOp(std::uint32_t v) { return v >> 26U; }
constexpr std::uint32_t kRs(std::uint32_t v) { return (v >> 21U) & 31U; }
constexpr std::uint32_t kRt(std::uint32_t v) { return (v >> 16U) & 31U; }
constexpr std::uint32_t kRd(std::uint32_t v) { return (v >> 11U) & 31U; }
constexpr std::uint32_t kSa(std::uint32_t v) { return (v >> 6U) & 31U; }
constexpr std::uint32_t kFn(std::uint32_t v) { return v & 63U; }
constexpr std::uint32_t kImm(std::uint32_t v) { return v & 0xFFFFU; }
constexpr std::int32_t kSImm(std::uint32_t v) {
    return static_cast<std::int16_t>(v & 0xFFFFU);
}

constexpr std::uint32_t kStatusIE = 1U << 0U;
constexpr std::uint32_t kStatusEXL = 1U << 1U;
constexpr std::uint32_t kStatusERL = 1U << 2U;
constexpr std::uint32_t kStatusBEV = 1U << 22U;
constexpr std::uint32_t kStatusCU0 = 1U << 28U;
constexpr std::uint32_t kStatusCU1 = 1U << 29U;
constexpr std::uint32_t kStatusCU2 = 1U << 30U;
constexpr std::uint32_t kCauseBD = 1U << 31U;
constexpr std::uint32_t kCauseIPMask = 0x0000FF00U;
constexpr std::uint32_t kCauseExcMask = 0x0000007CU;

constexpr std::uint32_t lane32(U128 v, unsigned int lane) {
    if (lane < 2U)
        return static_cast<std::uint32_t>(v.lo >> (lane * 32U));
    return static_cast<std::uint32_t>(v.hi >> ((lane - 2U) * 32U));
}

constexpr std::uint16_t lane16(U128 v, unsigned int lane) {
    if (lane < 4U)
        return static_cast<std::uint16_t>(v.lo >> (lane * 16U));
    return static_cast<std::uint16_t>(v.hi >> ((lane - 4U) * 16U));
}

constexpr std::uint8_t lane8(U128 v, unsigned int lane) {
    if (lane < 8U)
        return static_cast<std::uint8_t>(v.lo >> (lane * 8U));
    return static_cast<std::uint8_t>(v.hi >> ((lane - 8U) * 8U));
}

constexpr void put32(U128& v, unsigned int lane, std::uint32_t value) {
    if (lane < 2U) {
        const unsigned int shift = lane * 32U;
        v.lo = (v.lo & ~(0xFFFFFFFFULL << shift)) | (static_cast<std::uint64_t>(value) << shift);
    } else {
        const unsigned int shift = (lane - 2U) * 32U;
        v.hi = (v.hi & ~(0xFFFFFFFFULL << shift)) | (static_cast<std::uint64_t>(value) << shift);
    }
}

constexpr void put16(U128& v, unsigned int lane, std::uint16_t value) {
    if (lane < 4U) {
        const unsigned int shift = lane * 16U;
        v.lo = (v.lo & ~(0xFFFFULL << shift)) | (static_cast<std::uint64_t>(value) << shift);
    } else {
        const unsigned int shift = (lane - 4U) * 16U;
        v.hi = (v.hi & ~(0xFFFFULL << shift)) | (static_cast<std::uint64_t>(value) << shift);
    }
}

constexpr void put8(U128& v, unsigned int lane, std::uint8_t value) {
    if (lane < 8U) {
        const unsigned int shift = lane * 8U;
        v.lo = (v.lo & ~(0xFFULL << shift)) | (static_cast<std::uint64_t>(value) << shift);
    } else {
        const unsigned int shift = (lane - 8U) * 8U;
        v.hi = (v.hi & ~(0xFFULL << shift)) | (static_cast<std::uint64_t>(value) << shift);
    }
}

constexpr std::uint64_t sign_extend32(std::uint32_t value) {
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(value)));
}

constexpr std::uint32_t clamp_s32(std::int64_t value) {
    if (value > std::numeric_limits<std::int32_t>::max())
        return 0x7FFFFFFFU;
    if (value < std::numeric_limits<std::int32_t>::min())
        return 0x80000000U;
    return static_cast<std::uint32_t>(static_cast<std::int32_t>(value));
}

constexpr std::uint16_t clamp_s16(std::int32_t value) {
    if (value > std::numeric_limits<std::int16_t>::max())
        return 0x7FFFU;
    if (value < std::numeric_limits<std::int16_t>::min())
        return 0x8000U;
    return static_cast<std::uint16_t>(static_cast<std::int16_t>(value));
}

constexpr std::uint8_t clamp_s8(std::int16_t value) {
    if (value > std::numeric_limits<std::int8_t>::max())
        return 0x7FU;
    if (value < std::numeric_limits<std::int8_t>::min())
        return 0x80U;
    return static_cast<std::uint8_t>(static_cast<std::int8_t>(value));
}

constexpr std::uint32_t leading_sign_count(std::uint32_t value) {
    const std::uint32_t folded = (value & 0x80000000U) != 0U ? ~value : value;
    return static_cast<std::uint32_t>(std::countl_zero(folded)) - 1U;
}

} // namespace

EeCpu::EeCpu() noexcept {
    vu1_.set_vpu_stat_owner(&vu0_);
}

GraphicsSynthesizer& EeCpu::gs() noexcept { return gs_; }
const GraphicsSynthesizer& EeCpu::gs() const noexcept { return gs_; }

void EeCpu::service_graphics(std::size_t gif_qword_budget) noexcept {
    try {
        if (const GifTransfer* transfer = vu1_.xgkick_transfer(); transfer != nullptr &&
            !gs_.has_transfer(GifPathId::Path1, transfer->id))
            (void)gs_.submit(GifPathId::Path1, *transfer);

        (void)gs_.service(gif_qword_budget);
        std::uint64_t completed_id = 0U;
        while (gs_.take_completion(GifPathId::Path1, completed_id)) {
            const GifTransfer* pending = vu1_.xgkick_transfer();
            if (pending != nullptr && pending->id == completed_id)
                vu1_.complete_xgkick();
        }
        while (gs_.take_completion(GifPathId::Path2, completed_id)) {}
        while (gs_.take_completion(GifPathId::Path3, completed_id)) {}
    } catch (...) {
        // Host allocation failures must not unwind through the noexcept EE core.
    }
}

std::size_t EeCpu::service_dma(Ps2Memory& memory, std::size_t qword_budget) noexcept {
    try {
        return dmac_.service(memory, vif1_, vu1_, gs_, qword_budget);
    } catch (...) {
        return 0U;
    }
}

void EeCpu::reset(std::uint32_t entry_point) noexcept {
    gpr_.fill(U128{});
    hi_ = {};
    lo_ = {};
    cp0_.fill(0);
    tlb_.fill(TlbEntry{});
    fpr_.fill(0);
    vu0_.reset();
    vu1_.reset();
    gs_.reset();
    vif1_.reset();
    dmac_.reset();
    last_instruction_ = 0U;
    last_instruction_pc_ = entry_point;
    fcr31_ = 0x01000001U;
    fpu_accumulator_ = 0.0F;
    sa_ = 0;
    // Enable the EE, FPU and VU coprocessor access bits for the initial kernel state.
    cp0_[kCp0Status] = kStatusCU0 | kStatusCU1 | kStatusCU2;
    cp0_[15] = 0x00002E20U; // R5900 Processor ID / revision.
    cp0_[16] = 0x00000440U; // PS2 EE Config reset value.
    cp0_[1] = 47U; // Random starts at the last EE TLB slot; Wired defaults to zero.
    tlb_translation_enabled_ = false;
    pc_ = entry_point;
    next_pc_ = entry_point + 4U;
    cycles_ = 0;
    exception_count_ = 0;
    last_exception_ = EeExceptionCode::ReservedInstruction;
    branch_delay_pending_ = false;
    halted_ = false;
}

void EeCpu::reset_for_guest_boot(std::uint32_t entry_point) noexcept {
    reset(entry_point);
    tlb_translation_enabled_ = true;
}

void EeCpu::reset_for_bios_boot() noexcept {
    reset(0xBFC00000U);
    // PCSX2's EE cpuReset() state: Config=0x440, Status has CU0/CU1/CU2,
    // BEV and TS set, and ERL marks the reset-level error state.
    cp0_[kCp0Status] = 0x70400004U;
    cp0_[16] = 0x00000440U;
    cp0_[15] = 0x00002E20U;
    cp0_[1] = 47U;
    cp0_[6] = 0U;
    tlb_translation_enabled_ = true;
}

std::uint64_t EeCpu::reg(std::size_t index) const noexcept {
    return index < gpr_.size() ? gpr_[index].lo : 0;
}

U128 EeCpu::reg128(std::size_t index) const noexcept {
    return index < gpr_.size() ? gpr_[index] : U128{};
}

void EeCpu::set_reg(std::size_t index, std::uint64_t value) noexcept {
    if (index > 0 && index < gpr_.size())
        gpr_[index].lo = value;
}

void EeCpu::set_reg128(std::size_t index, U128 value) noexcept {
    if (index > 0 && index < gpr_.size())
        gpr_[index] = value;
}

void EeCpu::write_reg64(std::uint32_t index, std::uint64_t value) noexcept {
    if (index != 0U && index < gpr_.size())
        gpr_[index].lo = value;
}

void EeCpu::write_reg32_sign_extended(std::uint32_t index, std::uint32_t value) noexcept {
    write_reg64(index, sign_extend32(value));
}

void EeCpu::write_reg128(std::uint32_t index, U128 value) noexcept {
    if (index != 0U && index < gpr_.size())
        gpr_[index] = value;
}

U128 EeCpu::hi128() const noexcept { return hi_; }
U128 EeCpu::lo128() const noexcept { return lo_; }
std::uint64_t EeCpu::hi() const noexcept { return hi_.lo; }
std::uint64_t EeCpu::lo() const noexcept { return lo_.lo; }

std::uint32_t EeCpu::cp0(std::size_t index) const noexcept {
    return index < cp0_.size() ? cp0_[index] : 0;
}

void EeCpu::set_tlb_translation_enabled(bool enabled) noexcept {
    tlb_translation_enabled_ = enabled;
}

bool EeCpu::tlb_translation_enabled() const noexcept {
    return tlb_translation_enabled_;
}

void EeCpu::set_interrupt_line(unsigned int line, bool asserted) noexcept {
    if (line >= 8U)
        return;
    const std::uint32_t mask = 1U << (8U + line);
    if (asserted)
        cp0_[kCp0Cause] |= mask;
    else
        cp0_[kCp0Cause] &= ~mask;
}

bool EeCpu::interrupt_pending() const noexcept {
    const std::uint32_t status = cp0_[kCp0Status];
    if ((status & (kStatusIE | (1U << 16U))) != (kStatusIE | (1U << 16U)) || (status & (kStatusEXL | kStatusERL)) != 0U)
        return false;
    const std::uint32_t pending = cp0_[kCp0Cause] & kCauseIPMask;
    const std::uint32_t enabled = (status >> 8U) & 0xFFU;
    return (pending & (enabled << 8U)) != 0U;
}

std::uint32_t EeCpu::fpr(std::size_t index) const noexcept {
    return index < fpr_.size() ? fpr_[index] : 0;
}
std::uint32_t EeCpu::fcr31() const noexcept { return fcr31_; }
EeExceptionCode EeCpu::last_exception() const noexcept { return last_exception_; }
std::uint64_t EeCpu::exception_count() const noexcept { return exception_count_; }
std::uint32_t EeCpu::pc() const noexcept { return pc_; }
std::uint64_t EeCpu::cycles() const noexcept { return cycles_; }
bool EeCpu::halted() const noexcept { return halted_; }
std::uint32_t EeCpu::last_instruction() const noexcept { return last_instruction_; }
std::uint32_t EeCpu::last_instruction_pc() const noexcept { return last_instruction_pc_; }
VectorUnit& EeCpu::vu0() noexcept { return vu0_; }
const VectorUnit& EeCpu::vu0() const noexcept { return vu0_; }
VectorUnit& EeCpu::vu1() noexcept { return vu1_; }
const VectorUnit& EeCpu::vu1() const noexcept { return vu1_; }

bool EeCpu::coprocessor_usable(unsigned int coprocessor) const noexcept {
    if (coprocessor > 3U)
        return false;
    return (cp0_[kCp0Status] & (1U << (28U + coprocessor))) != 0U;
}

bool EeCpu::add_overflow64(std::uint64_t lhs, std::uint64_t rhs,
                           std::uint64_t result) const noexcept {
    return ((~(lhs ^ rhs) & (lhs ^ result)) >> 63U) != 0U;
}

bool EeCpu::sub_overflow64(std::uint64_t lhs, std::uint64_t rhs,
                           std::uint64_t result) const noexcept {
    return (((lhs ^ rhs) & (lhs ^ result)) >> 63U) != 0U;
}

void EeCpu::schedule_branch(std::uint32_t target) noexcept {
    next_pc_ = target;
    branch_delay_pending_ = true;
}

void EeCpu::annul_delay_slot() noexcept {
    // The common PC advance has already left pc_ at the delay-slot instruction
    // and next_pc_ at the instruction after it. A not-taken likely branch skips it.
    pc_ = next_pc_;
    next_pc_ += 4U;
    branch_delay_pending_ = false;
}

void EeCpu::raise_exception(EeExceptionCode code, std::uint32_t instruction_pc,
                            bool in_delay_slot, std::uint32_t bad_address,
                            bool tlb_refill) noexcept {
    const std::uint32_t status = cp0_[kCp0Status];
    const bool already_exl = (status & kStatusEXL) != 0U;
    cp0_[kCp0Cause] = (cp0_[kCp0Cause] & ~(kCauseExcMask | kCauseBD)) |
                      (static_cast<std::uint32_t>(code) << 2U);
    if (!already_exl) {
        cp0_[kCp0Epc] = in_delay_slot ? instruction_pc - 4U : instruction_pc;
        if (in_delay_slot)
            cp0_[kCp0Cause] |= kCauseBD;
    }
    if (code == EeExceptionCode::AddressLoad || code == EeExceptionCode::AddressStore ||
        code == EeExceptionCode::TlbLoad || code == EeExceptionCode::TlbStore ||
        code == EeExceptionCode::TlbModification)
        cp0_[kCp0BadVAddr] = bad_address;

    cp0_[kCp0Status] |= kStatusEXL;
    // Match the EE's BEV bootstrap vectors: TLB refill at +0x200,
    // general exceptions at +0x380, and interrupt entry at +0x400.
    std::uint32_t vector_offset = 0x180U;
    if (!already_exl && tlb_refill)
        vector_offset = 0U;
    else if (!already_exl && code == EeExceptionCode::Interrupt)
        vector_offset = 0x200U;
    const std::uint32_t vector_base = (status & kStatusBEV) != 0U
        ? 0xBFC00200U
        : 0x80000000U;
    const std::uint32_t vector = vector_base + vector_offset;
    pc_ = vector;
    next_pc_ = vector + 4U;
    branch_delay_pending_ = false;
    last_exception_ = code;
    ++exception_count_;
}

void EeCpu::raise_translation_exception(EeExceptionCode code, std::uint32_t virtual_address,
                                         std::uint32_t instruction_pc, bool in_delay_slot,
                                         bool refill) noexcept {
    cp0_[kCp0BadVAddr] = virtual_address;
    cp0_[10] = (cp0_[10] & 0x00001FFFU) | (virtual_address & 0xFFFFE000U);
    cp0_[4] = (cp0_[4] & 0xFF80000FU) | ((virtual_address >> 9U) & 0x007FFFF0U);
    raise_exception(code, instruction_pc, in_delay_slot, virtual_address, refill);
}

bool EeCpu::translate_address(std::uint32_t virtual_address, bool write,
                              std::uint32_t& physical_address,
                              EeExceptionCode& failure, bool& refill) const noexcept {
    // KSEG0 and KSEG1 are direct-mapped, independent of the TLB enable switch.
    if (!tlb_translation_enabled_ ||
        (virtual_address >= 0x80000000U && virtual_address < 0xC0000000U)) {
        physical_address = virtual_address & Ps2Memory::kPhysicalAddressMask;
        refill = false;
        return true;
    }

    const std::uint32_t asid = cp0_[10] & 0xFFU;
    for (const TlbEntry& entry : tlb_) {
        const std::uint32_t page_mask = entry.page_mask & 0x01FFE000U;
        const std::uint32_t pair_mask = page_mask | 0x1FFFU;
        const bool global = (entry.entry_lo0 & 1U) != 0U && (entry.entry_lo1 & 1U) != 0U;
        if ((entry.entry_hi & ~pair_mask) != (virtual_address & ~pair_mask) ||
            (!global && (entry.entry_hi & 0xFFU) != asid))
            continue;

        const std::uint32_t page_size = (pair_mask + 1U) >> 1U;
        const bool odd_page = (virtual_address & page_size) != 0U;
        const std::uint32_t entry_lo = odd_page ? entry.entry_lo1 : entry.entry_lo0;
        if ((entry_lo & 0x2U) == 0U) {
            failure = write ? EeExceptionCode::TlbStore : EeExceptionCode::TlbLoad;
            refill = false;
            return false;
        }
        if (write && (entry_lo & 0x4U) == 0U) {
            failure = EeExceptionCode::TlbModification;
            refill = false;
            return false;
        }

        const std::uint32_t page_offset = virtual_address & (page_size - 1U);
        const std::uint32_t pfn = (entry_lo >> 6U) & 0x000FFFFFU;
        const std::uint32_t physical_base = (pfn << 12U) & ~(page_size - 1U);
        physical_address = (physical_base | page_offset) & Ps2Memory::kPhysicalAddressMask;
        refill = false;
        return true;
    }

    failure = write ? EeExceptionCode::TlbStore : EeExceptionCode::TlbLoad;
    refill = true;
    return false;
}

void EeCpu::update_tlb_probe() noexcept {
    const std::uint32_t vpn = cp0_[10] & 0xFFFFE000U;
    const std::uint32_t asid = cp0_[10] & 0xFFU;
    cp0_[0] = 0x80000000U;
    for (std::size_t i = 0; i < tlb_.size(); ++i) {
        const TlbEntry& entry = tlb_[i];
        const std::uint32_t pair_mask = (entry.page_mask & 0x01FFE000U) | 0x1FFFU;
        const bool global = (entry.entry_lo0 & 1U) != 0U && (entry.entry_lo1 & 1U) != 0U;
        if ((entry.entry_hi & ~pair_mask) == (vpn & ~pair_mask) &&
            (global || (entry.entry_hi & 0xFFU) == asid)) {
            cp0_[0] = static_cast<std::uint32_t>(i);
            return;
        }
    }
}

EeStepStatus EeCpu::execute_cop0(std::uint32_t instruction, std::uint32_t instruction_pc, bool in_delay_slot) noexcept {
    const std::uint32_t cop_rs = kRs(instruction);
    const std::uint32_t rt = kRt(instruction);
    const std::uint32_t rd = kRd(instruction);

    if (cop_rs == 0U) { // MFC0
        std::uint32_t value = cp0_[rd];
        if (rd == 12U)
            value &= 0xF0C79C1FU; // EE-visible Status bits, matching PCSX2.
        write_reg32_sign_extended(rt, value);
        return EeStepStatus::Executed;
    }
    if (cop_rs == 4U) { // MTC0
        const std::uint32_t value = static_cast<std::uint32_t>(gpr_[rt].lo);
        switch (rd) {
        case 0: // Index
            cp0_[0] = value & 0x8000003FU;
            break;
        case 1: // Random is hardware-owned.
        case 8: // BadVAddr is hardware-owned.
            break;
        case 2: // EntryLo0 also carries the EE scratchpad selector in bit 31.
            cp0_[rd] = value & 0x83FFFFFFU;
            break;
        case 3: // EntryLo1
            cp0_[rd] = value & 0x03FFFFFFU;
            break;
        case 4: // Context: preserve implementation-defined PTEBase on writes.
            cp0_[4] = (value & 0xFF800000U) | (cp0_[4] & 0x007FFFF0U);
            break;
        case 5: // PageMask only exposes the architecturally defined mask bits.
            cp0_[5] = value & 0x01FFE000U;
            break;
        case 6: // Wired bounds the Random replacement interval.
            cp0_[6] = std::min(value & 0x3FU, 47U);
            cp0_[1] = 47U;
            break;
        case 9: // Count
            cp0_[9] = value;
            break;
        case 10: // EntryHi: VPN2 plus ASID.
            cp0_[10] = value & 0xFFFFE0FFU;
            break;
        case 11: // Compare clears the timer interrupt.
            cp0_[11] = value;
            cp0_[kCp0Cause] &= ~(1U << 15U);
            break;
        case 12: // Status
            cp0_[12] = value;
            break;
        case 13: // Cause software interrupt bits are writable.
            cp0_[13] = (cp0_[13] & ~0x00000300U) | (value & 0x00000300U);
            break;
        case 14: // EPC
            cp0_[14] = value;
            break;
        case 16: // Config: protect the read-only I/D cache-size fields.
            cp0_[16] = (value & ~0x00000FC0U) | 0x00000440U;
            break;
        default:
            cp0_[rd] = value;
            break;
        }
        return EeStepStatus::Executed;
    }
    if (cop_rs == 8U) { // BC0F/T/FL/TL
        const std::uint32_t condition = (cp0_[12] >> 16U) & 1U;
        const std::uint32_t kind = rt & 3U;
        const bool take = ((kind & 1U) != 0U) == (condition != 0U);
        if (take)
            schedule_branch(pc_ + static_cast<std::uint32_t>(kSImm(instruction) * 4));
        else if ((kind & 2U) != 0U)
            annul_delay_slot();
        return EeStepStatus::Executed;
    }
    if (cop_rs != 16U) {
        raise_exception(EeExceptionCode::ReservedInstruction, instruction_pc, in_delay_slot);
        return EeStepStatus::ExceptionRaised;
    }

    switch (kFn(instruction)) {
    case 0x01: { // TLBR
        const std::uint32_t index = cp0_[0] & 0x3FU;
        if (index >= tlb_.size())
            break;
        const std::uint32_t page_mask = tlb_[index].page_mask & 0x01FFE000U;
        const std::uint32_t global = tlb_[index].entry_lo0 & tlb_[index].entry_lo1 & 1U;
        cp0_[5] = page_mask;
        cp0_[10] = tlb_[index].entry_hi & ~(page_mask | 0x00001F00U);
        cp0_[2] = (tlb_[index].entry_lo0 & ~0xFC000001U) | global;
        cp0_[3] = (tlb_[index].entry_lo1 & ~0x7C000001U) | global;
        return EeStepStatus::Executed;
    }
    case 0x02: // TLBWI
    case 0x06: { // TLBWR
        const std::uint32_t index = (kFn(instruction) == 0x02U ? cp0_[0] : cp0_[1]) & 0x3FU;
        if (index >= tlb_.size())
            break;
        tlb_[index] = {
            cp0_[5] & 0x01FFE000U,
            cp0_[10] & 0xFFFFE0FFU,
            cp0_[2] & 0x83FFFFFFU,
            cp0_[3] & 0x03FFFFFFU
        };
        return EeStepStatus::Executed;
    }
    case 0x08: // TLBP
        update_tlb_probe();
        return EeStepStatus::Executed;
    case 0x18: // ERET
        if ((cp0_[12] & kStatusERL) != 0U) {
            pc_ = cp0_[30]; // ErrorEPC
            cp0_[12] &= ~kStatusERL;
        } else {
            pc_ = cp0_[kCp0Epc];
            cp0_[12] &= ~kStatusEXL;
        }
        next_pc_ = pc_ + 4U;
        branch_delay_pending_ = false;
        return EeStepStatus::Executed;
    case 0x38: // EI
        cp0_[12] |= 1U << 16U;
        return EeStepStatus::Executed;
    case 0x39: // DI
        cp0_[12] &= ~(1U << 16U);
        return EeStepStatus::Executed;
    default:
        break;
    }

    raise_exception(EeExceptionCode::ReservedInstruction, instruction_pc, in_delay_slot);
    return EeStepStatus::ExceptionRaised;
}

EeStepStatus EeCpu::execute_cop2(std::uint32_t instruction,
                                     std::uint32_t instruction_pc,
                                     bool in_delay_slot) noexcept {
    if (!coprocessor_usable(2U)) {
        raise_exception(EeExceptionCode::CoprocessorUnusable, instruction_pc, in_delay_slot);
        return EeStepStatus::ExceptionRaised;
    }

    const std::uint32_t fmt = kRs(instruction);
    const std::uint32_t rt = kRt(instruction);
    const std::uint32_t fs = kRd(instruction);
    switch (fmt) {
    case 1U: { // QMFC2
        const VuVector& value = vu0_.vf(fs);
        write_reg128(rt, {static_cast<std::uint64_t>(value.lane[0]) |
                              (static_cast<std::uint64_t>(value.lane[1]) << 32U),
                          static_cast<std::uint64_t>(value.lane[2]) |
                              (static_cast<std::uint64_t>(value.lane[3]) << 32U)});
        return EeStepStatus::Executed;
    }
    case 2U: { // CFC2
        std::uint32_t value = vu0_.control(fs);
        if (fs == 20U)
            value &= 0x007FFFFFU;
        write_reg32_sign_extended(rt, value);
        return EeStepStatus::Executed;
    }
    case 5U: { // QMTC2
        const U128 source = gpr_[rt];
        VuVector value{};
        value.lane[0] = static_cast<std::uint32_t>(source.lo);
        value.lane[1] = static_cast<std::uint32_t>(source.lo >> 32U);
        value.lane[2] = static_cast<std::uint32_t>(source.hi);
        value.lane[3] = static_cast<std::uint32_t>(source.hi >> 32U);
        vu0_.set_vf(fs, value);
        return EeStepStatus::Executed;
    }
    case 6U: // CTC2
        vu0_.set_control(fs, static_cast<std::uint32_t>(gpr_[rt].lo));
        return EeStepStatus::Executed;
    case 8U: { // BC2F/T/FL/TL: branch on VU status condition.
        const std::uint32_t kind = rt & 3U;
        // PCSX2's CP2COND is VPU_STAT bit 8, not the arithmetic StatusFlag low bit.
        const bool condition = (vu0_.control(29U) & (1U << 8U)) != 0U;
        const bool take = ((kind & 1U) != 0U) == condition;
        if (take)
            schedule_branch(pc_ + static_cast<std::uint32_t>(kSImm(instruction) * 4));
        else if ((kind & 2U) != 0U)
            annul_delay_slot();
        return EeStepStatus::Executed;
    }
    default:
        if (fmt >= 16U) {
            const VuStepStatus status = vu0_.execute_macro(instruction);
            if (status == VuStepStatus::Executed)
                return EeStepStatus::Executed;
        }
        raise_exception(EeExceptionCode::ReservedInstruction, instruction_pc, in_delay_slot);
        return EeStepStatus::ExceptionRaised;
    }
}

EeStepStatus EeCpu::execute_cop1(std::uint32_t instruction, std::uint32_t instruction_pc, bool in_delay_slot) noexcept {
    if (!coprocessor_usable(1U)) {
        raise_exception(EeExceptionCode::CoprocessorUnusable, instruction_pc, in_delay_slot);
        return EeStepStatus::ExceptionRaised;
    }

    const std::uint32_t fmt = kRs(instruction);
    const std::uint32_t rt = kRt(instruction);
    const std::uint32_t fs = kRd(instruction);
    const std::uint32_t fd = kSa(instruction);
    const std::uint32_t function = kFn(instruction);

    if (fmt == 0U) { // MFC1: sign-extend a word to the EE's low 64-bit lane.
        write_reg32_sign_extended(rt, fpr_[fs]);
        return EeStepStatus::Executed;
    }
    if (fmt == 2U) { // CFC1
        const std::uint32_t value = fs >= 16U
            ? ((fcr31_ & 0x0083C078U) | 0x01000001U)
            : 0x00002E30U;
        write_reg32_sign_extended(rt, value);
        return EeStepStatus::Executed;
    }
    if (fmt == 4U) { // MTC1
        fpr_[fs] = static_cast<std::uint32_t>(gpr_[rt].lo);
        return EeStepStatus::Executed;
    }
    if (fmt == 6U) { // CTC1
        if (fs == 31U)
            fcr31_ = static_cast<std::uint32_t>(gpr_[rt].lo);
        return EeStepStatus::Executed;
    }
    if (fmt == 8U) { // BC1F/T/FL/TL
        const std::uint32_t kind = rt & 3U;
        const bool condition = (fcr31_ & (1U << 23U)) != 0U;
        const bool take = ((kind & 1U) != 0U) == condition;
        if (take)
            schedule_branch(pc_ + static_cast<std::uint32_t>(kSImm(instruction) * 4));
        else if ((kind & 2U) != 0U)
            annul_delay_slot();
        return EeStepStatus::Executed;
    }

    if (fmt == 20U && function == 0x20U) { // CVT.S.W
        const std::int32_t integer = static_cast<std::int32_t>(fpr_[fs]);
        const float converted = static_cast<float>(integer);
        if (static_cast<double>(converted) != static_cast<double>(integer)) {
            fcr31_ = (fcr31_ & ~0x0003F000U) | (1U << 12U);
            fcr31_ |= 1U << 2U;
            if ((fcr31_ & (1U << 7U)) != 0U) {
                raise_exception(EeExceptionCode::FloatingPoint, instruction_pc, in_delay_slot);
                return EeStepStatus::ExceptionRaised;
            }
        } else {
            fcr31_ &= ~0x0003F000U;
        }
        fpr_[fd] = std::bit_cast<std::uint32_t>(converted);
        return EeStepStatus::Executed;
    }
    if (fmt != 16U) {
        raise_exception(EeExceptionCode::ReservedInstruction, instruction_pc, in_delay_slot);
        return EeStepStatus::ExceptionRaised;
    }

    const float source = std::bit_cast<float>(fpr_[fs]);
    const float target = std::bit_cast<float>(fpr_[rt]);
    float result = 0.0F;
    bool operation_causes_recorded = false;

    constexpr std::uint32_t kFpuCauseMask = 0x0003F000U;
    constexpr std::uint32_t kFpuFlagMask = 0x0000007CU;
    fcr31_ &= ~kFpuCauseMask; // Cause bits describe the most recent FP operation.
    const auto record_fpu_conditions = [&](std::uint32_t causes) {
        if (causes == 0U)
            return false;
        fcr31_ = (fcr31_ & ~kFpuCauseMask) | (causes & kFpuCauseMask);
        fcr31_ |= (causes >> 10U) & kFpuFlagMask;
        const std::uint32_t enabled = (causes >> 5U) & 0x00000F80U;
        if ((fcr31_ & enabled) != 0U) {
            raise_exception(EeExceptionCode::FloatingPoint, instruction_pc, in_delay_slot);
            return true;
        }
        return false;
    };
    const auto arithmetic_causes = [](float value, float lhs, float rhs) {
        if (std::isnan(value) && !std::isnan(lhs) && !std::isnan(rhs))
            return 1U << 16U; // Invalid operation.
        if (std::isinf(value) && std::isfinite(lhs) && std::isfinite(rhs))
            return 1U << 14U; // Overflow.
        return 0U;
    };

    if (fmt != 16U) {
        raise_exception(EeExceptionCode::ReservedInstruction, instruction_pc, in_delay_slot);
        return EeStepStatus::ExceptionRaised;
    }

    switch (function) {
    case 0x00: result = source + target; break; // ADD.S
    case 0x01: result = source - target; break; // SUB.S
    case 0x02: result = source * target; break; // MUL.S
    case 0x03:
        if (target == 0.0F) {
            const std::uint32_t cause = source == 0.0F ? (1U << 16U) : (1U << 15U);
            operation_causes_recorded = true;
            if (record_fpu_conditions(cause))
                return EeStepStatus::ExceptionRaised;
        }
        result = source / target;
        break; // DIV.S
    case 0x04:
        if (target < 0.0F) {
            operation_causes_recorded = true;
            if (record_fpu_conditions(1U << 16U))
                return EeStepStatus::ExceptionRaised;
        }
        result = std::sqrt(target);
        break; // SQRT.S
    case 0x05: result = std::fabs(source); break; // ABS.S
    case 0x06: result = source; break; // MOV.S
    case 0x07: result = -source; break; // NEG.S
    case 0x16: // RSQRT.S = Fs / sqrt(Ft)
        if (target < 0.0F) {
            operation_causes_recorded = true;
            if (record_fpu_conditions(1U << 16U))
                return EeStepStatus::ExceptionRaised;
        } else if (target == 0.0F) {
            const std::uint32_t cause = source == 0.0F ? (1U << 16U) : (1U << 15U);
            operation_causes_recorded = true;
            if (record_fpu_conditions(cause))
                return EeStepStatus::ExceptionRaised;
        }
        result = source / std::sqrt(target);
        break;
    case 0x18: // ADDA.S
        result = source + target;
        if (record_fpu_conditions(arithmetic_causes(result, source, target)))
            return EeStepStatus::ExceptionRaised;
        fpu_accumulator_ = result;
        return EeStepStatus::Executed;
    case 0x19: // SUBA.S
        result = source - target;
        if (record_fpu_conditions(arithmetic_causes(result, source, target)))
            return EeStepStatus::ExceptionRaised;
        fpu_accumulator_ = result;
        return EeStepStatus::Executed;
    case 0x1A: // MULA.S
        result = source * target;
        if (record_fpu_conditions(arithmetic_causes(result, source, target)))
            return EeStepStatus::ExceptionRaised;
        fpu_accumulator_ = result;
        return EeStepStatus::Executed;
    case 0x1C: // MADD.S; materialize product rounding before the accumulator add.
    case 0x1D: { // MSUB.S
        volatile float rounded_product = source * target;
        result = function == 0x1CU
            ? fpu_accumulator_ + rounded_product
            : fpu_accumulator_ - rounded_product;
        operation_causes_recorded = true;
        if (record_fpu_conditions(arithmetic_causes(result, fpu_accumulator_, rounded_product)))
            return EeStepStatus::ExceptionRaised;
        break;
    }
    case 0x1E: // MADDA.S
    case 0x1F: { // MSUBA.S
        volatile float rounded_product = source * target;
        result = function == 0x1EU
            ? fpu_accumulator_ + rounded_product
            : fpu_accumulator_ - rounded_product;
        if (record_fpu_conditions(arithmetic_causes(result, fpu_accumulator_, rounded_product)))
            return EeStepStatus::ExceptionRaised;
        fpu_accumulator_ = result;
        return EeStepStatus::Executed;
    }
    case 0x24: { // CVT.W.S; use FCR31's four rounding modes.
        double rounded = 0.0;
        switch (fcr31_ & 3U) {
        case 0: { // nearest, ties to even
            const double floor_value = std::floor(static_cast<double>(source));
            const double fraction = static_cast<double>(source) - floor_value;
            if (fraction < 0.5) rounded = floor_value;
            else if (fraction > 0.5) rounded = floor_value + 1.0;
            else rounded = std::fmod(std::fabs(floor_value), 2.0) == 0.0
                ? floor_value : floor_value + 1.0;
            break;
        }
        case 1: rounded = std::trunc(static_cast<double>(source)); break;
        case 2: rounded = std::ceil(static_cast<double>(source)); break;
        default: rounded = std::floor(static_cast<double>(source)); break;
        }
        std::int32_t integer = std::numeric_limits<std::int32_t>::min();
        if (std::isfinite(source) &&
            rounded <= static_cast<double>(std::numeric_limits<std::int32_t>::max()) &&
            rounded >= static_cast<double>(std::numeric_limits<std::int32_t>::min())) {
            integer = static_cast<std::int32_t>(rounded);
            if (rounded != static_cast<double>(source) &&
                record_fpu_conditions(1U << 12U))
                return EeStepStatus::ExceptionRaised;
        } else if (record_fpu_conditions(1U << 16U)) {
            return EeStepStatus::ExceptionRaised;
        }
        fpr_[fd] = static_cast<std::uint32_t>(integer);
        return EeStepStatus::Executed;
    }
    case 0x28: result = std::fmax(source, target); break; // MAX.S
    case 0x29: result = std::fmin(source, target); break; // MIN.S
    default:
        if (function >= 0x30U) { // C.F, C.EQ, C.LT, C.LE
            bool condition = false;
            switch (function & 0x0FU) {
            case 0x0: condition = false; break;
            case 0x2: condition = source == target; break;
            case 0x4: condition = source < target; break;
            case 0x6: condition = source <= target; break;
            default:
                raise_exception(EeExceptionCode::ReservedInstruction, instruction_pc, in_delay_slot);
                return EeStepStatus::ExceptionRaised;
            }
            if (condition)
                fcr31_ |= 1U << 23U;
            else
                fcr31_ &= ~(1U << 23U);
            return EeStepStatus::Executed;
        }
        raise_exception(EeExceptionCode::ReservedInstruction, instruction_pc, in_delay_slot);
        return EeStepStatus::ExceptionRaised;
    }

    if (!operation_causes_recorded &&
        record_fpu_conditions(arithmetic_causes(result, source, target)))
        return EeStepStatus::ExceptionRaised;
    fpr_[fd] = std::bit_cast<std::uint32_t>(result);
    return EeStepStatus::Executed;
}

EeStepStatus EeCpu::execute_mmi(std::uint32_t instruction) noexcept {
    const std::uint32_t rs = kRs(instruction);
    const std::uint32_t rt = kRt(instruction);
    const std::uint32_t rd = kRd(instruction);
    const std::uint32_t outer = kFn(instruction);
    const std::uint32_t sub = kSa(instruction);
    const U128 a = gpr_[rs];
    const U128 b = gpr_[rt];
    U128 result{};

    const auto put64 = [](U128& value, unsigned int lane, std::uint64_t word) {
        if (lane == 0U) value.lo = word;
        else value.hi = word;
    };
    const auto lane_s32 = [](U128 value, unsigned int lane) {
        return static_cast<std::int32_t>(lane32(value, lane));
    };
    const auto lane_s16 = [](U128 value, unsigned int lane) {
        return static_cast<std::int16_t>(lane16(value, lane));
    };
    const auto lane_s8 = [](U128 value, unsigned int lane) {
        return static_cast<std::int8_t>(lane8(value, lane));
    };
    const auto signed_div32 = [](std::int32_t lhs, std::int32_t rhs,
                                 std::uint64_t& quotient, std::uint64_t& remainder) {
        if (rhs == 0) {
            quotient = sign_extend32(lhs < 0 ? 1U : 0xFFFFFFFFU);
            remainder = sign_extend32(static_cast<std::uint32_t>(lhs));
        } else if (lhs == std::numeric_limits<std::int32_t>::min() && rhs == -1) {
            quotient = sign_extend32(0x80000000U);
            remainder = 0;
        } else {
            quotient = sign_extend32(static_cast<std::uint32_t>(lhs / rhs));
            remainder = sign_extend32(static_cast<std::uint32_t>(lhs % rhs));
        }
    };
    const auto unsigned_div32 = [](std::uint32_t lhs, std::uint32_t rhs,
                                   std::uint64_t& quotient, std::uint64_t& remainder) {
        if (rhs == 0U) {
            quotient = 0xFFFFFFFFFFFFFFFFULL;
            remainder = sign_extend32(lhs);
        } else {
            quotient = sign_extend32(lhs / rhs);
            remainder = sign_extend32(lhs % rhs);
        }
    };
    const auto update_pair_maddw = [&](bool subtract) {
        for (unsigned int pair = 0; pair < 2U; ++pair) {
            const unsigned int source_lane = pair * 2U;
            const std::int64_t product =
                static_cast<std::int64_t>(lane_s32(a, source_lane)) *
                static_cast<std::int64_t>(lane_s32(b, source_lane));
            const std::uint64_t hi_bits =
                static_cast<std::uint64_t>(lane32(hi_, source_lane)) << 32U;
            std::uint64_t combined_bits = hi_bits;
            if (subtract)
                combined_bits -= static_cast<std::uint64_t>(product);
            else
                combined_bits += static_cast<std::uint64_t>(product);

            std::int64_t combined = std::bit_cast<std::int64_t>(combined_bits);
            if (!subtract && source_lane == 0U) {
                const std::uint32_t rt_word = lane32(b, source_lane);
                if (((rt_word & 0x7FFFFFFFU) == 0U ||
                     (rt_word & 0x7FFFFFFFU) == 0x7FFFFFFFU) &&
                    lane32(a, source_lane) != rt_word) {
                    combined_bits += 0x70000000ULL;
                    combined = std::bit_cast<std::int64_t>(combined_bits);
                }
            }
            const std::int32_t high_result =
                static_cast<std::int32_t>(combined / 4294967295LL);
            const std::uint32_t low_result = subtract
                ? lane32(lo_, source_lane) - static_cast<std::uint32_t>(product)
                : lane32(lo_, source_lane) + static_cast<std::uint32_t>(product);
            put64(lo_, pair, sign_extend32(low_result));
            put64(hi_, pair, sign_extend32(static_cast<std::uint32_t>(high_result)));
            put32(result, pair * 2U, lane32(lo_, pair * 2U));
            put32(result, pair * 2U + 1U, lane32(hi_, pair * 2U));
        }
    };
    const auto update_pair_madduw = [&]() {
        for (unsigned int pair = 0; pair < 2U; ++pair) {
            const unsigned int source_lane = pair * 2U;
            const std::uint64_t accumulator =
                (static_cast<std::uint64_t>(lane32(hi_, source_lane)) << 32U) |
                lane32(lo_, source_lane);
            const std::uint64_t product =
                static_cast<std::uint64_t>(lane32(a, source_lane)) *
                static_cast<std::uint64_t>(lane32(b, source_lane));
            const std::uint64_t sum = accumulator + product;
            put64(lo_, pair, sign_extend32(static_cast<std::uint32_t>(sum)));
            put64(hi_, pair, sign_extend32(static_cast<std::uint32_t>(sum >> 32U)));
            put64(result, pair, sum);
        }
    };
    const auto update_halfword_accumulator = [&](bool subtract) {
        for (unsigned int lane = 0; lane < 8U; ++lane) {
            const std::int32_t product =
                static_cast<std::int32_t>(lane_s16(a, lane)) *
                static_cast<std::int32_t>(lane_s16(b, lane));
            const unsigned int word_lane = (lane & 1U) + (lane >= 4U ? 2U : 0U);
            U128& accumulator = ((lane < 2U) || (lane >= 4U && lane < 6U)) ? lo_ : hi_;
            const std::uint32_t previous = lane32(accumulator, word_lane);
            put32(accumulator, word_lane, subtract
                ? previous - static_cast<std::uint32_t>(product)
                : previous + static_cast<std::uint32_t>(product));
        }
        put32(result, 0U, lane32(lo_, 0U));
        put32(result, 1U, lane32(hi_, 0U));
        put32(result, 2U, lane32(lo_, 2U));
        put32(result, 3U, lane32(hi_, 2U));
    };

    // Primary MMI functions which are not sub-tables.
    if (outer == 0x04U) { // PLZCW
        put32(result, 0U, leading_sign_count(lane32(a, 0U)));
        put32(result, 1U, leading_sign_count(lane32(a, 1U)));
        write_reg128(rd, result);
        return EeStepStatus::Executed;
    }
    if (outer == 0x00U || outer == 0x01U ||
        outer == 0x20U || outer == 0x21U) { // MADD/MADDU and MADD1/MADDU1
        const bool upper_bank = outer >= 0x20U;
        const bool unsigned_multiply = (outer & 1U) != 0U;
        const std::uint64_t hi_value = upper_bank ? hi_.hi : hi_.lo;
        const std::uint64_t lo_value = upper_bank ? lo_.hi : lo_.lo;
        const std::uint64_t accumulator =
            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(hi_value)) << 32U) |
            static_cast<std::uint32_t>(lo_value);
        const std::uint64_t product = unsigned_multiply
            ? static_cast<std::uint64_t>(static_cast<std::uint32_t>(a.lo)) *
              static_cast<std::uint64_t>(static_cast<std::uint32_t>(b.lo))
            : static_cast<std::uint64_t>(
              static_cast<std::int64_t>(static_cast<std::int32_t>(a.lo)) *
              static_cast<std::int64_t>(static_cast<std::int32_t>(b.lo)));
        const std::uint64_t sum = accumulator + product;
        const std::uint64_t new_lo = sign_extend32(static_cast<std::uint32_t>(sum));
        const std::uint64_t new_hi = sign_extend32(static_cast<std::uint32_t>(sum >> 32U));
        if (upper_bank) {
            lo_.hi = new_lo;
            hi_.hi = new_hi;
        } else {
            lo_.lo = new_lo;
            hi_.lo = new_hi;
        }
        write_reg64(rd, new_lo);
        return EeStepStatus::Executed;
    }
    if (outer == 0x10U || outer == 0x12U) { // MFHI1 / MFLO1
        write_reg64(rd, outer == 0x10U ? hi_.hi : lo_.hi);
        return EeStepStatus::Executed;
    }
    if (outer == 0x11U || outer == 0x13U) { // MTHI1 / MTLO1
        if (outer == 0x11U) hi_.hi = gpr_[rs].lo;
        else lo_.hi = gpr_[rs].lo;
        return EeStepStatus::Executed;
    }
    if (outer == 0x18U || outer == 0x19U ||
        outer == 0x1AU || outer == 0x1BU) { // MULT1/MULTU1/DIV1/DIVU1
        std::uint64_t& hi = hi_.hi;
        std::uint64_t& lo = lo_.hi;
        if (outer == 0x18U || outer == 0x19U) {
            const std::uint64_t product = outer == 0x18U
                ? static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(static_cast<std::int32_t>(a.lo)) *
                    static_cast<std::int64_t>(static_cast<std::int32_t>(b.lo)))
                : static_cast<std::uint64_t>(static_cast<std::uint32_t>(a.lo)) *
                  static_cast<std::uint64_t>(static_cast<std::uint32_t>(b.lo));
            lo = sign_extend32(static_cast<std::uint32_t>(product));
            hi = sign_extend32(static_cast<std::uint32_t>(product >> 32U));
        } else if (outer == 0x1AU) {
            signed_div32(static_cast<std::int32_t>(a.lo), static_cast<std::int32_t>(b.lo), lo, hi);
        } else {
            unsigned_div32(static_cast<std::uint32_t>(a.lo), static_cast<std::uint32_t>(b.lo), lo, hi);
        }
        if (rd != 0U && (outer == 0x18U || outer == 0x19U)) write_reg64(rd, lo);
        return EeStepStatus::Executed;
    }

    // MMI0: packed word, halfword and byte arithmetic/logic.
    if (outer == 0x08U) {
        switch (sub) {
        case 0: // PADDW
            for (unsigned i = 0; i < 4; ++i) put32(result, i, lane32(a, i) + lane32(b, i));
            break;
        case 1: // PSUBW
            for (unsigned i = 0; i < 4; ++i) put32(result, i, lane32(a, i) - lane32(b, i));
            break;
        case 2: // PCGTW
            for (unsigned i = 0; i < 4; ++i)
                put32(result, i, lane_s32(a, i) > lane_s32(b, i) ? 0xFFFFFFFFU : 0U);
            break;
        case 3: // PMAXW
            for (unsigned i = 0; i < 4; ++i)
                put32(result, i, lane_s32(a, i) > lane_s32(b, i) ? lane32(a, i) : lane32(b, i));
            break;
        case 4: // PADDH
            for (unsigned i = 0; i < 8; ++i) put16(result, i, static_cast<std::uint16_t>(lane16(a, i) + lane16(b, i)));
            break;
        case 5: // PSUBH
            for (unsigned i = 0; i < 8; ++i) put16(result, i, static_cast<std::uint16_t>(lane16(a, i) - lane16(b, i)));
            break;
        case 6: // PCGTH
            for (unsigned i = 0; i < 8; ++i) put16(result, i, lane_s16(a, i) > lane_s16(b, i) ? 0xFFFFU : 0U);
            break;
        case 7: // PMAXH
            for (unsigned i = 0; i < 8; ++i) put16(result, i, lane_s16(a, i) > lane_s16(b, i) ? lane16(a, i) : lane16(b, i));
            break;
        case 8: // PADDB
            for (unsigned i = 0; i < 16; ++i) put8(result, i, static_cast<std::uint8_t>(lane8(a, i) + lane8(b, i)));
            break;
        case 9: // PSUBB
            for (unsigned i = 0; i < 16; ++i) put8(result, i, static_cast<std::uint8_t>(lane8(a, i) - lane8(b, i)));
            break;
        case 10: // PCGTB
            for (unsigned i = 0; i < 16; ++i) put8(result, i, lane_s8(a, i) > lane_s8(b, i) ? 0xFFU : 0U);
            break;
        case 16: // PADDSW
            for (unsigned i = 0; i < 4; ++i) put32(result, i, clamp_s32(static_cast<std::int64_t>(lane_s32(a, i)) + lane_s32(b, i)));
            break;
        case 17: // PSUBSW
            for (unsigned i = 0; i < 4; ++i) put32(result, i, clamp_s32(static_cast<std::int64_t>(lane_s32(a, i)) - lane_s32(b, i)));
            break;
        case 18: // PEXTLW
            for (unsigned i = 0; i < 2; ++i) {
                put32(result, i * 2U, lane32(b, i));
                put32(result, i * 2U + 1U, lane32(a, i));
            }
            break;
        case 19: // PPACW
            put32(result, 0U, lane32(b, 0U)); put32(result, 1U, lane32(b, 2U));
            put32(result, 2U, lane32(a, 0U)); put32(result, 3U, lane32(a, 2U));
            break;
        case 20: // PADDSH
            for (unsigned i = 0; i < 8; ++i) put16(result, i, clamp_s16(static_cast<std::int32_t>(lane_s16(a, i)) + lane_s16(b, i)));
            break;
        case 21: // PSUBSH
            for (unsigned i = 0; i < 8; ++i) put16(result, i, clamp_s16(static_cast<std::int32_t>(lane_s16(a, i)) - lane_s16(b, i)));
            break;
        case 22: // PEXTLH
            for (unsigned i = 0; i < 4; ++i) {
                put16(result, i * 2U, lane16(b, i));
                put16(result, i * 2U + 1U, lane16(a, i));
            }
            break;
        case 23: // PPACH
            for (unsigned i = 0; i < 4; ++i) {
                put16(result, i, lane16(b, i * 2U));
                put16(result, i + 4U, lane16(a, i * 2U));
            }
            break;
        case 24: // PADDSB
            for (unsigned i = 0; i < 16; ++i) put8(result, i, clamp_s8(static_cast<std::int16_t>(lane_s8(a, i)) + lane_s8(b, i)));
            break;
        case 25: // PSUBSB
            for (unsigned i = 0; i < 16; ++i) put8(result, i, clamp_s8(static_cast<std::int16_t>(lane_s8(a, i)) - lane_s8(b, i)));
            break;
        case 26: // PEXTLB
            for (unsigned i = 0; i < 8; ++i) {
                put8(result, i * 2U, lane8(b, i));
                put8(result, i * 2U + 1U, lane8(a, i));
            }
            break;
        case 27: // PPACB
            for (unsigned i = 0; i < 8; ++i) {
                put8(result, i, lane8(b, i * 2U));
                put8(result, i + 8U, lane8(a, i * 2U));
            }
            break;
        case 30: // PEXT5
            for (unsigned i = 0; i < 4; ++i) {
                const std::uint32_t v = lane32(b, i);
                put32(result, i, ((v & 0x0000001FU) << 3U) |
                                  ((v & 0x000003E0U) << 6U) |
                                  ((v & 0x00007C00U) << 9U) |
                                  ((v & 0x00008000U) << 16U));
            }
            break;
        case 31: // PPAC5
            for (unsigned i = 0; i < 4; ++i) {
                const std::uint32_t v = lane32(b, i);
                put32(result, i, ((v >> 3U) & 0x1FU) |
                                  ((v >> 6U) & 0x3E0U) |
                                  ((v >> 9U) & 0x7C00U) |
                                  ((v >> 16U) & 0x8000U));
            }
            break;
        default:
            return EeStepStatus::UnsupportedInstruction;
        }
        write_reg128(rd, result);
        return EeStepStatus::Executed;
    }

    // MMI1: absolute, equality/min, unsigned saturating and byte/halfword extracts.
    if (outer == 0x28U) {
        switch (sub) {
        case 1: // PABSW
            for (unsigned i = 0; i < 4; ++i) {
                const std::int32_t v = lane_s32(b, i);
                put32(result, i, v == std::numeric_limits<std::int32_t>::min()
                    ? 0x7FFFFFFFU : static_cast<std::uint32_t>(v < 0 ? -v : v));
            }
            break;
        case 2: // PCEQW
            for (unsigned i = 0; i < 4; ++i) put32(result, i, lane32(a, i) == lane32(b, i) ? 0xFFFFFFFFU : 0U);
            break;
        case 3: // PMINW
            for (unsigned i = 0; i < 4; ++i) put32(result, i, lane_s32(a, i) < lane_s32(b, i) ? lane32(a, i) : lane32(b, i));
            break;
        case 4: // PADSBH: subtract lanes 0..3, add lanes 4..7.
            for (unsigned i = 0; i < 8; ++i) put16(result, i, i < 4U
                ? static_cast<std::uint16_t>(lane16(a, i) - lane16(b, i))
                : static_cast<std::uint16_t>(lane16(a, i) + lane16(b, i)));
            break;
        case 5: // PABSH
            for (unsigned i = 0; i < 8; ++i) {
                const std::int16_t v = lane_s16(b, i);
                put16(result, i, v == std::numeric_limits<std::int16_t>::min()
                    ? 0x7FFFU : static_cast<std::uint16_t>(v < 0 ? -v : v));
            }
            break;
        case 6: // PCEQH
            for (unsigned i = 0; i < 8; ++i) put16(result, i, lane16(a, i) == lane16(b, i) ? 0xFFFFU : 0U);
            break;
        case 7: // PMINH
            for (unsigned i = 0; i < 8; ++i) put16(result, i, lane_s16(a, i) < lane_s16(b, i) ? lane16(a, i) : lane16(b, i));
            break;
        case 10: // PCEQB
            for (unsigned i = 0; i < 16; ++i) put8(result, i, lane8(a, i) == lane8(b, i) ? 0xFFU : 0U);
            break;
        case 16: // PADDUW
            for (unsigned i = 0; i < 4; ++i) {
                const std::uint64_t sum = static_cast<std::uint64_t>(lane32(a, i)) + lane32(b, i);
                put32(result, i, static_cast<std::uint32_t>(std::min<std::uint64_t>(sum, 0xFFFFFFFFULL)));
            }
            break;
        case 17: // PSUBUW
            for (unsigned i = 0; i < 4; ++i) put32(result, i, lane32(a, i) > lane32(b, i) ? lane32(a, i) - lane32(b, i) : 0U);
            break;
        case 18: // PEXTUW
            put32(result, 0U, lane32(b, 2U)); put32(result, 1U, lane32(a, 2U));
            put32(result, 2U, lane32(b, 3U)); put32(result, 3U, lane32(a, 3U));
            break;
        case 20: // PADDUH
            for (unsigned i = 0; i < 8; ++i) {
                const std::uint32_t sum = static_cast<std::uint32_t>(lane16(a, i)) + lane16(b, i);
                put16(result, i, static_cast<std::uint16_t>(std::min<std::uint32_t>(sum, 0xFFFFU)));
            }
            break;
        case 21: // PSUBUH
            for (unsigned i = 0; i < 8; ++i) put16(result, i, lane16(a, i) > lane16(b, i) ? static_cast<std::uint16_t>(lane16(a, i) - lane16(b, i)) : 0U);
            break;
        case 22: // PEXTUH
            for (unsigned i = 0; i < 4; ++i) {
                put16(result, i * 2U, lane16(b, i + 4U));
                put16(result, i * 2U + 1U, lane16(a, i + 4U));
            }
            break;
        case 24: // PADDUB
            for (unsigned i = 0; i < 16; ++i) {
                const std::uint16_t sum = static_cast<std::uint16_t>(lane8(a, i)) + lane8(b, i);
                put8(result, i, static_cast<std::uint8_t>(std::min<std::uint16_t>(sum, 0xFFU)));
            }
            break;
        case 25: // PSUBUB
            for (unsigned i = 0; i < 16; ++i) put8(result, i, lane8(a, i) > lane8(b, i) ? static_cast<std::uint8_t>(lane8(a, i) - lane8(b, i)) : 0U);
            break;
        case 26: // PEXTUB
            for (unsigned i = 0; i < 8; ++i) {
                put8(result, i * 2U, lane8(b, i + 8U));
                put8(result, i * 2U + 1U, lane8(a, i + 8U));
            }
            break;
        case 27: { // QFSRV, concatenate Rs:Rt then shift right by SA bytes.
            const unsigned shift = (sa_ & 0xFU) * 8U;
            if (shift == 0U) {
                result = b;
            } else if (shift < 64U) {
                result.lo = (b.lo >> shift) | (b.hi << (64U - shift));
                result.hi = (b.hi >> shift) | (a.lo << (64U - shift));
            } else {
                const unsigned upper_shift = shift - 64U;
                result.lo = b.hi >> upper_shift;
                result.hi = a.lo >> upper_shift;
                if (shift != 64U) {
                    result.lo |= a.lo << (128U - shift);
                    result.hi |= a.hi << (128U - shift);
                }
            }
            break;
        }
        default:
            return EeStepStatus::UnsupportedInstruction;
        }
        write_reg128(rd, result);
        return EeStepStatus::Executed;
    }

    // MMI2: accumulators, packed word shifts, halfword multiply and shuffles.
    if (outer == 0x09U) {
        switch (sub) {
        case 0: // PMADDW
            update_pair_maddw(false);
            break;
        case 2: // PSLLVW: the EE writes sign-extended 32-bit results to the two 64-bit lanes.
            result.lo = sign_extend32(lane32(b, 0U) << (lane32(a, 0U) & 31U));
            result.hi = sign_extend32(lane32(b, 2U) << (lane32(a, 2U) & 31U));
            break;
        case 3: // PSRLVW
            result.lo = sign_extend32(lane32(b, 0U) >> (lane32(a, 0U) & 31U));
            result.hi = sign_extend32(lane32(b, 2U) >> (lane32(a, 2U) & 31U));
            break;
        case 4: // PMSUBW
            update_pair_maddw(true);
            break;
        case 8: // PMFHI
            result = hi_;
            break;
        case 9: // PMFLO
            result = lo_;
            break;
        case 10: // PINTH
            for (unsigned i = 0; i < 4; ++i) {
                put16(result, i * 2U, lane16(b, i));
                put16(result, i * 2U + 1U, lane16(a, i + 4U));
            }
            break;
        case 12: // PMULTW
        case 28: // PMULTH
            if (sub == 12U) {
                for (unsigned pair = 0; pair < 2U; ++pair) {
                    const unsigned source_lane = pair * 2U;
                    const std::int64_t product =
                        static_cast<std::int64_t>(lane_s32(a, source_lane)) *
                        static_cast<std::int64_t>(lane_s32(b, source_lane));
                    put64(lo_, pair, sign_extend32(static_cast<std::uint32_t>(product)));
                    put64(hi_, pair, sign_extend32(static_cast<std::uint32_t>(static_cast<std::uint64_t>(product) >> 32U)));
                    put64(result, pair, static_cast<std::uint64_t>(product));
                }
            } else {
                for (unsigned i = 0; i < 8; ++i) {
                    const std::int32_t product =
                        static_cast<std::int32_t>(lane_s16(a, i)) * lane_s16(b, i);
                    U128& accumulator = ((i < 2U) || (i >= 4U && i < 6U)) ? lo_ : hi_;
                    const unsigned word_lane = (i < 4U) ? i % 2U : (i - 4U) % 2U + 2U;
                    put32(accumulator, word_lane, static_cast<std::uint32_t>(product));
                }
                put32(result, 0U, lane32(lo_, 0U));
                put32(result, 1U, lane32(hi_, 0U));
                put32(result, 2U, lane32(lo_, 2U));
                put32(result, 3U, lane32(hi_, 2U));
            }
            break;
        case 13: // PDIVW: divide signed word pairs (lanes 0 and 2).
            for (unsigned pair = 0; pair < 2U; ++pair) {
                const unsigned source_lane = pair * 2U;
                std::uint64_t quotient = 0, remainder = 0;
                signed_div32(lane_s32(a, source_lane), lane_s32(b, source_lane), quotient, remainder);
                put64(lo_, pair, quotient);
                put64(hi_, pair, remainder);
            }
            break;
        case 14: // PCPYLD
            result = {b.lo, a.lo};
            break;
        case 16: // PMADDH
            update_halfword_accumulator(false);
            break;
        case 17: { // PHMADH
            for (unsigned pair = 0; pair < 4U; ++pair) {
                const unsigned half = pair * 2U;
                const std::int32_t first =
                    static_cast<std::int32_t>(lane_s16(a, half + 1U)) * lane_s16(b, half + 1U);
                const std::int32_t sum = first +
                    static_cast<std::int32_t>(lane_s16(a, half)) * lane_s16(b, half);
                U128& accumulator = (pair & 1U) == 0U ? lo_ : hi_;
                const unsigned word = pair < 2U ? 0U : 2U;
                put32(accumulator, word, static_cast<std::uint32_t>(sum));
                put32(accumulator, word + 1U, static_cast<std::uint32_t>(first));
            }
            put32(result, 0U, lane32(lo_, 0U));
            put32(result, 1U, lane32(hi_, 0U));
            put32(result, 2U, lane32(lo_, 2U));
            put32(result, 3U, lane32(hi_, 2U));
            break;
        }
        case 18: // PAND
            result = {a.lo & b.lo, a.hi & b.hi};
            break;
        case 19: // PXOR
            result = {a.lo ^ b.lo, a.hi ^ b.hi};
            break;
        case 20: // PMSUBH
            update_halfword_accumulator(true);
            break;
        case 21: { // PHMSBH: difference in even lanes, complement of odd products in odd lanes.
            for (unsigned pair = 0; pair < 4U; ++pair) {
                const unsigned half = pair * 2U;
                const std::int32_t first =
                    static_cast<std::int32_t>(lane_s16(a, half + 1U)) * lane_s16(b, half + 1U);
                const std::int32_t difference = first -
                    static_cast<std::int32_t>(lane_s16(a, half)) * lane_s16(b, half);
                U128& accumulator = (pair & 1U) == 0U ? lo_ : hi_;
                const unsigned word = pair < 2U ? 0U : 2U;
                put32(accumulator, word, static_cast<std::uint32_t>(difference));
                put32(accumulator, word + 1U, ~static_cast<std::uint32_t>(first));
            }
            put32(result, 0U, lane32(lo_, 0U));
            put32(result, 1U, lane32(hi_, 0U));
            put32(result, 2U, lane32(lo_, 2U));
            put32(result, 3U, lane32(hi_, 2U));
            break;
        }
        case 26: // PEXEH
            for (unsigned i = 0; i < 8; ++i) {
                const unsigned source = (i / 4U) * 4U + ((i % 4U) == 0U ? 2U :
                    (i % 4U) == 1U ? 1U : (i % 4U) == 2U ? 0U : 3U);
                put16(result, i, lane16(b, source));
            }
            break;
        case 27: // PREVH
            for (unsigned i = 0; i < 8; ++i) put16(result, i, lane16(b, (i / 4U) * 4U + (3U - (i % 4U))));
            break;
        case 29: { // PDIVBW: four signed word lanes divided by Rt halfword lane zero.
            const std::int16_t divisor = lane_s16(b, 0U);
            for (unsigned i = 0; i < 4; ++i) {
                const std::int32_t dividend = lane_s32(a, i);
                std::int32_t quotient = 0, remainder = 0;
                if (static_cast<std::uint32_t>(dividend) == 0x80000000U &&
                    static_cast<std::uint16_t>(divisor) == 0xFFFFU) {
                    quotient = std::numeric_limits<std::int32_t>::min();
                } else if (divisor != 0) {
                    quotient = dividend / divisor;
                    remainder = dividend % divisor;
                } else {
                    quotient = dividend < 0 ? 1 : -1;
                    remainder = dividend;
                }
                put32(lo_, i, static_cast<std::uint32_t>(quotient));
                put32(hi_, i, static_cast<std::uint32_t>(remainder));
            }
            break;
        }
        case 30: // PEXEW
            put32(result, 0U, lane32(b, 2U)); put32(result, 1U, lane32(b, 1U));
            put32(result, 2U, lane32(b, 0U)); put32(result, 3U, lane32(b, 3U));
            break;
        case 31: // PROT3W
            put32(result, 0U, lane32(b, 1U)); put32(result, 1U, lane32(b, 2U));
            put32(result, 2U, lane32(b, 0U)); put32(result, 3U, lane32(b, 3U));
            break;
        default:
            return EeStepStatus::UnsupportedInstruction;
        }
        if (sub != 13U && sub != 29U) write_reg128(rd, result); // PDIVW/PDIVBW do not write rd.
        return EeStepStatus::Executed;
    }

    // MMI3: unsigned word multiply/divide and remaining shuffle operations.
    if (outer == 0x29U) {
        switch (sub) {
        case 0: // PMADDUW
            update_pair_madduw();
            break;
        case 3: // PSRAVW
            result.lo = sign_extend32(static_cast<std::uint32_t>(lane_s32(b, 0U) >> (lane32(a, 0U) & 31U)));
            result.hi = sign_extend32(static_cast<std::uint32_t>(lane_s32(b, 2U) >> (lane32(a, 2U) & 31U)));
            break;
        case 8: // PMTHI
            hi_ = a;
            return EeStepStatus::Executed;
        case 9: // PMTLO
            lo_ = a;
            return EeStepStatus::Executed;
        case 10: // PINTEH
            for (unsigned i = 0; i < 4; ++i) {
                put16(result, i * 2U, lane16(b, i * 2U));
                put16(result, i * 2U + 1U, lane16(a, i * 2U));
            }
            break;
        case 12: // PMULTUW
            for (unsigned pair = 0; pair < 2U; ++pair) {
                const unsigned source_lane = pair * 2U;
                const std::uint64_t product =
                    static_cast<std::uint64_t>(lane32(a, source_lane)) *
                    static_cast<std::uint64_t>(lane32(b, source_lane));
                put64(lo_, pair, sign_extend32(static_cast<std::uint32_t>(product)));
                put64(hi_, pair, sign_extend32(static_cast<std::uint32_t>(product >> 32U)));
                put64(result, pair, product);
            }
            break;
        case 13: // PDIVUW
            for (unsigned pair = 0; pair < 2U; ++pair) {
                const unsigned source_lane = pair * 2U;
                std::uint64_t quotient = 0, remainder = 0;
                unsigned_div32(lane32(a, source_lane), lane32(b, source_lane), quotient, remainder);
                put64(lo_, pair, quotient);
                put64(hi_, pair, remainder);
            }
            break;
        case 14: // PCPYUD
            result = {a.hi, b.hi};
            break;
        case 18: // POR
            result = {a.lo | b.lo, a.hi | b.hi};
            break;
        case 19: // PNOR
            result = {~(a.lo | b.lo), ~(a.hi | b.hi)};
            break;
        case 26: // PEXCH
            for (unsigned i = 0; i < 8; ++i) {
                const unsigned source = (i == 1U || i == 5U) ? i + 1U :
                                        (i == 2U || i == 6U) ? i - 1U : i;
                put16(result, i, lane16(b, source));
            }
            break;
        case 27: // PCPYH: repeat Rt halfword 0 in low 64, halfword 4 in high 64.
            for (unsigned i = 0; i < 4; ++i) {
                put16(result, i, lane16(b, 0U));
                put16(result, i + 4U, lane16(b, 4U));
            }
            break;
        case 30: // PEXCW
            put32(result, 0U, lane32(b, 0U)); put32(result, 1U, lane32(b, 2U));
            put32(result, 2U, lane32(b, 1U)); put32(result, 3U, lane32(b, 3U));
            break;
        default:
            return EeStepStatus::UnsupportedInstruction;
        }
        if (sub != 13U) write_reg128(rd, result); // PDIVUW does not write rd.
        return EeStepStatus::Executed;
    }

    // HI/LO packed transfer and immediate packed shifts.
    if (outer == 0x30U) { // PMFHL
        switch (sub) {
        case 0: // LW
            put32(result, 0U, lane32(lo_, 0U)); put32(result, 1U, lane32(hi_, 0U));
            put32(result, 2U, lane32(lo_, 2U)); put32(result, 3U, lane32(hi_, 2U));
            break;
        case 1: // UW
            put32(result, 0U, lane32(lo_, 1U)); put32(result, 1U, lane32(hi_, 1U));
            put32(result, 2U, lane32(lo_, 3U)); put32(result, 3U, lane32(hi_, 3U));
            break;
        case 2: { // SLW: clamp signed 64-bit HI:LO words into signed 32-bit values.
            const std::uint64_t raw0 = (static_cast<std::uint64_t>(lane32(hi_, 0U)) << 32U) | lane32(lo_, 0U);
            const std::uint64_t raw1 = (static_cast<std::uint64_t>(lane32(hi_, 2U)) << 32U) | lane32(lo_, 2U);
            const std::int64_t value0 = std::bit_cast<std::int64_t>(raw0);
            const std::int64_t value1 = std::bit_cast<std::int64_t>(raw1);
            const std::int32_t clamp0 = value0 > std::numeric_limits<std::int32_t>::max()
                ? std::numeric_limits<std::int32_t>::max()
                : value0 < std::numeric_limits<std::int32_t>::min()
                    ? std::numeric_limits<std::int32_t>::min() : lane_s32(lo_, 0U);
            const std::int32_t clamp1 = value1 > std::numeric_limits<std::int32_t>::max()
                ? std::numeric_limits<std::int32_t>::max()
                : value1 < std::numeric_limits<std::int32_t>::min()
                    ? std::numeric_limits<std::int32_t>::min() : lane_s32(lo_, 2U);
            result.lo = sign_extend32(static_cast<std::uint32_t>(clamp0));
            result.hi = sign_extend32(static_cast<std::uint32_t>(clamp1));
            break;
        }
        case 3: // LH
            put16(result, 0U, lane16(lo_, 0U)); put16(result, 1U, lane16(lo_, 2U));
            put16(result, 2U, lane16(hi_, 0U)); put16(result, 3U, lane16(hi_, 2U));
            put16(result, 4U, lane16(lo_, 4U)); put16(result, 5U, lane16(lo_, 6U));
            put16(result, 6U, lane16(hi_, 4U)); put16(result, 7U, lane16(hi_, 6U));
            break;
        case 4: // SH
            put16(result, 0U, clamp_s16(lane_s32(lo_, 0U)));
            put16(result, 1U, clamp_s16(lane_s32(lo_, 1U)));
            put16(result, 2U, clamp_s16(lane_s32(hi_, 0U)));
            put16(result, 3U, clamp_s16(lane_s32(hi_, 1U)));
            put16(result, 4U, clamp_s16(lane_s32(lo_, 2U)));
            put16(result, 5U, clamp_s16(lane_s32(lo_, 3U)));
            put16(result, 6U, clamp_s16(lane_s32(hi_, 2U)));
            put16(result, 7U, clamp_s16(lane_s32(hi_, 3U)));
            break;
        default:
            return EeStepStatus::UnsupportedInstruction;
        }
        write_reg128(rd, result);
        return EeStepStatus::Executed;
    }
    if (outer == 0x31U) { // PMTHL
        if (sub != 0U) return EeStepStatus::UnsupportedInstruction;
        put32(lo_, 0U, lane32(a, 0U)); put32(hi_, 0U, lane32(a, 1U));
        put32(lo_, 2U, lane32(a, 2U)); put32(hi_, 2U, lane32(a, 3U));
        return EeStepStatus::Executed;
    }
    if (outer == 0x34U || outer == 0x36U || outer == 0x37U) {
        for (unsigned i = 0; i < 8U; ++i) {
            const unsigned shift = sub & 0xFU;
            const std::uint16_t value = lane16(b, i);
            if (outer == 0x34U) put16(result, i, static_cast<std::uint16_t>(value << shift));
            else if (outer == 0x36U) put16(result, i, static_cast<std::uint16_t>(value >> shift));
            else put16(result, i, static_cast<std::uint16_t>(lane_s16(b, i) >> shift));
        }
        write_reg128(rd, result);
        return EeStepStatus::Executed;
    }
    if (outer == 0x3CU || outer == 0x3EU || outer == 0x3FU) {
        for (unsigned i = 0; i < 4U; ++i) {
            const unsigned shift = sub & 0x1FU;
            const std::uint32_t value = lane32(b, i);
            if (outer == 0x3CU) put32(result, i, value << shift);
            else if (outer == 0x3EU) put32(result, i, value >> shift);
            else put32(result, i, static_cast<std::uint32_t>(lane_s32(b, i) >> shift));
        }
        write_reg128(rd, result);
        return EeStepStatus::Executed;
    }

    return EeStepStatus::UnsupportedInstruction;
}

EeStepStatus EeCpu::execute_memory(Ps2Memory& memory, std::uint32_t instruction,
                                   std::uint32_t instruction_pc, bool in_delay_slot) noexcept {
    const std::uint32_t opcode = kOp(instruction);
    const std::uint32_t base = kRs(instruction);
    const std::uint32_t target = kRt(instruction);
    const std::uint32_t virtual_address = static_cast<std::uint32_t>(gpr_[base].lo +
        static_cast<std::uint64_t>(static_cast<std::int64_t>(kSImm(instruction))));
    const bool is_store = opcode == 0x1FU || opcode == 0x28U || opcode == 0x29U ||
        opcode == 0x2AU || opcode == 0x2BU || opcode == 0x2CU || opcode == 0x2DU ||
        opcode == 0x2EU || opcode == 0x39U || opcode == 0x3EU || opcode == 0x3FU;
    std::uint32_t address = virtual_address;
    EeExceptionCode translation_failure = is_store ? EeExceptionCode::TlbStore : EeExceptionCode::TlbLoad;
    bool refill = false;
    if (!translate_address(virtual_address, is_store, address, translation_failure, refill)) {
        raise_translation_exception(translation_failure, virtual_address, instruction_pc, in_delay_slot, refill);
        return EeStepStatus::ExceptionRaised;
    }
    std::uint8_t byte = 0;
    std::uint16_t half = 0;
    std::uint32_t word = 0;
    std::uint64_t dword = 0;
    std::uint64_t high = 0;

    const auto load_fault = [&]() {
        raise_exception(EeExceptionCode::AddressLoad, instruction_pc, in_delay_slot, virtual_address);
        return EeStepStatus::ExceptionRaised;
    };
    const auto store_fault = [&]() {
        raise_exception(EeExceptionCode::AddressStore, instruction_pc, in_delay_slot, virtual_address);
        return EeStepStatus::ExceptionRaised;
    };

    switch (opcode) {
    case 0x1A: { // LDL
        const unsigned shift = address & 7U;
        if (!memory.read64(address & ~7U, dword)) return load_fault();
        const std::uint64_t mask = 0x00FFFFFFFFFFFFFFULL >> (shift * 8U);
        write_reg64(target, (gpr_[target].lo & mask) | (dword << (56U - shift * 8U)));
        return EeStepStatus::Executed;
    }
    case 0x1B: { // LDR
        const unsigned shift = address & 7U;
        if (!memory.read64(address & ~7U, dword)) return load_fault();
        const std::uint64_t mask = shift == 0U ? 0ULL : (0xFFFFFFFFFFFFFFFFULL << (64U - shift * 8U));
        write_reg64(target, (gpr_[target].lo & mask) | (dword >> (shift * 8U)));
        return EeStepStatus::Executed;
    }
    case 0x1E: // LQ; the EE silently aligns quadword addresses down.
        if (!memory.read128(address & ~0xFU, dword, high)) return load_fault();
        write_reg128(target, {dword, high});
        return EeStepStatus::Executed;
    case 0x1F: // SQ; the EE silently aligns quadword addresses down.
        if (!memory.write128(address & ~0xFU, gpr_[target].lo, gpr_[target].hi)) return store_fault();
        return EeStepStatus::Executed;
    case 0x20: // LB
    case 0x24: // LBU
        if (!memory.read8(address, byte)) return load_fault();
        write_reg64(target, opcode == 0x20U
            ? static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int8_t>(byte)))
            : byte);
        return EeStepStatus::Executed;
    case 0x21: // LH
    case 0x25: // LHU
        if (!memory.read16(address, half)) return load_fault();
        write_reg64(target, opcode == 0x21U
            ? static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int16_t>(half)))
            : half);
        return EeStepStatus::Executed;
    case 0x22: { // LWL
        const unsigned shift = address & 3U;
        if (!memory.read32(address & ~3U, word)) return load_fault();
        const std::uint32_t mask = 0x00FFFFFFU >> (shift * 8U);
        const std::uint32_t value = (static_cast<std::uint32_t>(gpr_[target].lo) & mask) |
                                    (word << (24U - shift * 8U));
        write_reg32_sign_extended(target, value);
        return EeStepStatus::Executed;
    }
    case 0x23: // LW
    case 0x27: // LWU
        if (!memory.read32(address, word)) return load_fault();
        write_reg64(target, opcode == 0x23U ? sign_extend32(word) : word);
        return EeStepStatus::Executed;
    case 0x26: { // LWR; for non-zero shifts the upper 32 bits of the low lane are preserved.
        const unsigned shift = address & 3U;
        if (!memory.read32(address & ~3U, word)) return load_fault();
        const std::uint32_t mask = shift == 0U ? 0U : (0xFFFFFFFFU << (32U - shift * 8U));
        const std::uint32_t value = (static_cast<std::uint32_t>(gpr_[target].lo) & mask) |
                                    (word >> (shift * 8U));
        if (shift == 0U) write_reg32_sign_extended(target, value);
        else write_reg64(target, (gpr_[target].lo & 0xFFFFFFFF00000000ULL) | value);
        return EeStepStatus::Executed;
    }
    case 0x28: // SB
        if (!memory.write8(address, static_cast<std::uint8_t>(gpr_[target].lo))) return store_fault();
        return EeStepStatus::Executed;
    case 0x29: // SH
        if (!memory.write16(address, static_cast<std::uint16_t>(gpr_[target].lo))) return store_fault();
        return EeStepStatus::Executed;
    case 0x2A: { // SWL
        const unsigned shift = address & 3U;
        const std::uint32_t aligned = address & ~3U;
        if (!memory.read32(aligned, word)) return store_fault();
        const std::uint32_t mask = 0xFFFFFF00U << (shift * 8U);
        const std::uint32_t value = (static_cast<std::uint32_t>(gpr_[target].lo) >> (24U - shift * 8U)) |
                                    (word & mask);
        if (!memory.write32(aligned, value)) return store_fault();
        return EeStepStatus::Executed;
    }
    case 0x2B: // SW
        if (!memory.write32(address, static_cast<std::uint32_t>(gpr_[target].lo))) return store_fault();
        return EeStepStatus::Executed;
    case 0x2C: { // SDL
        const unsigned shift = address & 7U;
        const std::uint32_t aligned = address & ~7U;
        if (!memory.read64(aligned, dword)) return store_fault();
        const std::uint64_t mask = 0xFFFFFFFFFFFFFF00ULL << (shift * 8U);
        const std::uint64_t value = (gpr_[target].lo >> (56U - shift * 8U)) | (dword & mask);
        if (!memory.write64(aligned, value)) return store_fault();
        return EeStepStatus::Executed;
    }
    case 0x2D: { // SDR
        const unsigned shift = address & 7U;
        const std::uint32_t aligned = address & ~7U;
        if (!memory.read64(aligned, dword)) return store_fault();
        const std::uint64_t mask = shift == 0U ? 0ULL : ((1ULL << (shift * 8U)) - 1ULL);
        const std::uint64_t value = (gpr_[target].lo << (shift * 8U)) | (dword & mask);
        if (!memory.write64(aligned, value)) return store_fault();
        return EeStepStatus::Executed;
    }
    case 0x2E: { // SWR
        const unsigned shift = address & 3U;
        const std::uint32_t aligned = address & ~3U;
        if (!memory.read32(aligned, word)) return store_fault();
        const std::uint32_t mask = shift == 0U ? 0U : ((1U << (shift * 8U)) - 1U);
        const std::uint32_t value = (static_cast<std::uint32_t>(gpr_[target].lo) << (shift * 8U)) |
                                    (word & mask);
        if (!memory.write32(aligned, value)) return store_fault();
        return EeStepStatus::Executed;
    }
    case 0x2F: // CACHE is not observable in this memory model.
    case 0x33: // PREF
        return EeStepStatus::Executed;
    case 0x31: // LWC1
        if (!coprocessor_usable(1U)) {
            raise_exception(EeExceptionCode::CoprocessorUnusable, instruction_pc, in_delay_slot);
            return EeStepStatus::ExceptionRaised;
        }
        if (!memory.read32(address, word)) return load_fault();
        fpr_[target] = word;
        return EeStepStatus::Executed;
    case 0x36: { // LQC2
        if (!coprocessor_usable(2U)) {
            raise_exception(EeExceptionCode::CoprocessorUnusable, instruction_pc, in_delay_slot);
            return EeStepStatus::ExceptionRaised;
        }
        if (!memory.read128(address & ~0xFU, dword, high)) return load_fault();
        vu0_.set_vf(target, {{static_cast<std::uint32_t>(dword),
                              static_cast<std::uint32_t>(dword >> 32U),
                              static_cast<std::uint32_t>(high),
                              static_cast<std::uint32_t>(high >> 32U)}});
        return EeStepStatus::Executed;
    }
    case 0x3E: { // SQC2
        if (!coprocessor_usable(2U)) {
            raise_exception(EeExceptionCode::CoprocessorUnusable, instruction_pc, in_delay_slot);
            return EeStepStatus::ExceptionRaised;
        }
        const VuVector& value = vu0_.vf(target);
        const std::uint64_t low = static_cast<std::uint64_t>(value.lane[0]) |
                                  (static_cast<std::uint64_t>(value.lane[1]) << 32U);
        const std::uint64_t upper = static_cast<std::uint64_t>(value.lane[2]) |
                                    (static_cast<std::uint64_t>(value.lane[3]) << 32U);
        if (!memory.write128(address & ~0xFU, low, upper)) return store_fault();
        return EeStepStatus::Executed;
    }
    case 0x37: // LD
        if (!memory.read64(address, dword)) return load_fault();
        write_reg64(target, dword);
        return EeStepStatus::Executed;
    case 0x39: // SWC1
        if (!coprocessor_usable(1U)) {
            raise_exception(EeExceptionCode::CoprocessorUnusable, instruction_pc, in_delay_slot);
            return EeStepStatus::ExceptionRaised;
        }
        if (!memory.write32(address, fpr_[target])) return store_fault();
        return EeStepStatus::Executed;
    case 0x3F: // SD
        if (!memory.write64(address, gpr_[target].lo)) return store_fault();
        return EeStepStatus::Executed;
    default:
        raise_exception(EeExceptionCode::ReservedInstruction, instruction_pc, in_delay_slot);
        return EeStepStatus::ExceptionRaised;
    }
}

EeStepStatus EeCpu::step(Ps2Memory& memory) noexcept {
    (void)service_dma(memory, 8U);
    service_graphics(32U);
    if (halted_)
        return EeStepStatus::Halted;

    if (interrupt_pending()) {
        raise_exception(EeExceptionCode::Interrupt,pc_,branch_delay_pending_);
        return EeStepStatus::ExceptionRaised;
    }

    const std::uint32_t instruction_pc = pc_;
    const bool in_delay_slot = branch_delay_pending_;
    branch_delay_pending_ = false;

    std::uint32_t instruction = 0;
    std::uint32_t physical_pc = instruction_pc;
    EeExceptionCode fetch_failure = EeExceptionCode::TlbLoad;
    bool fetch_refill = false;
    if (!translate_address(instruction_pc, false, physical_pc, fetch_failure, fetch_refill)) {
        raise_translation_exception(fetch_failure, instruction_pc, instruction_pc, in_delay_slot, fetch_refill);
        return EeStepStatus::ExceptionRaised;
    }
    if (!memory.read32(physical_pc, instruction)) {
        raise_exception(EeExceptionCode::AddressLoad, instruction_pc, in_delay_slot, instruction_pc);
        return EeStepStatus::ExceptionRaised;
    }
    last_instruction_ = instruction;
    last_instruction_pc_ = instruction_pc;

    pc_ = next_pc_;
    next_pc_ += 4U;
    ++cycles_;
    ++cp0_[9];
    if (cp0_[9] == cp0_[11])
        cp0_[kCp0Cause] |= 1U << 15U; // Compare timer interrupt (IP7).
    const std::uint32_t wired = std::min(cp0_[6] & 0x3FU, 47U);
    const std::uint32_t random = cp0_[1] & 0x3FU;
    cp0_[1] = (random <= wired) ? 47U : random - 1U;

    const std::uint32_t opcode = kOp(instruction);
    const std::uint32_t rs = kRs(instruction);
    const std::uint32_t rt = kRt(instruction);
    const std::uint32_t rd = kRd(instruction);
    const std::uint32_t shift = kSa(instruction);
    const std::uint32_t function = kFn(instruction);
    const std::int32_t immediate = kSImm(instruction);
    const std::uint64_t lhs = gpr_[rs].lo;
    const std::uint64_t rhs = gpr_[rt].lo;

    auto exception = [&](EeExceptionCode code) {
        raise_exception(code,instruction_pc,in_delay_slot);
        return EeStepStatus::ExceptionRaised;
    };
    auto branch = [&](bool take, bool likely=false, std::uint32_t link=0U) {
        if (in_delay_slot)
            return exception(EeExceptionCode::ReservedInstruction);
        if (link != 0U)
            write_reg64(link,static_cast<std::uint64_t>(instruction_pc)+8U);
        if (take)
            schedule_branch(pc_+static_cast<std::uint32_t>(immediate*4));
        else if (likely)
            annul_delay_slot();
        return EeStepStatus::Executed;
    };

    switch (opcode) {
    case 0x00: // SPECIAL
        switch (function) {
        case 0x00: write_reg32_sign_extended(rd,static_cast<std::uint32_t>(rhs)<<shift); return EeStepStatus::Executed; // SLL
        case 0x02: write_reg32_sign_extended(rd,static_cast<std::uint32_t>(rhs)>>shift); return EeStepStatus::Executed; // SRL
        case 0x03: write_reg32_sign_extended(rd,static_cast<std::uint32_t>(static_cast<std::int32_t>(rhs)>>shift)); return EeStepStatus::Executed; // SRA
        case 0x04: write_reg32_sign_extended(rd,static_cast<std::uint32_t>(rhs)<<(lhs&31U)); return EeStepStatus::Executed;
        case 0x06: write_reg32_sign_extended(rd,static_cast<std::uint32_t>(rhs)>>(lhs&31U)); return EeStepStatus::Executed;
        case 0x07: write_reg32_sign_extended(rd,static_cast<std::uint32_t>(static_cast<std::int32_t>(rhs)>>(lhs&31U))); return EeStepStatus::Executed;
        case 0x08: if(in_delay_slot) return exception(EeExceptionCode::ReservedInstruction); schedule_branch(static_cast<std::uint32_t>(lhs)); return EeStepStatus::Executed;
        case 0x09: if(in_delay_slot) return exception(EeExceptionCode::ReservedInstruction); write_reg64(rd,static_cast<std::uint64_t>(instruction_pc)+8U); schedule_branch(static_cast<std::uint32_t>(lhs)); return EeStepStatus::Executed;
        case 0x0C: return exception(EeExceptionCode::Syscall);
        case 0x0D: return exception(EeExceptionCode::Breakpoint);
        case 0x0F: return EeStepStatus::Executed; // SYNC
        case 0x10: write_reg64(rd,hi_.lo); return EeStepStatus::Executed;
        case 0x11: hi_.lo=lhs; return EeStepStatus::Executed;
        case 0x12: write_reg64(rd,lo_.lo); return EeStepStatus::Executed;
        case 0x13: lo_.lo=lhs; return EeStepStatus::Executed;
        case 0x14: write_reg64(rd,rhs<<(lhs&63U)); return EeStepStatus::Executed;
        case 0x16: write_reg64(rd,rhs>>(lhs&63U)); return EeStepStatus::Executed;
        case 0x17: write_reg64(rd,static_cast<std::uint64_t>(static_cast<std::int64_t>(rhs)>>(lhs&63U))); return EeStepStatus::Executed;
        case 0x18: { // MULT
            const std::int64_t product=static_cast<std::int64_t>(static_cast<std::int32_t>(lhs))*static_cast<std::int64_t>(static_cast<std::int32_t>(rhs));
            const std::uint64_t bits=static_cast<std::uint64_t>(product);
            lo_.lo=sign_extend32(static_cast<std::uint32_t>(bits));
            hi_.lo=sign_extend32(static_cast<std::uint32_t>(bits>>32U));
            write_reg64(rd, lo_.lo);
            return EeStepStatus::Executed;
        }
        case 0x19: { // MULTU (EE sign-extends the 32-bit halves into its 64-bit lanes)
            const std::uint64_t product=static_cast<std::uint64_t>(static_cast<std::uint32_t>(lhs))*static_cast<std::uint64_t>(static_cast<std::uint32_t>(rhs));
            lo_.lo=sign_extend32(static_cast<std::uint32_t>(product));
            hi_.lo=sign_extend32(static_cast<std::uint32_t>(product>>32U));
            write_reg64(rd, lo_.lo);
            return EeStepStatus::Executed;
        }
        case 0x1A: { // DIV
            const std::int32_t dividend=static_cast<std::int32_t>(lhs);
            const std::int32_t divisor=static_cast<std::int32_t>(rhs);
            if(divisor==0){lo_.lo=sign_extend32(dividend<0?1U:0xFFFFFFFFU);hi_.lo=sign_extend32(static_cast<std::uint32_t>(dividend));}
            else if(dividend==std::numeric_limits<std::int32_t>::min() && divisor==-1){lo_.lo=sign_extend32(0x80000000U);hi_.lo=0;}
            else {lo_.lo=sign_extend32(static_cast<std::uint32_t>(dividend/divisor));hi_.lo=sign_extend32(static_cast<std::uint32_t>(dividend%divisor));}
            return EeStepStatus::Executed;
        }
        case 0x1B: { // DIVU
            const std::uint32_t dividend=static_cast<std::uint32_t>(lhs);
            const std::uint32_t divisor=static_cast<std::uint32_t>(rhs);
            if(divisor==0U){lo_.lo=0xFFFFFFFFFFFFFFFFULL;hi_.lo=sign_extend32(dividend);}
            else {lo_.lo=sign_extend32(dividend/divisor);hi_.lo=sign_extend32(dividend%divisor);}
            return EeStepStatus::Executed;
        }
        case 0x20: case 0x21: { // ADD / ADDU
            const std::uint32_t left=static_cast<std::uint32_t>(lhs), right=static_cast<std::uint32_t>(rhs);
            const std::int64_t sum=static_cast<std::int64_t>(static_cast<std::int32_t>(left))+static_cast<std::int32_t>(right);
            if(function==0x20U && (sum>std::numeric_limits<std::int32_t>::max() || sum<std::numeric_limits<std::int32_t>::min())) return exception(EeExceptionCode::Overflow);
            write_reg32_sign_extended(rd,static_cast<std::uint32_t>(sum)); return EeStepStatus::Executed;
        }
        case 0x22: case 0x23: { // SUB / SUBU
            const std::uint32_t left=static_cast<std::uint32_t>(lhs), right=static_cast<std::uint32_t>(rhs);
            const std::int64_t difference=static_cast<std::int64_t>(static_cast<std::int32_t>(left))-static_cast<std::int32_t>(right);
            if(function==0x22U && (difference>INT32_MAX || difference<std::numeric_limits<std::int32_t>::min())) return exception(EeExceptionCode::Overflow);
            write_reg32_sign_extended(rd,static_cast<std::uint32_t>(difference)); return EeStepStatus::Executed;
        }
        case 0x24: write_reg64(rd,lhs&rhs); return EeStepStatus::Executed;
        case 0x25: write_reg64(rd,lhs|rhs); return EeStepStatus::Executed;
        case 0x26: write_reg64(rd,lhs^rhs); return EeStepStatus::Executed;
        case 0x27: write_reg64(rd,~(lhs|rhs)); return EeStepStatus::Executed;
        case 0x2A: write_reg64(rd,static_cast<std::int64_t>(lhs)<static_cast<std::int64_t>(rhs)?1U:0U); return EeStepStatus::Executed;
        case 0x2B: write_reg64(rd,lhs<rhs?1U:0U); return EeStepStatus::Executed;
        case 0x2C: case 0x2D: { // DADD / DADDU
            const std::uint64_t sum=lhs+rhs;
            if(function==0x2CU && add_overflow64(lhs,rhs,sum)) return exception(EeExceptionCode::Overflow);
            write_reg64(rd,sum); return EeStepStatus::Executed;
        }
        case 0x2E: case 0x2F: { // DSUB / DSUBU
            const std::uint64_t difference=lhs-rhs;
            if(function==0x2EU && sub_overflow64(lhs,rhs,difference)) return exception(EeExceptionCode::Overflow);
            write_reg64(rd,difference); return EeStepStatus::Executed;
        }
        case 0x0A: if(rhs==0U) write_reg64(rd,lhs); return EeStepStatus::Executed; // MOVZ
        case 0x0B: if(rhs!=0U) write_reg64(rd,lhs); return EeStepStatus::Executed; // MOVN
        case 0x28: write_reg64(rd, sa_); return EeStepStatus::Executed; // MFSA
        case 0x29: sa_ = static_cast<std::uint32_t>(lhs) & 0xFU; return EeStepStatus::Executed; // MTSA
        case 0x30: if(static_cast<std::int64_t>(lhs)>=static_cast<std::int64_t>(rhs)) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TGE
        case 0x31: if(lhs>=rhs) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TGEU
        case 0x32: if(static_cast<std::int64_t>(lhs)<static_cast<std::int64_t>(rhs)) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TLT
        case 0x33: if(lhs<rhs) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TLTU
        case 0x34: if(lhs==rhs) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TEQ
        case 0x36: if(lhs!=rhs) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TNE
        case 0x38: write_reg64(rd,rhs<<shift); return EeStepStatus::Executed;
        case 0x3A: write_reg64(rd,rhs>>shift); return EeStepStatus::Executed;
        case 0x3B: write_reg64(rd,static_cast<std::uint64_t>(static_cast<std::int64_t>(rhs)>>shift)); return EeStepStatus::Executed;
        case 0x3C: write_reg64(rd,rhs<<(shift+32U)); return EeStepStatus::Executed;
        case 0x3E: write_reg64(rd,rhs>>(shift+32U)); return EeStepStatus::Executed;
        case 0x3F: write_reg64(rd,static_cast<std::uint64_t>(static_cast<std::int64_t>(rhs)>>(shift+32U))); return EeStepStatus::Executed;
        default: return exception(EeExceptionCode::ReservedInstruction);
        }
    case 0x01: { // REGIMM
        const std::uint32_t kind = rt;
        const std::int64_t signed_lhs = static_cast<std::int64_t>(lhs);
        const bool negative = signed_lhs < 0;
        bool recognized = true, take = false, likely = false;
        std::uint32_t link = 0;
        switch (kind) {
        case 0: take = negative; break; // BLTZ
        case 1: take = !negative; break; // BGEZ
        case 2: take = negative; likely = true; break; // BLTZL
        case 3: take = !negative; likely = true; break; // BGEZL
        case 8: if (signed_lhs >= immediate) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TGEI
        case 9: if (lhs >= static_cast<std::uint64_t>(static_cast<std::int64_t>(immediate))) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TGEIU
        case 10: if (signed_lhs < immediate) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TLTI
        case 11: if (lhs < static_cast<std::uint64_t>(static_cast<std::int64_t>(immediate))) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TLTIU
        case 12: if (signed_lhs == immediate) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TEQI
        case 14: if (signed_lhs != immediate) return exception(EeExceptionCode::Trap); return EeStepStatus::Executed; // TNEI
        case 16: take = negative; link = 31U; break; // BLTZAL
        case 17: take = !negative; link = 31U; break; // BGEZAL
        case 18: take = negative; likely = true; link = 31U; break; // BLTZALL
        case 19: take = !negative; likely = true; link = 31U; break; // BGEZALL
        case 24: sa_ = (static_cast<std::uint32_t>(lhs) & 0xFU) ^ (kImm(instruction) & 0xFU); return EeStepStatus::Executed; // MTSAB
        case 25: sa_ = ((static_cast<std::uint32_t>(lhs) & 0x7U) ^ (kImm(instruction) & 0x7U)) << 1U; return EeStepStatus::Executed; // MTSAH
        default: recognized = false; break;
        }
        if (!recognized) return exception(EeExceptionCode::ReservedInstruction);
        if (in_delay_slot) return exception(EeExceptionCode::ReservedInstruction);
        if (link != 0U) write_reg64(link, static_cast<std::uint64_t>(instruction_pc) + 8U);
        if (take) schedule_branch(pc_ + static_cast<std::uint32_t>(immediate * 4));
        else if (likely) annul_delay_slot();
        return EeStepStatus::Executed;
    }
    case 0x02: case 0x03: { // J / JAL
        if(in_delay_slot) return exception(EeExceptionCode::ReservedInstruction);
        if(opcode==0x03U) write_reg64(31U,static_cast<std::uint64_t>(instruction_pc)+8U);
        const std::uint32_t target=(pc_&0xF0000000U)|((instruction&0x03FFFFFFU)<<2U);
        schedule_branch(target);
        return EeStepStatus::Executed;
    }
    case 0x04: case 0x05: case 0x06: case 0x07:
    case 0x14: case 0x15: case 0x16: case 0x17: { // branches and branch-likely forms
        const bool likely=opcode>=0x14U;
        bool take=false;
        switch(opcode&3U){
        case 0: take=lhs==rhs; break; // BEQ/BEQL
        case 1: take=lhs!=rhs; break; // BNE/BNEL
        case 2: take=static_cast<std::int64_t>(lhs)<=0; break; // BLEZ/L
        case 3: take=static_cast<std::int64_t>(lhs)>0; break; // BGTZ/L
        }
        return branch(take,likely);
    }
    case 0x08: case 0x09: { // ADDI / ADDIU
        const std::int64_t sum=static_cast<std::int64_t>(static_cast<std::int32_t>(lhs))+immediate;
        if(opcode==0x08U && (sum>INT32_MAX || sum<std::numeric_limits<std::int32_t>::min())) return exception(EeExceptionCode::Overflow);
        write_reg32_sign_extended(rt,static_cast<std::uint32_t>(sum));
        return EeStepStatus::Executed;
    }
    case 0x0A: write_reg64(rt,static_cast<std::int64_t>(lhs)<immediate?1U:0U); return EeStepStatus::Executed; // SLTI
    case 0x0B: write_reg64(rt,lhs<static_cast<std::uint64_t>(static_cast<std::int64_t>(immediate))?1U:0U); return EeStepStatus::Executed;
    case 0x0C: write_reg64(rt,lhs&kImm(instruction)); return EeStepStatus::Executed;
    case 0x0D: write_reg64(rt,lhs|kImm(instruction)); return EeStepStatus::Executed;
    case 0x0E: write_reg64(rt,lhs^kImm(instruction)); return EeStepStatus::Executed;
    case 0x0F: write_reg32_sign_extended(rt,kImm(instruction)<<16U); return EeStepStatus::Executed;
    case 0x10:
        if(!coprocessor_usable(0U)) return exception(EeExceptionCode::CoprocessorUnusable);
        return execute_cop0(instruction,instruction_pc,in_delay_slot);
    case 0x11:
        return execute_cop1(instruction,instruction_pc,in_delay_slot);
    case 0x18: { // DADDI
        const std::uint64_t addend = static_cast<std::uint64_t>(static_cast<std::int64_t>(immediate));
        const std::uint64_t sum = lhs + addend;
        if (add_overflow64(lhs, addend, sum)) return exception(EeExceptionCode::Overflow);
        write_reg64(rt, sum);
        return EeStepStatus::Executed;
    }
    case 0x19: { // DADDIU
        const std::uint64_t sum=lhs+static_cast<std::uint64_t>(static_cast<std::int64_t>(immediate));
        write_reg64(rt,sum); return EeStepStatus::Executed;
    }
    case 0x1C: {
        const EeStepStatus status=execute_mmi(instruction);
        return status==EeStepStatus::UnsupportedInstruction ? exception(EeExceptionCode::ReservedInstruction) : status;
    }
    case 0x1A: case 0x1B: case 0x1E: case 0x1F:
    case 0x20: case 0x21: case 0x22: case 0x23:
    case 0x24: case 0x25: case 0x26: case 0x27:
    case 0x28: case 0x29: case 0x2A: case 0x2B:
    case 0x2C: case 0x2D: case 0x2E: case 0x2F:
    case 0x31: case 0x33: case 0x36: case 0x37:
    case 0x39: case 0x3E: case 0x3F:
        return execute_memory(memory,instruction,instruction_pc,in_delay_slot);
    case 0x12: // COP2: VU0 register transfers, control transfers and macro mode.
        return execute_cop2(instruction, instruction_pc, in_delay_slot);
    default:
        return exception(EeExceptionCode::ReservedInstruction);
    }
}

EeRunResult EeCpu::run(Ps2Memory& memory, std::size_t instruction_budget) noexcept {
    EeRunResult result{};
    while(result.instructions<instruction_budget){
        result.status=step(memory);
        if(result.status!=EeStepStatus::Executed){
            ++result.instructions;
            return result;
        }
        ++result.instructions;
    }
    return result;
}


EeRunResult EeCpu::run_guest(Ps2Memory& memory, std::size_t instruction_budget) noexcept {
    EeRunResult result{};
    std::uint32_t previous_exception_vector = 0xFFFFFFFFU;
    while (result.instructions < instruction_budget) {
        const std::uint32_t instruction_pc = pc_;
        result.status = step(memory);
        ++result.instructions;
        if (result.status == EeStepStatus::Executed) {
            previous_exception_vector = 0xFFFFFFFFU;
            continue;
        }
        if (result.status == EeStepStatus::ExceptionRaised) {
            ++result.exceptions;
            // A fault in an exception handler can recursively re-enter the same
            // bootstrap vector forever. Stop on that architectural lock-up.
            if (instruction_pc == previous_exception_vector && pc_ == previous_exception_vector)
                break;
            previous_exception_vector = pc_;
            continue;
        }
        break;
    }
    return result;
}

} // namespace pcsx360
