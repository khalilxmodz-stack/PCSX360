#include "pcsx360/vu.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace pcsx360 {
namespace {

constexpr std::uint32_t kRegStatus = 16U;
constexpr std::uint32_t kRegMac = 17U;
constexpr std::uint32_t kRegClip = 18U;
constexpr std::uint32_t kRegAcc = 19U;
constexpr std::uint32_t kRegR = 20U;
constexpr std::uint32_t kRegI = 21U;
constexpr std::uint32_t kRegQ = 22U;
constexpr std::uint32_t kRegP = 23U;
constexpr std::uint32_t kRegTpc = 26U;
constexpr std::uint32_t kRegFbrst = 28U;
constexpr std::uint32_t kRegVpuStat = 29U;

std::uint32_t bits_to_float(float value) noexcept {
    return std::bit_cast<std::uint32_t>(value);
}

float vu_float(std::uint32_t bits) noexcept {
    const std::uint32_t exponent = bits & 0x7F800000U;
    if (exponent == 0U)
        bits &= 0x80000000U; // EE VU flushes denormals to signed zero.
    else if (exponent == 0x7F800000U)
        bits = (bits & 0x80000000U) | 0x7F7FFFFFU; // Clamp NaN/Inf to signed Fmax.
    return std::bit_cast<float>(bits);
}

std::uint32_t normalized_result(float value) noexcept {
    std::uint32_t bits = bits_to_float(value);
    const std::uint32_t exponent = bits & 0x7F800000U;
    if (exponent == 0U)
        bits &= 0x80000000U;
    else if (exponent == 0x7F800000U)
        bits = (bits & 0x80000000U) | 0x7F7FFFFFU;
    return bits;
}

std::uint32_t fp_max(std::uint32_t a, std::uint32_t b) noexcept {
    const auto sa = static_cast<std::int32_t>(a);
    const auto sb = static_cast<std::int32_t>(b);
    return (sa < 0 && sb < 0) ? static_cast<std::uint32_t>(std::min(sa, sb))
                              : std::max(a, b);
}

std::uint32_t fp_min(std::uint32_t a, std::uint32_t b) noexcept {
    const auto sa = static_cast<std::int32_t>(a);
    const auto sb = static_cast<std::int32_t>(b);
    return (sa < 0 && sb < 0) ? static_cast<std::uint32_t>(std::max(sa, sb))
                              : std::min(a, b);
}

std::int32_t sign_extend_11(std::uint32_t value) noexcept {
    value &= 0x7FFU;
    return (value & 0x400U) != 0U ? static_cast<std::int32_t>(value | 0xFFFFF800U)
                                  : static_cast<std::int32_t>(value);
}

} // namespace

VectorUnit::VectorUnit(bool vu1) : vu1_(vu1) {
    reset();
}

void VectorUnit::reset() noexcept {
    vf_.fill(VuVector{});
    vi_.fill(0U);
    acc_ = {};
    q_ = 0U;
    p_ = 0U;
    mac_flags_ = 0U;
    status_flags_ = 0U;
    clip_flags_ = 0U;
    data_memory_.fill(0U);
    program_memory_.fill(0U);
    program_bytes_ = 0U;
    micro_pc_ = 0U;
    branch_delay_ = 0U;
    branch_target_ = 0U;
    delayed_branch_target_ = 0U;
    delayed_branch_pending_ = false;
    end_delay_ = 0U;
    micro_cycles_ = 0U;
    micro_running_ = false;
    vf_[0].lane = {0U, 0U, 0U, 0x3F800000U};
    vi_[kRegR] = 0x3F800000U;
    vi_[kRegVpuStat] = 0U;
}

std::size_t VectorUnit::data_memory_size() const noexcept {
    return vu1_ ? kVu1DataBytes : kVu0DataBytes;
}

std::size_t VectorUnit::program_memory_size() const noexcept {
    return vu1_ ? kVu1ProgramBytes : kVu0ProgramBytes;
}

std::uint32_t VectorUnit::data_mask() const noexcept {
    return static_cast<std::uint32_t>(data_memory_size() - 1U);
}

std::uint32_t VectorUnit::program_mask() const noexcept {
    return static_cast<std::uint32_t>(program_memory_size() - 1U);
}

const VuVector& VectorUnit::vf(std::uint32_t index) const noexcept {
    return vf_[index & 31U];
}

void VectorUnit::set_vf(std::uint32_t index, const VuVector& value) noexcept {
    index &= 31U;
    if (index != 0U)
        vf_[index] = value;
}

