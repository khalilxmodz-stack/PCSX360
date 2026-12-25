#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include "pcsx360/gif.hpp"
#include <span>
#include <vector>

namespace pcsx360 {

struct VuVector final {
    std::array<std::uint32_t, 4> lane{};

    [[nodiscard]] std::uint32_t& operator[](std::size_t index) noexcept { return lane[index]; }
    [[nodiscard]] const std::uint32_t& operator[](std::size_t index) const noexcept { return lane[index]; }
};

enum class VuStepStatus : std::uint8_t {
    Executed,
    Ended,
    NotRunning,
    UnsupportedOpcode,
    ProgramFault,
};

class VectorUnit final {
public:
    static constexpr std::size_t kVu0DataBytes = 0x1000U;
    static constexpr std::size_t kVu0ProgramBytes = 0x1000U;
    static constexpr std::size_t kVu1DataBytes = 0x4000U;
    static constexpr std::size_t kVu1ProgramBytes = 0x4000U;

    explicit VectorUnit(bool vu1 = false);

    void reset() noexcept;
    void set_vpu_stat_owner(VectorUnit* owner) noexcept { vpu_stat_owner_ = vu1_ ? owner : nullptr; }
    [[nodiscard]] bool is_vu1() const noexcept { return vu1_; }
    void set_vif_top(std::uint16_t value) noexcept { vif_top_ = value; }
    void set_vif_itop(std::uint16_t value) noexcept { vif_itop_ = value; }
    [[nodiscard]] std::size_t data_memory_size() const noexcept;
    [[nodiscard]] std::size_t program_memory_size() const noexcept;

    [[nodiscard]] const VuVector& vf(std::uint32_t index) const noexcept;
    void set_vf(std::uint32_t index, const VuVector& value) noexcept;
    [[nodiscard]] std::uint16_t vi(std::uint32_t index) const noexcept;
    void set_vi(std::uint32_t index, std::uint16_t value) noexcept;
    [[nodiscard]] std::uint32_t control(std::uint32_t index) const noexcept;
    void set_control(std::uint32_t index, std::uint32_t value) noexcept;
    [[nodiscard]] const VuVector& accumulator() const noexcept { return acc_; }
    [[nodiscard]] std::uint32_t q() const noexcept { return q_; }
    [[nodiscard]] std::uint32_t p() const noexcept { return p_; }
    [[nodiscard]] std::uint32_t mac_flags() const noexcept { return mac_flags_; }
    [[nodiscard]] std::uint32_t status_flags() const noexcept { return status_flags_; }
    [[nodiscard]] std::uint32_t clip_flags() const noexcept { return clip_flags_; }
    [[nodiscard]] bool xgkick_pending() const noexcept { return !xgkick_queue_.empty(); }
    [[nodiscard]] std::uint32_t xgkick_address() const noexcept;
    [[nodiscard]] const GifTransfer* xgkick_transfer() const noexcept;
    [[nodiscard]] GifDecodeStatus xgkick_status() const noexcept { return xgkick_status_; }
    void complete_xgkick() noexcept;

    // COP2 macro-mode arithmetic and integer operations used by the EE.
    [[nodiscard]] VuStepStatus execute_macro(std::uint32_t instruction) noexcept;

    // Load and execute 64-bit VU microinstructions (lower word, upper word).
    [[nodiscard]] bool load_micro_program(std::span<const std::uint8_t> bytes,
                                          std::uint32_t start_pc = 0U) noexcept;
    [[nodiscard]] bool read_micro32(std::uint32_t address, std::uint32_t& value) const noexcept;
    [[nodiscard]] bool write_micro32(std::uint32_t address, std::uint32_t value) noexcept;
    void start_micro(std::uint32_t start_pc = 0U) noexcept;
    [[nodiscard]] VuStepStatus step_micro() noexcept;
    [[nodiscard]] std::size_t run_micro(std::size_t instruction_budget) noexcept;
    [[nodiscard]] bool micro_running() const noexcept { return micro_running_; }
    [[nodiscard]] std::uint32_t micro_pc() const noexcept { return micro_pc_; }
    [[nodiscard]] std::uint64_t micro_cycles() const noexcept { return micro_cycles_; }

