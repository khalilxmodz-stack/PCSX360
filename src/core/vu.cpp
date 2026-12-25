#include "pcsx360/vu.hpp"

#include <utility>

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


float vu_ef_atan(float value) noexcept {
    constexpr float c[9] = {
        0.999999344348907F, -0.333298563957214F, 0.199465364217758F,
        -0.139085337519646F, 0.096420042216778F, -0.055909886956215F,
        0.021861229091883F, -0.004054057877511F, 0.785398185253143F
    };
    float result = c[0] * value;
    for (int power = 3, i = 1; i <= 7; ++i, power += 2)
        result += c[i] * std::pow(value, static_cast<float>(power));
    return result + c[8];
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
    vif_top_ = 0U;
    vif_itop_ = 0U;
    mac_flags_ = 0U;
    status_flags_ = 0U;
    clip_flags_ = 0U;
    data_memory_.fill(0U);
    program_memory_.fill(0U);
    program_bytes_ = 0U;
    program_loaded_ = false;
    micro_pc_ = 0U;
    branch_delay_ = 0U;
    branch_target_ = 0U;
    delayed_branch_target_ = 0U;
    delayed_branch_pending_ = false;
    end_delay_ = 0U;
    micro_cycles_ = 0U;
    micro_running_ = false;
    m_flag_pending_ = false;
    q_pipeline_ = {};
    p_pipeline_ = {};
    for (auto& lanes : vf_ready_cycles_) lanes.fill(0U);
    vi_ready_cycles_.fill(0U);
    xgkick_queue_.clear();
    xgkick_status_ = GifDecodeStatus::InvalidMemory;
    next_xgkick_id_ = 1U;
    xgkick_ready_cycle_ = 0U;
    vf_[0].lane = {0U, 0U, 0U, 0x3F800000U};
    vi_[kRegR] = 0x3F800000U;
    if (vu1_ && vpu_stat_owner_ != nullptr)
        vpu_stat_register() &= ~(0x0100U | 0x0200U | 0x0400U | (1U << 12U));
    else
        vi_[kRegVpuStat] = 0U;
}

std::uint32_t& VectorUnit::vpu_stat_register() noexcept {
    return vu1_ && vpu_stat_owner_ != nullptr
        ? vpu_stat_owner_->vi_[kRegVpuStat] : vi_[kRegVpuStat];
}

const std::uint32_t& VectorUnit::vpu_stat_register() const noexcept {
    return vu1_ && vpu_stat_owner_ != nullptr
        ? vpu_stat_owner_->vi_[kRegVpuStat] : vi_[kRegVpuStat];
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
    if (index != 0U) {
        vf_[index] = value;
        vf_ready_cycles_[index].fill(0U);
    }
}

std::uint16_t VectorUnit::vi(std::uint32_t index) const noexcept {
    index &= 31U;
    return static_cast<std::uint16_t>(
        index == kRegVpuStat ? vpu_stat_register() : vi_[index]);
}

void VectorUnit::set_vi(std::uint32_t index, std::uint16_t value) noexcept {
    index &= 31U;
    if (index != 0U) {
        vi_[index] = value;
        vi_ready_cycles_[index] = 0U;
        if (index == kRegStatus) status_flags_ = value & 0x0FFFU;
        if (index == kRegClip) clip_flags_ = value & 0x00FFFFFFU;
    }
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
    case kRegVpuStat: return vpu_stat_register();
    default: return vi_[index];
    }
}

void VectorUnit::set_control(std::uint32_t index, std::uint32_t value) noexcept {
    index &= 31U;
    if (index == 0U || index == kRegMac || index == kRegTpc || index == kRegVpuStat)
        return; // read-only control registers.
    switch (index) {
    case kRegStatus:
        status_flags_ = value & 0x0FFFU;
        vi_[index] = status_flags_;
        break;
    case kRegClip:
        clip_flags_ = value & 0xFFFFFFU;
        vi_[index] = clip_flags_;
        break;
    case kRegR:
        vi_[index] = (value & 0x7FFFFFU) | 0x3F800000U;
        break;
    case kRegQ: q_ = value; vi_[index] = value; q_pipeline_.pending = false; break;
    case kRegP: p_ = value; vi_[index] = value; p_pipeline_.pending = false; break;
    case kRegFbrst:
        vi_[index] = value & 0x0C0CU;
        if ((value & 0x2U) != 0U) {
            micro_running_ = false;
            vpu_stat_register() &= ~(vu1_ ? 0x0100U : 0x0001U);
        }
        break;
    default:
        vi_[index] = value;
        break;
    }
}


void VectorUnit::retire_pipelines() noexcept {
    if (q_pipeline_.pending && micro_cycles_ >= q_pipeline_.ready_cycle) {
        q_ = q_pipeline_.value;
        status_flags_ = (status_flags_ & 0x0FCFU) | (q_pipeline_.status & 0x0C30U);
        q_pipeline_.pending = false;
        update_status_mirror();
    }
    if (p_pipeline_.pending && micro_cycles_ >= p_pipeline_.ready_cycle) {
        p_ = p_pipeline_.value;
        p_pipeline_.pending = false;
        update_status_mirror();
    }
}

void VectorUnit::flush_pipelines() noexcept {
    if (q_pipeline_.pending) micro_cycles_ = std::max(micro_cycles_, q_pipeline_.ready_cycle);
    if (p_pipeline_.pending) micro_cycles_ = std::max(micro_cycles_, p_pipeline_.ready_cycle);
    wait_for_xgkick();
    retire_pipelines();
}

void VectorUnit::wait_for_xgkick() noexcept {
    if (micro_cycles_ < xgkick_ready_cycle_)
        micro_cycles_ = xgkick_ready_cycle_;
    retire_pipelines();
}

void VectorUnit::wait_for_q() noexcept {
    if (q_pipeline_.pending) micro_cycles_ = std::max(micro_cycles_, q_pipeline_.ready_cycle);
    retire_pipelines();
}

void VectorUnit::wait_for_p() noexcept {
    if (p_pipeline_.pending) micro_cycles_ = std::max(micro_cycles_, p_pipeline_.ready_cycle);
    retire_pipelines();
}

void VectorUnit::wait_for_q_before_issue() noexcept {
    if (q_pipeline_.pending && micro_cycles_ < q_pipeline_.ready_cycle)
        micro_cycles_ = q_pipeline_.ready_cycle - 1U;
    retire_pipelines();
}

void VectorUnit::wait_for_p_before_issue() noexcept {
    if (p_pipeline_.pending && micro_cycles_ < p_pipeline_.ready_cycle)
        micro_cycles_ = p_pipeline_.ready_cycle - 1U;
    retire_pipelines();
}