std::uint16_t VectorUnit::vi(std::uint32_t index) const noexcept {
    return static_cast<std::uint16_t>(vi_[index & 31U]);
}

void VectorUnit::set_vi(std::uint32_t index, std::uint16_t value) noexcept {
    index &= 31U;
    if (index != 0U)
        vi_[index] = value;
}

std::uint32_t VectorUnit::control(std::uint32_t index) const noexcept {
    index &= 31U;
    switch (index) {
    case kRegAcc: return 0U;
    case kRegStatus: return vi_[kRegStatus];
    case kRegMac: return mac_flags_;
    case kRegClip: return clip_flags_;
    case kRegQ: return q_;
    case kRegP: return p_;
    case kRegVpuStat: return vi_[kRegVpuStat];
    default: return vi_[index];
    }
}

void VectorUnit::set_control(std::uint32_t index, std::uint32_t value) noexcept {
    index &= 31U;
    if (index == 0U || index == kRegMac || index == kRegTpc || index == kRegVpuStat)
        return; // read-only control registers.
    switch (index) {
    case kRegStatus:
        vi_[index] = (vi_[index] & 0x3FU) | (value & 0xFC0U);
        status_flags_ = (status_flags_ & ~0xFU) | (value & 0xFU);
        break;
    case kRegClip:
        clip_flags_ = value & 0xFFFFFFU;
        vi_[index] = clip_flags_;
        break;
    case kRegR:
        vi_[index] = (value & 0x7FFFFFU) | 0x3F800000U;
        break;
    case kRegQ: q_ = value; vi_[index] = value; break;
    case kRegP: p_ = value; vi_[index] = value; break;
    case kRegFbrst:
        vi_[index] = value & 0x0C0CU;
        if ((value & 0x2U) != 0U) {
            micro_running_ = false;
            vi_[kRegVpuStat] &= ~1U;
        }
        break;
    default:
        vi_[index] = value;
        break;
    }
}

std::uint32_t VectorUnit::reg_lane(std::uint32_t reg, std::uint32_t lane) const noexcept {
    if ((reg & 31U) == 0U)
        return 0U;
    return vf_[reg & 31U].lane[lane & 3U];
}

std::uint32_t VectorUnit::broadcast_value(std::uint32_t selector, std::uint32_t ft) const noexcept {
    switch (selector & 7U) {
    case 0U: return reg_lane(ft, 0U);
    case 1U: return reg_lane(ft, 1U);
    case 2U: return reg_lane(ft, 2U);
    case 3U: return reg_lane(ft, 3U);
    case 4U: return vi_[kRegQ];
    case 5U: return vi_[kRegI];
    default: return 0U;
    }
}

void VectorUnit::update_status_mirror() noexcept {
    vi_[kRegStatus] = (vi_[kRegStatus] & 0xFC0U) | (status_flags_ & 0xFU) |
                      ((status_flags_ & 0xFU) << 6U);
    vi_[kRegMac] = mac_flags_;
    vi_[kRegClip] = clip_flags_;
    vi_[kRegQ] = q_;
    vi_[kRegP] = p_;
}

void VectorUnit::update_control_pc() noexcept {
    vi_[kRegTpc] = (micro_pc_ >> 3U) & (vu1_ ? 0x7FFU : 0x1FFU);
}

VuStepStatus VectorUnit::execute_macro(std::uint32_t instruction) noexcept {
    const std::uint32_t op = instruction & 0x3FU;
    return execute_upper_op(instruction, op) ? VuStepStatus::Executed : VuStepStatus::UnsupportedOpcode;
}