    [[nodiscard]] bool read_data32(std::uint32_t address, std::uint32_t& value) const noexcept;
    [[nodiscard]] bool write_data32(std::uint32_t address, std::uint32_t value) noexcept;
    [[nodiscard]] bool read_data128(std::uint32_t address, VuVector& value) const noexcept;
    [[nodiscard]] bool write_data128(std::uint32_t address, const VuVector& value) noexcept;

private:
    [[nodiscard]] std::uint32_t reg_lane(std::uint32_t reg, std::uint32_t lane) const noexcept;
    [[nodiscard]] std::uint32_t broadcast_value(std::uint32_t selector, std::uint32_t ft) const noexcept;
    [[nodiscard]] bool execute_upper(std::uint32_t instruction) noexcept;
    [[nodiscard]] bool execute_lower(std::uint32_t instruction) noexcept;
    [[nodiscard]] bool execute_upper_op(std::uint32_t instruction, std::uint32_t op) noexcept;
    void update_status_mirror() noexcept;
    void update_status_from_mac() noexcept;
    void update_control_pc() noexcept;
    [[nodiscard]] std::uint32_t update_mac_lane(std::uint32_t lane, float value) noexcept;
    struct ScalarPipeline final {
        std::uint32_t value{};
        std::uint32_t status{};
        std::uint64_t ready_cycle{};
        bool pending{};
    };
    void retire_pipelines() noexcept;
    void flush_pipelines() noexcept;
    void wait_for_xgkick() noexcept;
    void wait_for_q() noexcept;
    void wait_for_p() noexcept;
    void wait_for_q_before_issue() noexcept;
    void wait_for_p_before_issue() noexcept;
    void schedule_q_result(std::uint32_t value, std::uint32_t status, std::uint32_t latency) noexcept;
    void schedule_p_result(std::uint32_t value, std::uint32_t latency) noexcept;
    void wait_for_vf_read(std::uint32_t reg, std::uint32_t lane_mask = 0x0FU) noexcept;
    void wait_for_vi_read(std::uint32_t reg) noexcept;
    void mark_vf_write(std::uint32_t reg, std::uint32_t lane_mask, std::uint32_t latency) noexcept;
    void mark_vi_write(std::uint32_t reg, std::uint32_t latency) noexcept;
    [[nodiscard]] std::uint32_t data_mask() const noexcept;
    [[nodiscard]] std::uint32_t& vpu_stat_register() noexcept;
    [[nodiscard]] const std::uint32_t& vpu_stat_register() const noexcept;
    [[nodiscard]] std::uint32_t program_mask() const noexcept;

    bool vu1_{};
    VectorUnit* vpu_stat_owner_{};
    std::array<VuVector, 32> vf_{};
    std::array<std::uint32_t, 32> vi_{};
    VuVector acc_{};
    std::uint32_t q_{};
    std::uint32_t p_{};
    std::uint16_t vif_top_{};
    std::uint16_t vif_itop_{};
    std::uint32_t mac_flags_{};
    std::uint32_t status_flags_{};
    std::uint32_t clip_flags_{};
    std::array<std::uint8_t, kVu1DataBytes> data_memory_{};
    std::array<std::uint8_t, kVu1ProgramBytes> program_memory_{};
    std::uint32_t program_bytes_{};
    bool program_loaded_{};
    std::uint32_t micro_pc_{};
    std::uint32_t branch_delay_{};
    std::uint32_t branch_target_{};
    std::uint32_t delayed_branch_target_{};
    bool delayed_branch_pending_{};
    std::uint32_t end_delay_{};
    std::uint64_t micro_cycles_{};
    bool micro_running_{};
    bool m_flag_pending_{};
    ScalarPipeline q_pipeline_{};
    ScalarPipeline p_pipeline_{};
    std::array<std::array<std::uint64_t, 4>, 32> vf_ready_cycles_{};
    std::array<std::uint64_t, 32> vi_ready_cycles_{};
    std::vector<GifTransfer> xgkick_queue_{};
    GifDecodeStatus xgkick_status_{GifDecodeStatus::InvalidMemory};
    std::uint64_t next_xgkick_id_{1U};
    std::uint64_t xgkick_ready_cycle_{};
};

} // namespace pcsx360