void VectorUnit::schedule_q_result(std::uint32_t value, std::uint32_t status,
                                   std::uint32_t latency) noexcept {
    wait_for_q();
    q_pipeline_ = {value, status, micro_cycles_ + latency, true};
}

void VectorUnit::schedule_p_result(std::uint32_t value, std::uint32_t latency) noexcept {
    wait_for_p();
    p_pipeline_ = {value, 0U, micro_cycles_ + latency, true};
}

void VectorUnit::wait_for_vf_read(std::uint32_t reg, std::uint32_t lane_mask) noexcept {
    reg &= 31U;
    if (reg == 0U) return;
    std::uint64_t ready = micro_cycles_;
    for (std::uint32_t lane = 0; lane < 4U; ++lane)
        if ((lane_mask & (1U << lane)) != 0U)
            ready = std::max(ready, vf_ready_cycles_[reg][lane]);
    if (ready > micro_cycles_) micro_cycles_ = ready - 1U;
    retire_pipelines();
}

void VectorUnit::wait_for_vi_read(std::uint32_t reg) noexcept {
    reg &= 31U;
    if (reg == 0U) return;
    if (vi_ready_cycles_[reg] > micro_cycles_)
        micro_cycles_ = vi_ready_cycles_[reg] - 1U;
    retire_pipelines();
}

void VectorUnit::mark_vf_write(std::uint32_t reg, std::uint32_t lane_mask,
                               std::uint32_t latency) noexcept {
    reg &= 31U;
    if (reg == 0U) return;
    const std::uint64_t ready = micro_cycles_ + latency;
    for (std::uint32_t lane = 0; lane < 4U; ++lane)
        if ((lane_mask & (1U << lane)) != 0U)
            vf_ready_cycles_[reg][lane] = std::max(vf_ready_cycles_[reg][lane], ready);
}

void VectorUnit::mark_vi_write(std::uint32_t reg, std::uint32_t latency) noexcept {
    reg &= 31U;
    if (reg != 0U)
        vi_ready_cycles_[reg] = std::max(vi_ready_cycles_[reg], micro_cycles_ + latency);
}

std::uint32_t VectorUnit::xgkick_address() const noexcept {
    return xgkick_queue_.empty() ? 0U : xgkick_queue_.front().start_address;
}

const GifTransfer* VectorUnit::xgkick_transfer() const noexcept {
    return xgkick_queue_.empty() ? nullptr : &xgkick_queue_.front();
}

void VectorUnit::complete_xgkick() noexcept {
    if (!xgkick_queue_.empty())
        xgkick_queue_.erase(xgkick_queue_.begin());
    if (xgkick_queue_.empty()) vpu_stat_register() &= ~(1U << 12U);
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
    vi_[kRegStatus] = status_flags_ & 0x0FFFU;
    vi_[kRegMac] = mac_flags_;
    vi_[kRegClip] = clip_flags_;
    vi_[kRegQ] = q_;
    vi_[kRegP] = p_;
}

std::uint32_t VectorUnit::update_mac_lane(std::uint32_t lane, float value) noexcept {
    const std::uint32_t shift = 3U - (lane & 3U);
    const std::uint32_t bits = bits_to_float(value);
    const std::uint32_t exponent = (bits >> 23U) & 0xFFU;
    const std::uint32_t sign = bits & 0x80000000U;

    if (sign != 0U)
        mac_flags_ |= 0x0010U << shift;
    else
        mac_flags_ &= ~(0x0010U << shift);

    if (value == 0.0F) {
        mac_flags_ = (mac_flags_ & ~(0x1100U << shift)) | (0x0001U << shift);
        return bits;
    }

    if (exponent == 0U) {
        mac_flags_ = (mac_flags_ & ~(0x1000U << shift)) | (0x0101U << shift);
        return sign;
    }

    if (exponent == 0xFFU) {
        mac_flags_ = (mac_flags_ & ~(0x0101U << shift)) | (0x1000U << shift);
        return sign | 0x7F7FFFFFU;
    }

    mac_flags_ &= ~(0x1101U << shift);
    return bits;
}

void VectorUnit::update_status_from_mac() noexcept {
    std::uint32_t current = 0U;
    if ((mac_flags_ & 0x000FU) != 0U) current |= 0x1U;
    if ((mac_flags_ & 0x00F0U) != 0U) current |= 0x2U;
    if ((mac_flags_ & 0x0F00U) != 0U) current |= 0x4U;
    if ((mac_flags_ & 0xF000U) != 0U) current |= 0x8U;

    const std::uint32_t sticky = ((status_flags_ >> 6U) & 0x0FU) | current;
    status_flags_ = (status_flags_ & 0x0C30U) | current | (sticky << 6U);
    update_status_mirror();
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

    // The R5900 VU upper opcode table defines only slots 0x00-0x2F.
    if (op > 47U)
        return false;

    // An empty component mask is a true no-op. It must not clear MAC lanes or
    // rewrite current STATUS flags when the upper word is the all-zero encoding.
    if (mask == 0U)
        return true;

    if (op == 46U) { // OPMSUB updates X/Y/Z and their MAC flags.
        const float sx = vu_float(reg_lane(fs, 0U));
        const float sy = vu_float(reg_lane(fs, 1U));
        const float sz = vu_float(reg_lane(fs, 2U));
        const float tx = vu_float(reg_lane(ft, 0U));
        const float ty = vu_float(reg_lane(ft, 1U));
        const float tz = vu_float(reg_lane(ft, 2U));
        const float values[3] = {
            vu_float(acc_.lane[0]) - sy * tz,
            vu_float(acc_.lane[1]) - sz * tx,
            vu_float(acc_.lane[2]) - sx * ty
        };
        for (std::uint32_t lane = 0; lane < 3U; ++lane) {
            if ((mask & (1U << lane)) == 0U)
                continue;
            const std::uint32_t value = update_mac_lane(lane, values[lane]);
            if (fd != 0U)
                vf_[fd].lane[lane] = value;
        }
        update_status_from_mac();
        return true;
    }

    const bool min_max = (op >= 16U && op <= 23U) ||
                         op == 29U || op == 31U || op == 43U || op == 47U;
    if (min_max) {
        if (fd == 0U)
            return true;
        for (std::uint32_t lane = 0; lane < 4U; ++lane) {
            if ((mask & (1U << lane)) == 0U)
                continue;
            std::uint32_t rhs = 0U;
            if (op >= 16U && op <= 23U)
                rhs = reg_lane(ft, op & 3U);
            else if (op == 29U || op == 31U)
                rhs = vi_[kRegI];
            else
                rhs = reg_lane(ft, lane);
            const std::uint32_t lhs = reg_lane(fs, lane);
            const bool is_max = (op >= 16U && op <= 19U) || op == 29U || op == 43U;
            vf_[fd].lane[lane] = is_max ? fp_max(lhs, rhs) : fp_min(lhs, rhs);
        }
        return true;
    }

    const bool madd = (op >= 8U && op <= 11U) || op == 33U || op == 35U || op == 41U;
    const bool msub = (op >= 12U && op <= 15U) || op == 37U || op == 39U || op == 45U;
    const bool add = op <= 3U || op == 32U || op == 34U || op == 40U;
    const bool sub = (op >= 4U && op <= 7U) || op == 36U || op == 38U || op == 44U;
    const bool mul = (op >= 24U && op <= 28U) || op == 30U || op == 42U;
    if (!madd && !msub && !add && !sub && !mul)
        return false;

    const bool broadcast = op < 40U;
    std::uint32_t scalar = 0U;
    if (broadcast) {
        if (op <= 27U)
            scalar = reg_lane(ft, op & 3U);
        else if (op == 28U || op == 32U || op == 33U || op == 36U || op == 37U)
            scalar = q_;
        else
            scalar = vi_[kRegI];
    }

    for (std::uint32_t lane = 0; lane < 4U; ++lane) {
        if ((mask & (1U << lane)) == 0U) {
            mac_flags_ &= ~(0x1111U << (3U - lane));
            continue;
        }

        const float lhs = vu_float(reg_lane(fs, lane));
        const float rhs = vu_float(broadcast ? scalar : reg_lane(ft, lane));
        const float old_acc = vu_float(acc_.lane[lane]);
        float result = 0.0F;
        if (madd)
            result = old_acc + lhs * rhs;
        else if (msub)
            result = old_acc - lhs * rhs;
        else if (add)
            result = lhs + rhs;
        else if (sub)
            result = lhs - rhs;
        else
            result = lhs * rhs;

        const std::uint32_t value = update_mac_lane(lane, result);
        if (fd != 0U)
            vf_[fd].lane[lane] = value;
    }
    update_status_from_mac();
    return true;
}