bool VectorUnit::execute_upper_op(std::uint32_t instruction, std::uint32_t op) noexcept {
    const std::uint32_t fs = (instruction >> 11U) & 31U;
    const std::uint32_t ft = (instruction >> 16U) & 31U;
    const std::uint32_t fd = (instruction >> 6U) & 31U;
    const std::uint32_t mask = (instruction >> 21U) & 15U;
    // The architectural register fields for the vector operations.
    if (op >= 48U && op <= 53U) {
        const std::uint32_t id = fd & 15U;
        const std::uint32_t is = fs & 15U;
        const std::uint32_t it = ft & 15U;
        if (id == 0U) return true;
        const std::uint16_t a = static_cast<std::uint16_t>(vi_[is]);
        const std::uint16_t b = static_cast<std::uint16_t>(vi_[it]);
        switch (op) {
        case 48U: vi_[id] = static_cast<std::uint16_t>(static_cast<std::int16_t>(a) + static_cast<std::int16_t>(b)); break;
        case 49U: vi_[id] = static_cast<std::uint16_t>(static_cast<std::int16_t>(a) - static_cast<std::int16_t>(b)); break;
        case 50U: vi_[id] = static_cast<std::uint16_t>(static_cast<std::int16_t>(a) + sign_extend_11(instruction)); break;
        case 52U: vi_[id] = static_cast<std::uint16_t>(a & b); break;
        case 53U: vi_[id] = static_cast<std::uint16_t>(a | b); break;
        default: return false;
        }
        return true;
    }

    if (op > 47U)
        return false;

    // Operations with scalar broadcast use the Ft lane, Q, or I according to the COP2 table.
    const bool broadcast = (op <= 39U && op != 40U) ||
                           op == 29U || op == 31U;
    std::uint32_t scalar = 0U;
    if (broadcast) {
        if (op <= 27U) scalar = reg_lane(ft, op & 3U);
        else if (op == 28U || op == 32U || op == 33U || op == 36U || op == 37U)
            scalar = q_;
        else if (op == 29U || op == 30U || op == 31U || op == 34U || op == 35U ||
                 op == 38U || op == 39U)
            scalar = vi_[kRegI];
    }

    if (op == 46U) { // VOPMSUB: vector cross-product accumulator subtraction.
        if (fd == 0U) return true;
        const float sx = vu_float(reg_lane(fs, 0)), sy = vu_float(reg_lane(fs, 1));
        const float sz = vu_float(reg_lane(fs, 2));
        const float tx = vu_float(reg_lane(ft, 0)), ty = vu_float(reg_lane(ft, 1));
        const float tz = vu_float(reg_lane(ft, 2));
        const float values[3] = {
            vu_float(acc_.lane[0]) - sy * tz,
            vu_float(acc_.lane[1]) - sz * tx,
            vu_float(acc_.lane[2]) - sx * ty
        };
        for (std::uint32_t lane = 0; lane < 3U; ++lane)
            if ((mask & (1U << lane)) != 0U)
                vf_[fd].lane[lane] = normalized_result(values[lane]);
        return true;
    }

    if (op == 20U || op == 21U || op == 22U || op == 23U ||
        op == 29U || op == 31U || op == 43U || op == 47U) {
        if (fd == 0U) return true;
        for (std::uint32_t lane = 0; lane < 4U; ++lane) {
            if ((mask & (1U << lane)) == 0U) continue;
            const std::uint32_t rhs = (op >= 16U && op <= 23U)
                ? reg_lane(ft, op & 3U)
                : ((op == 43U || op == 47U) ? reg_lane(ft, lane) : scalar);
            const std::uint32_t lhs = reg_lane(fs, lane);
            const bool is_max = (op >= 16U && op <= 19U) || op == 29U || op == 43U;
            vf_[fd].lane[lane] = is_max ? fp_max(lhs, rhs) : fp_min(lhs, rhs);
        }
        return true;
    }

    const bool madd = op == 8U || op == 9U || op == 10U || op == 11U ||
        op == 33U || op == 35U || op == 41U;
    const bool msub = op == 12U || op == 13U || op == 14U || op == 15U ||
        op == 37U || op == 39U || op == 45U;
    const std::uint32_t destination = fd;
    if (destination == 0U)
        return true;

    for (std::uint32_t lane = 0; lane < 4U; ++lane) {
        if ((mask & (1U << lane)) == 0U) continue;
        const float lhs = vu_float(reg_lane(fs, lane));
        const float rhs = broadcast ? vu_float(scalar) : vu_float(reg_lane(ft, lane));
        const float old_acc = vu_float(acc_.lane[lane]);
        float result = 0.0F;
        if (madd) result = old_acc + lhs * rhs;
        else if (msub) result = old_acc - lhs * rhs;
        else if (op <= 3U || op == 32U || op == 34U || op == 40U) result = lhs + rhs;
        else if ((op >= 4U && op <= 7U) || op == 36U || op == 38U || op == 44U) result = lhs - rhs;
        else if ((op >= 24U && op <= 28U) || op == 30U || op == 42U) result = lhs * rhs;
        else return false;

        const std::uint32_t value = normalized_result(result);
        vf_[destination].lane[lane] = value;
    }
    update_status_mirror();
    return true;
}

bool VectorUnit::load_micro_program(std::span<const std::uint8_t> bytes,
                                    std::uint32_t start_pc) noexcept {
    if (bytes.empty() || bytes.size() > program_memory_size() ||
        (bytes.size() & 7U) != 0U || (start_pc & 7U) != 0U)
        return false;
    program_memory_.fill(0U);
    std::copy(bytes.begin(), bytes.end(), program_memory_.begin());
    program_bytes_ = static_cast<std::uint32_t>(bytes.size());
    start_micro(start_pc);
    return true;
}

void VectorUnit::start_micro(std::uint32_t start_pc) noexcept {
    micro_pc_ = start_pc & program_mask() & ~7U;
    branch_delay_ = 0U;
    branch_target_ = 0U;
    end_delay_ = 0U;
    micro_running_ = program_bytes_ != 0U;
    vi_[kRegTpc] = micro_pc_ >> 3U;
    vi_[kRegVpuStat] = micro_running_ ? (vi_[kRegVpuStat] | 1U) : (vi_[kRegVpuStat] & ~1U);
}

bool VectorUnit::execute_upper(std::uint32_t instruction) noexcept {
    const std::uint32_t op = instruction & 0x3FU;
    if (op < 48U)
        return execute_upper_op(instruction, op);

    // Special upper opcodes use the FD field as an index into one of four small tables.
    if (op < 60U || op > 63U)
        return false;
    const std::uint32_t sub = (instruction >> 6U) & 31U;
    const std::uint32_t bank = op - 60U;
    const std::uint32_t fs = (instruction >> 11U) & 31U;
    const std::uint32_t ft = (instruction >> 16U) & 31U;
    const std::uint32_t mask = (instruction >> 21U) & 15U;
    const auto binary_acc = [&](bool subtract, std::uint32_t broadcast_selector) {
        const std::uint32_t scalar = broadcast_value(broadcast_selector, ft);
        for (std::uint32_t lane = 0; lane < 4U; ++lane) {
            if ((mask & (1U << lane)) == 0U) continue;
            const std::uint32_t rhs = (broadcast_selector <= 3U)
                ? reg_lane(ft, broadcast_selector) : scalar;
            const float a = vu_float(reg_lane(fs, lane));
            const float b = vu_float(rhs);
            acc_.lane[lane] = normalized_result(subtract ? a - b : a + b);
        }
    };
    if (bank == 0U && sub <= 11U) {
        if (sub <= 3U) binary_acc(true, sub);
        else if (sub == 4U || sub == 5U) {
            const unsigned shift = sub == 4U ? 0U : 4U;
            for (std::uint32_t lane=0; lane<4U; ++lane) if ((mask & (1U<<lane)) != 0U) {
                const float f = static_cast<float>(static_cast<std::int32_t>(reg_lane(fs,lane)));
                acc_.lane[lane] = normalized_result(std::ldexp(f, -static_cast<int>(shift)));
            }
        } else if (sub == 6U || sub == 7U) binary_acc(false, sub == 7U ? 4U : 0U);
        else if (sub == 8U) binary_acc(false,4U);
        else if (sub == 9U) binary_acc(true,4U);
        else if (sub == 10U) binary_acc(false,0U);
        else binary_acc(true,0U);
        return true;
    }
    if (bank == 1U && sub <= 11U) {
        if (sub == 7U) { // ABS
            for (std::uint32_t lane=0; lane<4U; ++lane)
                if ((mask & (1U<<lane)) != 0U && ft != 0U)
                    vf_[ft].lane[lane] = reg_lane(fs,lane) & 0x7FFFFFFFU;
            return true;
        }
        if (sub == 4U || sub == 5U) {
            for (std::uint32_t lane=0; lane<4U; ++lane) if ((mask & (1U<<lane)) != 0U)
                acc_.lane[lane] = normalized_result(std::ldexp(static_cast<float>(static_cast<std::int32_t>(reg_lane(fs,lane))), sub==4U?-4:-0));
            return true;
        }
        binary_acc(sub == 1U || sub == 3U || sub == 9U || sub == 11U, sub <= 3U ? (sub & 3U) : 4U);
        return true;
    }
    if (bank == 2U && sub <= 11U) {
        if (sub == 4U || sub == 5U) {
            for (std::uint32_t lane=0; lane<4U; ++lane) if ((mask & (1U<<lane)) != 0U)
                acc_.lane[lane] = normalized_result(std::ldexp(static_cast<float>(static_cast<std::int32_t>(reg_lane(fs,lane))), sub==4U?-12:12));
            return true;
        }
        if (sub == 11U) { // OPMULA.
            acc_.lane[0] = normalized_result(vu_float(reg_lane(fs,1U))*vu_float(reg_lane(ft,2U)));
            acc_.lane[1] = normalized_result(vu_float(reg_lane(fs,2U))*vu_float(reg_lane(ft,0U)));
            acc_.lane[2] = normalized_result(vu_float(reg_lane(fs,0U))*vu_float(reg_lane(ft,1U)));
            return true;
        }
        binary_acc(sub == 1U || sub == 3U || sub == 9U, sub <= 3U ? (sub & 3U) : 5U);
        return true;
    }
    if (bank == 3U && sub <= 11U) {
        if (sub == 4U || sub == 5U) {
            for (std::uint32_t lane=0; lane<4U; ++lane) if ((mask & (1U<<lane)) != 0U)
                acc_.lane[lane] = normalized_result(std::ldexp(static_cast<float>(static_cast<std::int32_t>(reg_lane(fs,lane))), sub==4U?-15:15));
            return true;
        }
        if (sub == 7U) { // CLIP.
            const std::uint32_t limit_bits = reg_lane(ft,3U);
            const std::uint32_t limit = (limit_bits & 0x7F800000U) ? (limit_bits & 0x7FFFFFFFU) : 0x007FFFFFU;
            clip_flags_ = (clip_flags_ << 6U) & 0xFFFFFFU;
            constexpr std::uint32_t signs[2] = {0U,0x80000000U};
            for(std::uint32_t lane=0;lane<3U;++lane) {
                const std::uint32_t value = reg_lane(fs,lane);
                if (static_cast<std::int32_t>(value ^ signs[0]) > static_cast<std::int32_t>(limit)) clip_flags_ |= 1U<<(lane*2U);
                if (static_cast<std::int32_t>(value ^ signs[1]) > static_cast<std::int32_t>(limit)) clip_flags_ |= 1U<<(lane*2U+1U);
            }
            vi_[kRegClip] = clip_flags_;
            return true;
        }
        return true; // NOP and reserved accumulator variants are inert until their pipeline is modeled.
    }
    return false;
}