bool VectorUnit::load_micro_program(std::span<const std::uint8_t> bytes,
                                    std::uint32_t start_pc) noexcept {
    if (bytes.empty() || bytes.size() > program_memory_size() ||
        (bytes.size() & 7U) != 0U || (start_pc & 7U) != 0U ||
        start_pc >= program_memory_size())
        return false;
    program_memory_.fill(0U);
    std::copy(bytes.begin(), bytes.end(), program_memory_.begin());
    program_bytes_ = static_cast<std::uint32_t>(bytes.size());
    program_loaded_ = true;
    start_micro(start_pc);
    return true;
}

bool VectorUnit::read_micro32(std::uint32_t address, std::uint32_t& value) const noexcept {
    if ((address & 3U) != 0U || address > program_memory_size() - 4U)
        return false;
    value = 0U;
    for (unsigned int byte = 0; byte < 4U; ++byte)
        value |= static_cast<std::uint32_t>(program_memory_[address + byte]) << (byte * 8U);
    return true;
}

bool VectorUnit::write_micro32(std::uint32_t address, std::uint32_t value) noexcept {
    if ((address & 3U) != 0U || address > program_memory_size() - 4U)
        return false;
    for (unsigned int byte = 0; byte < 4U; ++byte)
        program_memory_[address + byte] = static_cast<std::uint8_t>(value >> (byte * 8U));
    program_loaded_ = true;
    program_bytes_ = std::max(program_bytes_, address + 4U);
    return true;
}

void VectorUnit::start_micro(std::uint32_t start_pc) noexcept {
    micro_pc_ = start_pc & program_mask() & ~7U;
    branch_delay_ = 0U;
    branch_target_ = 0U;
    delayed_branch_target_ = 0U;
    delayed_branch_pending_ = false;
    end_delay_ = 0U;
    micro_running_ = program_loaded_;
    vi_[kRegTpc] = micro_pc_ >> 3U;
    const std::uint32_t busy_mask = vu1_ ? 0x0100U : 0x0001U;
    if (micro_running_)
        vpu_stat_register() |= busy_mask;
    else
        vpu_stat_register() &= ~busy_mask;
}