bool VectorUnit::execute_lower(std::uint32_t instruction) noexcept {
    const std::uint32_t op = (instruction >> 25U) & 0x7FU;
    const std::uint32_t ft = (instruction >> 16U) & 31U;
    const std::uint32_t fs = (instruction >> 11U) & 31U;
    const std::uint32_t fd = (instruction >> 6U) & 31U;
    const std::uint32_t mask = (instruction >> 21U) & 15U;
    const std::uint32_t is = fs & 15U;
    const std::uint32_t it = ft & 15U;
    const std::uint32_t id = fd & 15U;
    const std::int32_t imm = sign_extend_11(instruction);
    const std::uint32_t fsf = (instruction >> 21U) & 3U;
    const std::uint32_t ftf = (instruction >> 23U) & 3U;

    const auto load_vector = [&](std::uint32_t reg, std::uint32_t address) {
        if (reg == 0U) return;
        for (std::uint32_t lane = 0; lane < 4U; ++lane) {
            if ((mask & (1U << lane)) == 0U) continue;
            std::uint32_t value = 0U;
            (void)read_data32((address + lane * 4U) & data_mask(), value);
            vf_[reg].lane[lane] = value;
        }
    };
    const auto store_vector = [&](std::uint32_t reg, std::uint32_t address) {
        for (std::uint32_t lane = 0; lane < 4U; ++lane) {
            if ((mask & (1U << lane)) == 0U) continue;
            (void)write_data32((address + lane * 4U) & data_mask(), vf_[reg].lane[lane]);
        }
    };
    const auto indexed_address = [&](std::uint32_t index) {
        return (static_cast<std::uint32_t>(vi_[index & 15U]) * 16U) & data_mask();
    };
    const auto schedule_branch = [&](std::uint32_t target) {
        target &= program_mask() & ~7U;
        if (branch_delay_ == 1U) {
            // PCSX2 queues a branch encountered in another branch's delay slot.
            delayed_branch_target_ = target;
            delayed_branch_pending_ = true;
        } else {
            branch_target_ = target;
            branch_delay_ = 2U;
        }
    };

    switch (op) {
    case 0U: { // LQ
        const std::uint32_t address =
            (static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(vi_[is])) + imm) * 16U) & data_mask();
        load_vector(ft, address);
        return true;
    }
    case 1U: { // SQ
        const std::uint32_t address =
            (static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(vi_[it])) + imm) * 16U) & data_mask();
        store_vector(fs, address);
        return true;
    }
    case 4U: { // ILW: load selected 16-bit lanes into VI[It].
        if (it == 0U) return true;
        const std::uint32_t address =
            (static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(vi_[is])) + imm) * 16U) & data_mask();
        for (std::uint32_t lane = 0; lane < 4U; ++lane) {
            if ((mask & (1U << lane)) == 0U) continue;
            std::uint32_t word = 0U;
            (void)read_data32((address + lane * 4U) & data_mask(), word);
            vi_[it] = static_cast<std::uint16_t>(word);
        }
        return true;
    }
    case 5U: { // ISW: write VI[It] into the selected 16-bit lanes.
        const std::uint32_t address =
            (static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(vi_[is])) + imm) * 16U) & data_mask();
        for (std::uint32_t lane = 0; lane < 4U; ++lane)
            if ((mask & (1U << lane)) != 0U)
                (void)write_data32((address + lane * 4U) & data_mask(), vi_[it] & 0xFFFFU);
        return true;
    }
    case 8U: // IADDIU
    case 9U: { // ISUBIU; immediate is an unsigned 15-bit value in the encoded word.
        const std::uint32_t immediate = ((instruction >> 10U) & 0x7800U) |
                                        (instruction & 0x07FFU);
        if (it != 0U) {
            const std::int32_t value = static_cast<std::int16_t>(vi_[is]);
            const std::int32_t delta = static_cast<std::int32_t>(immediate);
            vi_[it] = static_cast<std::uint16_t>(value + (op == 8U ? delta : -delta));
        }
        return true;
    }
    case 60U: { // LowerOP secondary opcode table (PCSX2 VUmicro.cpp).
        const std::uint32_t function = instruction & 0x3FU;
        const std::uint32_t t3 = (instruction >> 6U) & 31U;
        switch (function) {
        case 48U: // IADD vi_fd,vi_fs,vi_ft
            if (id != 0U) vi_[id] = static_cast<std::uint16_t>(vi_[is] + vi_[it]);
            return true;
        case 49U: // ISUB vi_fd,vi_fs,vi_ft
            if (id != 0U) vi_[id] = static_cast<std::uint16_t>(vi_[is] - vi_[it]);
            return true;
        case 50U: { // IADDI vi_ft,vi_fs,imm5
            const std::int32_t small = static_cast<std::int32_t>((instruction >> 6U) & 31U);
            if (it != 0U)
                vi_[it] = static_cast<std::uint16_t>(vi_[is] + ((small & 16) != 0 ? small - 32 : small));
            return true;
        }
        case 52U: // IAND vi_fd,vi_fs,vi_ft
            if (id != 0U) vi_[id] = static_cast<std::uint16_t>(vi_[is] & vi_[it]);
            return true;
        case 53U: // IOR vi_fd,vi_fs,vi_ft
            if (id != 0U) vi_[id] = static_cast<std::uint16_t>(vi_[is] | vi_[it]);
            return true;
        case 60U: // T3_00 table
            switch (t3) {
            case 12U: // MOVE VFt,VFs
                if (ft != 0U)
                    for (std::uint32_t lane = 0; lane < 4U; ++lane)
                        if ((mask & (1U << lane)) != 0U) vf_[ft].lane[lane] = reg_lane(fs, lane);
                return true;
            case 13U: // LQI VFt,(VI[Is])++
                load_vector(ft, indexed_address(is));
                if (is != 0U) vi_[is] = static_cast<std::uint16_t>(vi_[is] + 1U);
                return true;
            case 14U: { // DIV Q,VF[Fs][Fsf]/VF[Ft][Ftf]
                const float numerator = vu_float(reg_lane(fs, fsf));
                const float denominator = vu_float(reg_lane(ft, ftf));
                q_ = normalized_result(denominator == 0.0F
                    ? std::copysign(std::numeric_limits<float>::max(), numerator)
                    : numerator / denominator);
                vi_[kRegQ] = q_;
                return true;
            }
            case 15U: // MTIR VI[It],VF[Fs][Fsf]
                if (it != 0U) vi_[it] = static_cast<std::uint16_t>(reg_lane(fs, fsf));
                return true;
            default:
                return false;
            }
        case 61U: // T3_01 table
            switch (t3) {
            case 12U: { // MR32 VFt,VFs
                if (ft != 0U) {
                    const VuVector source = vf_[fs];
                    constexpr std::uint32_t rotate[4] = {1U, 2U, 3U, 0U};
                    for (std::uint32_t lane = 0; lane < 4U; ++lane)
                        if ((mask & (1U << lane)) != 0U) vf_[ft].lane[lane] = source.lane[rotate[lane]];
                }
                return true;
            }
            case 13U: // SQI (VI[It])++,VF[Fs]
                store_vector(fs, indexed_address(it));
                if (it != 0U) vi_[it] = static_cast<std::uint16_t>(vi_[it] + 1U);
                return true;
            case 14U: // SQRT Q,VF[Fs][Fsf]
                q_ = normalized_result(std::sqrt(std::max(0.0F, vu_float(reg_lane(fs, fsf)))));
                vi_[kRegQ] = q_;
                return true;
            case 15U: // MFIR VFt,VI[Is]
                if (ft != 0U) {
                    const std::uint32_t value = static_cast<std::uint32_t>(
                        static_cast<std::int32_t>(static_cast<std::int16_t>(vi_[is])));
                    for (std::uint32_t lane = 0; lane < 4U; ++lane)
                        if ((mask & (1U << lane)) != 0U) vf_[ft].lane[lane] = value;
                }
                return true;
            default:
                return false;
            }
        case 62U: // T3_10 table
            switch (t3) {
            case 13U: // LQD --VI[Is],VF[Ft]
                if (is != 0U) vi_[is] = static_cast<std::uint16_t>(vi_[is] - 1U);
                load_vector(ft, indexed_address(is));
                return true;
            case 14U: { // RSQRT Q,VF[Fs][Fsf]/sqrt(VF[Ft][Ftf])
                const float numerator = vu_float(reg_lane(fs, fsf));
                const float denominator = std::sqrt(std::max(0.0F, vu_float(reg_lane(ft, ftf))));
                q_ = normalized_result(denominator == 0.0F
                    ? std::copysign(std::numeric_limits<float>::max(), numerator)
                    : numerator / denominator);
                vi_[kRegQ] = q_;
                return true;
            }
            case 15U: { // ILWR VI[It],(VI[Is])
                if (it == 0U) return true;
                const std::uint32_t address = indexed_address(is);
                for (std::uint32_t lane = 0; lane < 4U; ++lane) {
                    if ((mask & (1U << lane)) == 0U) continue;
                    std::uint32_t word = 0U;
                    (void)read_data32((address + lane * 4U) & data_mask(), word);
                    vi_[it] = static_cast<std::uint16_t>(word);
                }
                return true;
            }
            default:
                return false;
            }
        case 63U: // T3_11 table
            switch (t3) {
            case 13U: // SQD --VI[It],VF[Fs]
                if (it != 0U) vi_[it] = static_cast<std::uint16_t>(vi_[it] - 1U);
                store_vector(fs, indexed_address(it));
                return true;
            case 14U: // WAITQ -- synchronous bring-up Q path has no pending latency.
            case 30U: // WAITP -- synchronous bring-up P path has no pending latency.
                return true;
            case 15U: // ISWR (VI[It]),VI[It]
                for (std::uint32_t lane = 0; lane < 4U; ++lane)
                    if ((mask & (1U << lane)) != 0U)
                        (void)write_data32((indexed_address(is) + lane * 4U) & data_mask(), vi_[it] & 0xFFFFU);
                return true;
            default:
                return false;
            }
        default:
            return false;
        }
    }
    case 32U: // B: TPC was advanced by eight bytes before lower-op decode.
        schedule_branch(micro_pc_ + static_cast<std::uint32_t>(sign_extend_11(instruction) * 8));
        return true;
    case 33U: // BAL
        vi_[it] = static_cast<std::uint16_t>((micro_pc_ + 8U) >> 3U);
        schedule_branch(micro_pc_ + static_cast<std::uint32_t>(sign_extend_11(instruction) * 8));
        return true;
    case 36U: // JR
        schedule_branch(static_cast<std::uint32_t>(vi_[is]) * 8U);
        return true;
    case 37U: // JALR
        vi_[it] = static_cast<std::uint16_t>((micro_pc_ + 8U) >> 3U);
        schedule_branch(static_cast<std::uint32_t>(vi_[is]) * 8U);
        return true;
    case 40U: // IBEQ
    case 41U: // IBNE
    case 44U: // IBLTZ
    case 45U: // IBGTZ
    case 46U: // IBLEZ
    case 47U: // IBGEZ: all relative branches target TPC + sign-extended Imm11*8.
        {
            const std::int16_t lhs = static_cast<std::int16_t>(vi_[is]);
            const std::int16_t rhs = static_cast<std::int16_t>(vi_[it]);
            bool take = false;
            if (op == 40U) take = lhs == rhs;
            if (op == 41U) take = lhs != rhs;
            if (op == 44U) take = lhs < 0;
            if (op == 45U) take = lhs > 0;
            if (op == 46U) take = lhs <= 0;
            if (op == 47U) take = lhs >= 0;
            if (take)
                schedule_branch(micro_pc_ + static_cast<std::uint32_t>(sign_extend_11(instruction) * 8));
        }
        return true;
    default:
        return false;
    }
}

VuStepStatus VectorUnit::step_micro() noexcept {
    if (!micro_running_ || program_bytes_ == 0U)
        return VuStepStatus::NotRunning;

    const std::uint32_t pc = micro_pc_ & program_mask() & ~7U;
    if (pc + 8U > program_bytes_)
        return VuStepStatus::ProgramFault;

    const auto read_word = [&](std::uint32_t address) {
        std::uint32_t result = 0U;
        for (unsigned b=0;b<4U;++b)
            result |= static_cast<std::uint32_t>(program_memory_[address+b])<<(b*8U);
        return result;
    };
    const std::uint32_t lower = read_word(pc);
    const std::uint32_t upper = read_word(pc+4U);
    micro_pc_ = (pc + 8U) & program_mask();
    ++micro_cycles_;

    if ((upper & 0x40000000U) != 0U)
        end_delay_ = 2U;

    const bool immediate_lower = (upper & 0x80000000U) != 0U;
    const bool upper_ok = execute_upper(upper);
    bool lower_ok = true;
    if (immediate_lower)
        vi_[kRegI] = lower; // I-bit: the lower word is the 32-bit immediate, not an opcode.
    else
        lower_ok = execute_lower(lower);
    if (!upper_ok || !lower_ok)
        return VuStepStatus::UnsupportedOpcode;

    if (branch_delay_ > 0U && --branch_delay_ == 0U) {
        micro_pc_ = branch_target_ & program_mask() & ~7U;
        if (delayed_branch_pending_) {
            branch_target_ = delayed_branch_target_;
            branch_delay_ = 1U; // Execute the first target instruction as the queued branch delay slot.
            delayed_branch_pending_ = false;
        }
    }

    if (end_delay_ > 0U && --end_delay_ == 0U) {
        micro_running_ = false;
        vi_[kRegVpuStat] &= ~1U;
        update_control_pc();
        return VuStepStatus::Ended;
    }

    update_control_pc();
    return VuStepStatus::Executed;
}