bool VectorUnit::execute_upper(std::uint32_t instruction) noexcept {
    const std::uint32_t op = instruction & 0x3FU;
    if (op < 48U)
        return execute_upper_op(instruction, op);
    if (op < 60U || op > 63U)
        return false;

    const std::uint32_t sub = (instruction >> 6U) & 31U;
    const std::uint32_t bank = op - 60U;
    const std::uint32_t fs = (instruction >> 11U) & 31U;
    const std::uint32_t ft = (instruction >> 16U) & 31U;
    const std::uint32_t mask = (instruction >> 21U) & 15U;

    // selector: 0..3 = broadcast VF lane, 4 = Q, 5 = I, 6 = matching VF lane.
    const auto scalar_for_lane = [&](std::uint32_t selector, std::uint32_t lane) {
        if (selector <= 3U) return reg_lane(ft, selector);
        if (selector == 4U) return q_;
        if (selector == 5U) return vi_[kRegI];
        return reg_lane(ft, lane);
    };
    const auto accumulate = [&](std::uint32_t mode, std::uint32_t selector) {
        bool updated = false;
        for (std::uint32_t lane = 0; lane < 4U; ++lane) {
            if ((mask & (1U << lane)) == 0U)
                continue;
            updated = true;
            const float lhs = vu_float(reg_lane(fs, lane));
            const float rhs = vu_float(scalar_for_lane(selector, lane));
            const float old_acc = vu_float(acc_.lane[lane]);
            float result = 0.0F;
            switch (mode) {
            case 0U: result = lhs + rhs; break;
            case 1U: result = lhs - rhs; break;
            case 2U: result = old_acc + lhs * rhs; break;
            case 3U: result = old_acc - lhs * rhs; break;
            default: result = lhs * rhs; break;
            }
            acc_.lane[lane] = update_mac_lane(lane, result);
        }
        if (updated)
            update_status_from_mac();
    };

    if (sub <= 3U) {
        accumulate(sub, bank);
        return true;
    }

    if (sub == 4U || sub == 5U) {
        if (ft == 0U)
            return true;
        constexpr std::uint32_t offsets[4] = {0U, 4U, 12U, 15U};
        const std::uint32_t offset = offsets[bank];
        for (std::uint32_t lane = 0; lane < 4U; ++lane) {
            if ((mask & (1U << lane)) == 0U)
                continue;
            const std::uint32_t source = reg_lane(fs, lane);
            if (sub == 4U) {
                const float converted = std::ldexp(
                    static_cast<float>(static_cast<std::int32_t>(source)),
                    -static_cast<int>(offset));
                vf_[ft].lane[lane] = normalized_result(converted);
            } else {
                const float scaled = std::ldexp(vu_float(source), static_cast<int>(offset));
                const std::uint32_t bits = bits_to_float(scaled);
                if ((bits & 0x7F800000U) >= 0x4F000000U)
                    vf_[ft].lane[lane] = (bits & 0x80000000U) != 0U ? 0x80000000U : 0x7FFFFFFFU;
                else
                    vf_[ft].lane[lane] = static_cast<std::uint32_t>(static_cast<std::int32_t>(scaled));
            }
        }
        return true;
    }

    if (sub == 6U) {
        accumulate(4U, bank);
        return true;
    }

    if (sub == 7U) {
        if (bank == 0U) {
            accumulate(4U, 4U); // MULAq
            return true;
        }
        if (bank == 1U) {
            if (ft != 0U)
                for (std::uint32_t lane = 0; lane < 4U; ++lane)
                    if ((mask & (1U << lane)) != 0U)
                        vf_[ft].lane[lane] = reg_lane(fs, lane) & 0x7FFFFFFFU;
            return true; // ABS
        }
        if (bank == 2U) {
            accumulate(4U, 5U); // MULAi
            return true;
        }

        std::uint32_t limit_bits = reg_lane(ft, 3U);
        const std::uint32_t limit = (limit_bits & 0x7F800000U) != 0U
            ? (limit_bits & 0x7FFFFFFFU) : 0x007FFFFFU;
        clip_flags_ = (clip_flags_ << 6U) & 0xFFFFFFU;
        for (std::uint32_t lane = 0; lane < 3U; ++lane) {
            const std::uint32_t value = reg_lane(fs, lane);
            if (static_cast<std::int32_t>(value) > static_cast<std::int32_t>(limit))
                clip_flags_ |= 1U << (lane * 2U);
            if (static_cast<std::int32_t>(value ^ 0x80000000U) > static_cast<std::int32_t>(limit))
                clip_flags_ |= 1U << (lane * 2U + 1U);
        }
        vi_[kRegClip] = clip_flags_;
        return true; // CLIP
    }

    if (sub == 8U || sub == 9U) {
        const bool add_form = sub == 8U;
        const std::uint32_t mode = (bank == 0U || bank == 2U)
            ? (add_form ? 0U : 1U)
            : (add_form ? 2U : 3U);
        const std::uint32_t selector = bank <= 1U ? 4U : 5U;
        accumulate(mode, selector);
        return true;
    }

    if (sub == 10U) {
        if (bank == 0U) accumulate(0U, 6U);
        else if (bank == 1U) accumulate(2U, 6U);
        else if (bank == 2U) accumulate(4U, 6U);
        else return false;
        return true;
    }

    if (sub == 11U) {
        if (bank == 0U) {
            accumulate(1U, 6U);
            return true;
        }
        if (bank == 1U) {
            accumulate(3U, 6U);
            return true;
        }
        if (bank == 2U) {
            const float x = vu_float(reg_lane(fs, 1U)) * vu_float(reg_lane(ft, 2U));
            const float y = vu_float(reg_lane(fs, 2U)) * vu_float(reg_lane(ft, 0U));
            const float z = vu_float(reg_lane(fs, 0U)) * vu_float(reg_lane(ft, 1U));
            acc_.lane[0] = update_mac_lane(0U, x);
            acc_.lane[1] = update_mac_lane(1U, y);
            acc_.lane[2] = update_mac_lane(2U, z);
            update_status_from_mac();
            return true;
        }
        return true; // The VU table defines this one slot as NOP.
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

    const auto schedule_efu = [&](float value, std::uint32_t latency) {
        schedule_p_result(normalized_result(value), latency);
    };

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
    case 16U: { // FCEQ: VI[1] = (CLIP == 24-bit immediate).
        const std::uint32_t immediate = instruction & 0x00FFFFFFU;
        vi_[1] = ((clip_flags_ & 0x00FFFFFFU) == immediate) ? 1U : 0U;
        return true;
    }
    case 17U: { // FCSET
        clip_flags_ = instruction & 0x00FFFFFFU;
        vi_[kRegClip] = clip_flags_;
        return true;
    }
    case 18U: { // FCAND
        const std::uint32_t immediate = instruction & 0x00FFFFFFU;
        vi_[1] = ((clip_flags_ & immediate) != 0U) ? 1U : 0U;
        return true;
    }
    case 19U: { // FCOR
        const std::uint32_t immediate = instruction & 0x00FFFFFFU;
        vi_[1] = ((clip_flags_ | immediate) == 0x00FFFFFFU) ? 1U : 0U;
        return true;
    }
    case 20U: { // FSEQ
        const std::uint32_t immediate = (((instruction >> 21U) & 1U) << 11U) |
                                        (instruction & 0x07FFU);
        if (it != 0U)
            vi_[it] = ((status_flags_ & 0x0FFFU) == immediate) ? 1U : 0U;
        return true;
    }
    case 21U: { // FSSET
        const std::uint32_t immediate = (((instruction >> 21U) & 1U) << 11U) |
                                        (instruction & 0x07FFU);
        status_flags_ = (immediate & 0x0FC0U) | (status_flags_ & 0x003FU);
        update_status_mirror();
        return true;
    }
    case 22U: { // FSAND
        const std::uint32_t immediate = (((instruction >> 21U) & 1U) << 11U) |
                                        (instruction & 0x07FFU);
        if (it != 0U)
            vi_[it] = static_cast<std::uint16_t>((status_flags_ & 0x0FFFU) & immediate);
        return true;
    }
    case 23U: { // FSOR
        const std::uint32_t immediate = (((instruction >> 21U) & 1U) << 11U) |
                                        (instruction & 0x07FFU);
        if (it != 0U)
            vi_[it] = static_cast<std::uint16_t>((status_flags_ & 0x0FFFU) | immediate);
        return true;
    }
    case 24U: // FMEQ
        if (it != 0U)
            vi_[it] = ((mac_flags_ & 0xFFFFU) == vi_[is]) ? 1U : 0U;
        return true;
    case 26U: // FMAND
        if (it != 0U)
            vi_[it] = static_cast<std::uint16_t>(vi_[is] & (mac_flags_ & 0xFFFFU));
        return true;
    case 27U: // FMOR
        if (it != 0U)
            vi_[it] = static_cast<std::uint16_t>((mac_flags_ & 0xFFFFU) | vi_[is]);
        return true;
    case 28U: // FCGET
        if (it != 0U)
            vi_[it] = static_cast<std::uint16_t>(clip_flags_ & 0x0FFFU);
        return true;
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
            case 14U: { // DIV Q,VF[Fs][Fsf]/VF[Ft][Ftf] (7-cycle FDIV pipe).
                const std::uint32_t numerator_bits = reg_lane(fs, fsf);
                const std::uint32_t denominator_bits = reg_lane(ft, ftf);
                const float numerator = vu_float(numerator_bits);
                const float denominator = vu_float(denominator_bits);
                std::uint32_t next_status = status_flags_ & ~0x30U;
                std::uint32_t result = 0U;
                if (denominator == 0.0F) {
                    next_status |= numerator == 0.0F ? 0x10U : 0x20U;
                    const bool negative = ((numerator_bits ^ denominator_bits) & 0x80000000U) != 0U;
                    result = negative ? 0xFF7FFFFFU : 0x7F7FFFFFU;
                } else {
                    result = normalized_result(numerator / denominator);
                }
                next_status |= (next_status & 0x30U) << 6U;
                schedule_q_result(result, next_status, 7U);
                return true;
            }
            case 15U: // MTIR VI[It],VF[Fs][Fsf]
                if (it != 0U) vi_[it] = static_cast<std::uint16_t>(reg_lane(fs, fsf));
                return true;
            case 16U: // RNEXT: advance 23-bit LFSR and copy R to selected VF lanes.
                vi_[kRegR] <<= 1U;
                vi_[kRegR] ^= ((vi_[kRegR] >> 5U) & 1U) ^ ((vi_[kRegR] >> 23U) & 1U);
                vi_[kRegR] = (vi_[kRegR] & 0x007FFFFFU) | 0x3F800000U;
                if (ft != 0U)
                    for (std::uint32_t lane = 0; lane < 4U; ++lane)
                        if ((mask & (1U << lane)) != 0U) vf_[ft].lane[lane] = vi_[kRegR];
                return true;
            case 25U: // MFP waits for the P/EFU pipeline before reading P.
                wait_for_p();
                if (ft != 0U)
                    for (std::uint32_t lane = 0; lane < 4U; ++lane)
                        if ((mask & (1U << lane)) != 0U) vf_[ft].lane[lane] = p_;
                return true;
            case 26U: // XTOP
                if (it != 0U) vi_[it] = vif_top_;
                return true;
            case 27U: // XGKICK reserves Path 1 transfer time after its issue cycle.
                if (vu1_) {
                    wait_for_xgkick();
                    const std::uint32_t address =
                        (static_cast<std::uint32_t>(vi_[is]) & 0x03FFU) * 16U;
                    GifTransfer transfer{};
                    try {
                        xgkick_status_ = GifPath1::decode(
                            std::span<const std::uint8_t>(data_memory_.data(), data_memory_size()),
                            address, transfer);
                        if (xgkick_status_ == GifDecodeStatus::Complete) {
                            transfer.id = next_xgkick_id_++;
                            xgkick_ready_cycle_ = micro_cycles_ +
                                static_cast<std::uint64_t>(transfer.qword_count) * 2U;
                            xgkick_queue_.push_back(std::move(transfer));
                            vpu_stat_register() |= 1U << 12U;
                        }
                    } catch (...) {
                        xgkick_status_ = GifDecodeStatus::ResourceLimit;
                    }
                }
                return true; // PCSX2 implements the VU0 slot as a no-op.
            case 28U: { // ESADD P = x*x + y*y + z*z (11 cycles).
                const float x = vu_float(reg_lane(fs, 0U));
                const float y = vu_float(reg_lane(fs, 1U));
                const float z = vu_float(reg_lane(fs, 2U));
                schedule_efu(x * x + y * y + z * z, 11U);
                return true;
            }
            case 29U: { // EATANxy P (54 cycles).
                const float x = vu_float(reg_lane(fs, 0U));
                const float y = vu_float(reg_lane(fs, 1U));
                schedule_efu(x == 0.0F ? 0.0F : vu_ef_atan(y / x), 54U);
                return true;
            }
            case 30U: { // ESQRT P (12 cycles).
                float value = vu_float(reg_lane(fs, fsf));
                if (value >= 0.0F) value = std::sqrt(value);
                schedule_efu(value, 12U);
                return true;
            }
            case 31U: { // ESIN P, VU polynomial approximation (29 cycles).
                const float x = vu_float(reg_lane(fs, fsf));
                constexpr float c[5] = {1.0F, -0.166666567325592F, 0.008333025500178F,
                                         -0.000198074136279F, 0.000002601886990F};
                float value = 0.0F;
                for (int power = 1, i = 0; i < 5; ++i, power += 2)
                    value += c[i] * std::pow(x, static_cast<float>(power));
                schedule_efu(value, 29U);
                return true;
            }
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
            case 14U: { // SQRT Q,VF[Ft][Ftf] (7-cycle FDIV pipe).
                const std::uint32_t operand_bits = reg_lane(ft, ftf);
                const float operand = vu_float(operand_bits);
                std::uint32_t next_status = status_flags_ & ~0x30U;
                if ((operand_bits & 0x80000000U) != 0U)
                    next_status |= 0x10U;
                next_status |= (next_status & 0x30U) << 6U;
                schedule_q_result(normalized_result(std::sqrt(std::fabs(operand))), next_status, 7U);
                return true;
            }
            case 15U: // MFIR VFt,VI[Is]
                if (ft != 0U) {
                    const std::uint32_t value = static_cast<std::uint32_t>(
                        static_cast<std::int32_t>(static_cast<std::int16_t>(vi_[is])));
                    for (std::uint32_t lane = 0; lane < 4U; ++lane)
                        if ((mask & (1U << lane)) != 0U) vf_[ft].lane[lane] = value;
                }
                return true;
            case 16U: // RGET
                if (ft != 0U)
                    for (std::uint32_t lane = 0; lane < 4U; ++lane)
                        if ((mask & (1U << lane)) != 0U) vf_[ft].lane[lane] = vi_[kRegR];
                return true;
            case 26U: // XITOP
                if (it != 0U) vi_[it] = static_cast<std::uint16_t>(vif_itop_ & (vu1_ ? 0x03FFU : 0x00FFU));
                return true;
            case 28U: { // ERSADD P = 1/(x*x+y*y+z*z), zero maps to zero.
                const float x = vu_float(reg_lane(fs, 0U));
                const float y = vu_float(reg_lane(fs, 1U));
                const float z = vu_float(reg_lane(fs, 2U));
                const float sum = x * x + y * y + z * z;
                schedule_efu(sum == 0.0F ? 0.0F : 1.0F / sum, 18U);
                return true;
            }
            case 29U: { // EATANxz P (54 cycles).
                const float x = vu_float(reg_lane(fs, 0U));
                const float z = vu_float(reg_lane(fs, 2U));
                schedule_efu(x == 0.0F ? 0.0F : vu_ef_atan(z / x), 54U);
                return true;
            }
            case 30U: { // ERSQRT P (18 cycles).
                float value = vu_float(reg_lane(fs, fsf));
                if (value >= 0.0F) {
                    value = std::sqrt(value);
                    if (value != 0.0F) value = 1.0F / value;
                }
                schedule_efu(value, 18U);
                return true;
            }
            case 31U: // EATAN P (54 cycles).
                schedule_efu(vu_ef_atan(vu_float(reg_lane(fs, fsf))), 54U);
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
            case 14U: { // RSQRT Q,VF[Fs][Fsf]/sqrt(abs(VF[Ft][Ftf])) (13 cycles).
                const std::uint32_t numerator_bits = reg_lane(fs, fsf);
                const std::uint32_t denominator_bits = reg_lane(ft, ftf);
                const float numerator = vu_float(numerator_bits);
                const float operand = vu_float(denominator_bits);
                std::uint32_t next_status = status_flags_ & ~0x30U;
                if ((denominator_bits & 0x80000000U) != 0U)
                    next_status |= 0x10U;
                std::uint32_t result = 0U;
                if (operand == 0.0F) {
                    next_status |= numerator == 0.0F ? 0x10U : 0x20U;
                    result = (numerator_bits & 0x80000000U) | 0x7F7FFFFFU;
                } else {
                    result = normalized_result(numerator / std::sqrt(std::fabs(operand)));
                }
                next_status |= (next_status & 0x30U) << 6U;
                schedule_q_result(result, next_status, 13U);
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
            case 16U: // RINIT
                vi_[kRegR] = 0x3F800000U | (reg_lane(fs, fsf) & 0x007FFFFFU);
                return true;
            case 28U: { // ELENG P = sqrt(x*x+y*y+z*z) (18 cycles).
                const float x = vu_float(reg_lane(fs, 0U));
                const float y = vu_float(reg_lane(fs, 1U));
                const float z = vu_float(reg_lane(fs, 2U));
                schedule_efu(std::sqrt(x * x + y * y + z * z), 18U);
                return true;
            }
            case 29U: { // ESUM P = x+y+z+w (12 cycles).
                float sum = 0.0F;
                for (std::uint32_t lane = 0; lane < 4U; ++lane)
                    sum += vu_float(reg_lane(fs, lane));
                schedule_efu(sum, 12U);
                return true;
            }
            case 30U: { // ERCPR P = 1/VF[Fs][Fsf], zero maps to zero.
                const float value = vu_float(reg_lane(fs, fsf));
                schedule_efu(value == 0.0F ? 0.0F : 1.0F / value, 12U);
                return true;
            }
            case 31U: { // EEXP P (44-cycle VU polynomial approximation).
                const float x = vu_float(reg_lane(fs, fsf));
                constexpr float c[6] = {0.249998688697815F, 0.031257584691048F,
                                         0.002591371303424F, 0.000171562001924F,
                                         0.000005430199963F, 0.000000690600018F};
                float polynomial = 1.0F;
                for (int power = 1; power <= 6; ++power)
                    polynomial += c[power - 1] * std::pow(x, static_cast<float>(power));
                const float fourth_power = std::pow(polynomial, 4.0F);
                schedule_efu(fourth_power == 0.0F ? 0.0F : 1.0F / fourth_power, 44U);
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
            case 14U: // WAITQ drains the FDIV pipe.
                wait_for_q();
                return true;
            case 28U: { // ERLENG P = 1/sqrt(x*x+y*y+z*z) (24 cycles).
                const float x = vu_float(reg_lane(fs, 0U));
                const float y = vu_float(reg_lane(fs, 1U));
                const float z = vu_float(reg_lane(fs, 2U));
                const float length = std::sqrt(x * x + y * y + z * z);
                schedule_efu(length == 0.0F ? 0.0F : 1.0F / length, 24U);
                return true;
            }
            case 30U: // WAITP drains the EFU pipe.
                wait_for_p();
                return true;
            case 15U: // ISWR (VI[Is]),VI[It]
                for (std::uint32_t lane = 0; lane < 4U; ++lane)
                    if ((mask & (1U << lane)) != 0U)
                        (void)write_data32((indexed_address(is) + lane * 4U) & data_mask(), vi_[it] & 0xFFFFU);
                return true;
            case 16U: // RXOR
                vi_[kRegR] = 0x3F800000U |
                    ((vi_[kRegR] ^ reg_lane(fs, fsf)) & 0x007FFFFFU);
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
    if (!micro_running_ || !program_loaded_)
        return VuStepStatus::NotRunning;

    const std::uint32_t pc = micro_pc_ & program_mask() & ~7U;
    std::uint32_t lower = 0U;
    std::uint32_t upper = 0U;
    if (!read_micro32(pc, lower) || !read_micro32(pc + 4U, upper))
        return VuStepStatus::ProgramFault;

    const bool immediate_lower = (upper & 0x80000000U) != 0U;
    const std::uint32_t upper_op = upper & 0x3FU;
    const std::uint32_t upper_fs = (upper >> 11U) & 31U;
    const std::uint32_t upper_ft = (upper >> 16U) & 31U;
    const std::uint32_t upper_fd = (upper >> 6U) & 31U;
    const std::uint32_t upper_mask = (upper >> 21U) & 15U;

    // Read-after-write interlocks are resolved before issuing either half.
    if (upper_mask != 0U && upper_op < 48U) {
        wait_for_vf_read(upper_fs, upper_mask);
        if (upper_op <= 27U) {
            wait_for_vf_read(upper_ft, 1U << (upper_op & 3U));
        } else if (upper_op == 28U || upper_op == 32U || upper_op == 33U ||
                   upper_op == 36U || upper_op == 37U) {
            wait_for_q_before_issue();
        } else if (upper_op < 40U) {
            wait_for_vi_read(kRegI);
        } else {
            wait_for_vf_read(upper_ft, upper_mask);
        }
    } else if (upper_op >= 60U) {
        const std::uint32_t sub = (upper >> 6U) & 31U;
        const std::uint32_t bank = upper_op - 60U;
        switch (sub) {
        case 0U: case 1U: case 2U: case 3U: case 6U:
            wait_for_vf_read(upper_fs, upper_mask);
            wait_for_vf_read(upper_ft, 1U << bank);
            break;
        case 4U: case 5U:
            wait_for_vf_read(upper_fs, upper_mask);
            break;
        case 7U:
            if (bank == 0U) {
                wait_for_vf_read(upper_fs, upper_mask);
                wait_for_q_before_issue();
            } else if (bank == 1U) {
                wait_for_vf_read(upper_fs, upper_mask);
            } else if (bank == 2U) {
                wait_for_vf_read(upper_fs, upper_mask);
                wait_for_vi_read(kRegI);
            } else {
                wait_for_vf_read(upper_fs, 0x07U);
                wait_for_vf_read(upper_ft, 0x08U);
                wait_for_vi_read(kRegClip);
            }
            break;
        case 8U: case 9U:
            wait_for_vf_read(upper_fs, upper_mask);
            if (bank <= 1U) wait_for_q_before_issue();
            else wait_for_vi_read(kRegI);
            break;
        case 10U:
            if (bank <= 2U) {
                wait_for_vf_read(upper_fs, upper_mask);
                wait_for_vf_read(upper_ft, upper_mask);
            }
            break;
        case 11U:
            if (bank <= 1U) {
                wait_for_vf_read(upper_fs, upper_mask);
                wait_for_vf_read(upper_ft, upper_mask);
            } else if (bank == 2U) {
                wait_for_vf_read(upper_fs, 0x07U);
                wait_for_vf_read(upper_ft, 0x07U);
            }
            break;
        default:
            break;
        }
    }

    const auto lower_reads_vf = [](std::uint32_t instruction, std::uint32_t reg) {
        const std::uint32_t op = (instruction >> 25U) & 0x7FU;
        const std::uint32_t fs = (instruction >> 11U) & 31U;
        const std::uint32_t ft = (instruction >> 16U) & 31U;
        const std::uint32_t sub = (instruction >> 6U) & 31U;
        const std::uint32_t function = instruction & 0x3FU;
        if (op == 1U) return fs == reg; // SQ
        if (op != 60U) return false;
        switch (function) {
        case 60U:
            if (sub == 12U || sub == 15U || (sub >= 28U && sub <= 31U))
                return fs == reg;
            if (sub == 14U) return fs == reg || ft == reg;
            return false;
        case 61U:
            if (sub == 12U || sub == 13U || (sub >= 28U && sub <= 31U))
                return fs == reg;
            if (sub == 14U) return ft == reg;
            return false;
        case 62U:
            if (sub == 14U) return fs == reg || ft == reg;
            if (sub == 16U || (sub >= 28U && sub <= 31U))
                return fs == reg;
            return false;
        case 63U:
            return sub == 13U || sub == 16U || sub == 28U ? fs == reg : false;
        default:
            return false;
        }
    };

    if (!immediate_lower) {
        const std::uint32_t lower_op = (lower >> 25U) & 0x7FU;
        const std::uint32_t fs = (lower >> 11U) & 31U;
        const std::uint32_t ft = (lower >> 16U) & 31U;
        const std::uint32_t sub = (lower >> 6U) & 31U;
        const std::uint32_t is = fs & 15U;
        const std::uint32_t it = ft & 15U;
        switch (lower_op) {
        case 0U:
        case 4U:
        case 8U:
        case 9U:
            wait_for_vi_read(is);
            break;
        case 1U:
            wait_for_vf_read(fs);
            wait_for_vi_read(it);
            break;
        case 5U:
            wait_for_vi_read(is);
            wait_for_vi_read(it);
            break;
        case 16U: case 18U: case 19U: case 28U:
            wait_for_vi_read(kRegClip);
            break;
        case 20U: case 22U: case 23U:
            wait_for_vi_read(kRegStatus);
            break;
        case 24U: case 26U: case 27U:
            wait_for_vi_read(kRegMac);
            wait_for_vi_read(is);
            break;
        case 60U: {
            const std::uint32_t function = lower & 0x3FU;
            if (function == 48U || function == 49U || function == 52U || function == 53U) {
                wait_for_vi_read(is);
                wait_for_vi_read(it);
            } else if (function == 50U) {
                wait_for_vi_read(is);
            } else {
                switch (function) {
                case 60U:
                    if (sub == 12U) wait_for_vf_read(fs);
                    else if (sub == 13U) wait_for_vi_read(is);
                    else if (sub == 14U) {
                        wait_for_vf_read(fs, 1U << ((lower >> 21U) & 3U));
                        wait_for_vf_read(ft, 1U << ((lower >> 23U) & 3U));
                    } else if (sub == 15U) {
                        wait_for_vf_read(fs, 1U << ((lower >> 21U) & 3U));
                    } else if (sub == 25U) {
                        wait_for_p_before_issue();
                    } else if (sub == 27U) {
                        wait_for_vi_read(is);
                    } else if (sub == 28U || sub == 29U) {
                        wait_for_vf_read(fs, 0x07U);
                    } else if (sub == 30U || sub == 31U) {
                        wait_for_vf_read(fs, 1U << ((lower >> 21U) & 3U));
                    }
                    break;
                case 61U:
                    if (sub == 12U || sub == 13U) wait_for_vf_read(fs);
                    if (sub == 13U) wait_for_vi_read(it);
                    else if (sub == 14U)
                        wait_for_vf_read(ft, 1U << ((lower >> 23U) & 3U));
                    else if (sub == 15U)
                        wait_for_vi_read(is);
                    else if (sub == 28U || sub == 29U)
                        wait_for_vf_read(fs, 0x07U);
                    else if (sub == 30U || sub == 31U)
                        wait_for_vf_read(fs, 1U << ((lower >> 21U) & 3U));
                    break;
                case 62U:
                    if (sub == 13U || sub == 15U) wait_for_vi_read(is);
                    else if (sub == 14U) {
                        wait_for_vf_read(fs, 1U << ((lower >> 21U) & 3U));
                        wait_for_vf_read(ft, 1U << ((lower >> 23U) & 3U));
                    } else if (sub == 16U) {
                        wait_for_vf_read(fs, 1U << ((lower >> 21U) & 3U));
                    } else if (sub == 28U || sub == 29U) {
                        wait_for_vf_read(fs, 0x07U);
                    } else if (sub == 30U || sub == 31U) {
                        wait_for_vf_read(fs, 1U << ((lower >> 21U) & 3U));
                    }
                    break;
                case 63U:
                    if (sub == 13U) {
                        wait_for_vf_read(fs);
                        wait_for_vi_read(it);
                    } else if (sub == 15U) {
                        wait_for_vi_read(is);
                        wait_for_vi_read(it);
                    } else if (sub == 16U) {
                        wait_for_vf_read(fs, 1U << ((lower >> 21U) & 3U));
                    } else if (sub == 28U) {
                        wait_for_vf_read(fs, 0x07U);
                    }
                    break;
                default:
                    break;
                }
            }
            break;
        }
        case 36U: case 37U:
            wait_for_vi_read(is);
            break;
        case 40U: case 41U: case 44U: case 45U: case 46U: case 47U:
            wait_for_vi_read(is);
            if (lower_op == 40U || lower_op == 41U) wait_for_vi_read(it);
            break;
        default:
            break;
        }
    }

    micro_pc_ = (pc + 8U) & program_mask();
    ++micro_cycles_;
    retire_pipelines();
    m_flag_pending_ = false;

    if ((upper & 0x40000000U) != 0U)
        end_delay_ = 2U;

    // M yields VU0 execution without ending the microprogram. D/T trigger
    // their independent interrupt classes only when enabled in FBRST.
    if (!vu1_ && (upper & 0x20000000U) != 0U)
        m_flag_pending_ = true;
    const std::uint32_t fbrst = vi_[kRegFbrst];
    if ((upper & 0x10000000U) != 0U) {
        const std::uint32_t enable = vu1_ ? 0x0400U : 0x0004U;
        if ((fbrst & enable) != 0U) {
            vpu_stat_register() |= vu1_ ? 0x0200U : 0x0002U;
            end_delay_ = 1U;
        }
    }
    if ((upper & 0x08000000U) != 0U) {
        const std::uint32_t enable = vu1_ ? 0x0800U : 0x0008U;
        if ((fbrst & enable) != 0U) {
            vpu_stat_register() |= vu1_ ? 0x0400U : 0x0004U;
            end_delay_ = 1U;
        }
    }

    bool upper_writes_vf = false;
    std::uint32_t upper_dest = 0U;
    if (upper_op < 48U && upper_mask != 0U) {
        upper_writes_vf = upper_fd != 0U;
        upper_dest = upper_fd;
    } else if (upper_op >= 60U) {
        const std::uint32_t sub = (upper >> 6U) & 31U;
        const std::uint32_t bank = upper_op - 60U;
        upper_writes_vf = upper_ft != 0U &&
            (sub == 4U || sub == 5U || (sub == 7U && bank == 1U));
        upper_dest = upper_ft;
    }

    const bool lower_reads_upper_dest =
        !immediate_lower && upper_writes_vf && lower_reads_vf(lower, upper_dest);
    VuVector old_upper_dest{};
    if (lower_reads_upper_dest)
        old_upper_dest = vf_[upper_dest];

    const bool upper_ok = execute_upper(upper);
    VuVector upper_result{};
    if (upper_writes_vf)
        upper_result = vf_[upper_dest];
    if (lower_reads_upper_dest)
        vf_[upper_dest] = old_upper_dest;

    bool lower_ok = true;
    if (immediate_lower)
        vi_[kRegI] = lower;
    else
        lower_ok = execute_lower(lower);

    if (lower_reads_upper_dest)
        vf_[upper_dest] = upper_result;
    if (!upper_ok || !lower_ok)
        return VuStepStatus::UnsupportedOpcode;

    // The upper FMAC writes become readable after four cycles. Flag-register
    // dependencies use the same commit window as the corresponding FMAC.
    if (upper_op < 48U && upper_mask != 0U) {
        if (upper_fd != 0U)
            mark_vf_write(upper_fd, upper_mask, 4U);
        mark_vi_write(kRegMac, 4U);
        mark_vi_write(kRegStatus, 4U);
    } else if (upper_op >= 60U) {
        const std::uint32_t sub = (upper >> 6U) & 31U;
        const std::uint32_t bank = upper_op - 60U;
        if (upper_writes_vf)
            mark_vf_write(upper_dest, upper_mask, 4U);
        if (sub == 7U && bank == 3U)
            mark_vi_write(kRegClip, 4U);
    }

    if (!immediate_lower) {
        const std::uint32_t lower_op = (lower >> 25U) & 0x7FU;
        const std::uint32_t ft = (lower >> 16U) & 31U;
        const std::uint32_t sub = (lower >> 6U) & 31U;
        const std::uint32_t mask = (lower >> 21U) & 15U;
        const std::uint32_t it = ft & 15U;
        const std::uint32_t id = (lower >> 6U) & 15U;

        if (lower_op == 16U || lower_op == 18U || lower_op == 19U)
            mark_vi_write(1U, 1U);
        if (lower_op == 17U) mark_vi_write(kRegClip, 4U); // FCSET.
        if (lower_op == 21U) mark_vi_write(kRegStatus, 4U); // FSSET.
        if (lower_op == 4U || lower_op == 8U || lower_op == 9U ||
            lower_op == 20U || lower_op == 22U || lower_op == 23U ||
            lower_op == 24U || lower_op == 26U || lower_op == 27U || lower_op == 28U ||
            lower_op == 37U)
            mark_vi_write(it, 1U);
        if (lower_op == 33U)
            mark_vi_write(it, 1U);
        if (lower_op == 0U)
            mark_vf_write(ft, mask, 1U);

        if (lower_op == 60U) {
            const std::uint32_t function = lower & 0x3FU;
            if (function == 48U || function == 49U || function == 52U || function == 53U)
                mark_vi_write(id, 1U);
            else if (function == 50U)
                mark_vi_write(it, 1U);
            else {
                switch (function) {
                case 60U:
                    if (sub == 13U) {
                        mark_vi_write((lower >> 11U) & 15U, 1U);
                        mark_vf_write(ft, mask, 1U);
                    } else if (sub == 15U) {
                        mark_vi_write(it, 1U);
                    } else if (sub == 16U) {
                        mark_vf_write(ft, mask, 1U);
                        mark_vi_write(kRegR, 1U);
                    } else if (sub == 25U) {
                        mark_vf_write(ft, mask, 1U);
                    } else if (sub == 26U) {
                        mark_vi_write(it, 1U);
                    } else if (sub >= 28U) {
                        mark_vi_write(kRegP, 1U);
                    }
                    break;
                case 61U:
                    if (sub == 12U || sub == 15U || sub == 16U)
                        mark_vf_write(ft, mask, 1U);
                    else if (sub == 13U || sub == 26U)
                        mark_vi_write(it, 1U);
                    else if (sub >= 28U)
                        mark_vi_write(kRegP, 1U);
                    break;
                case 62U:
                    if (sub == 13U) {
                        mark_vi_write((lower >> 11U) & 15U, 1U);
                        mark_vf_write(ft, mask, 1U);
                    } else if (sub == 15U) {
                        mark_vi_write(it, 1U);
                    } else if (sub == 16U) {
                        mark_vi_write(kRegR, 1U);
                    } else if (sub >= 28U) {
                        mark_vi_write(kRegP, 1U);
                    }
                    break;
                case 63U:
                    if (sub == 13U) mark_vi_write(it, 1U);
                    else if (sub == 16U) mark_vi_write(kRegR, 1U);
                    else if (sub == 28U) mark_vi_write(kRegP, 1U);
                    break;
                default:
                    break;
                }
            }
        }
    }

    if (branch_delay_ > 0U && --branch_delay_ == 0U) {
        micro_pc_ = branch_target_ & program_mask() & ~7U;
        if (delayed_branch_pending_) {
            branch_target_ = delayed_branch_target_;
            branch_delay_ = 1U;
            delayed_branch_pending_ = false;
        }
    }

    if (end_delay_ > 0U && --end_delay_ == 0U) {
        flush_pipelines();
        micro_running_ = false;
        vpu_stat_register() &= ~(vu1_ ? 0x0100U : 0x0001U);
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
        if (m_flag_pending_)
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