std::size_t VectorUnit::run_micro(std::size_t instruction_budget) noexcept {
    std::size_t executed = 0U;
    while (executed < instruction_budget && micro_running_) {
        const VuStepStatus status = step_micro();
        if (status == VuStepStatus::Executed || status == VuStepStatus::Ended)
            ++executed;
        else
            break;
    }
    return executed;
}

bool VectorUnit::read_data32(std::uint32_t address, std::uint32_t& value) const noexcept {
    if ((address & 3U) != 0U) return false;
    address &= data_mask();
    value = 0U;
    for (unsigned b=0;b<4U;++b)
        value |= static_cast<std::uint32_t>(data_memory_[(address+b)&data_mask()])<<(b*8U);
    return true;
}

bool VectorUnit::write_data32(std::uint32_t address, std::uint32_t value) noexcept {
    if ((address & 3U) != 0U) return false;
    address &= data_mask();
    for (unsigned b=0;b<4U;++b)
        data_memory_[(address+b)&data_mask()] = static_cast<std::uint8_t>(value>>(b*8U));
    return true;
}

bool VectorUnit::read_data128(std::uint32_t address, VuVector& value) const noexcept {
    if ((address & 15U) != 0U) return false;
    for(std::uint32_t lane=0;lane<4U;++lane)
        if(!read_data32((address+lane*4U)&data_mask(),value.lane[lane])) return false;
    return true;
}

bool VectorUnit::write_data128(std::uint32_t address, const VuVector& value) noexcept {
    if ((address & 15U) != 0U) return false;
    for(std::uint32_t lane=0;lane<4U;++lane)
        if(!write_data32((address+lane*4U)&data_mask(),value.lane[lane])) return false;
    return true;
}

} // namespace pcsx360
