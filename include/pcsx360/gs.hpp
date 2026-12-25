#pragma once

#include "pcsx360/gif.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace pcsx360 {

enum class GifPathId : std::uint8_t {
    Path1 = 0,
    Path2 = 1,
    Path3 = 2,
};

struct GsCounters final {
    std::uint64_t gif_qwords{};
    std::uint64_t packets{};
    std::uint64_t register_writes{};
    std::uint64_t image_qwords{};
    std::uint64_t primitives{};
    std::uint64_t fragments{};
    std::uint64_t texture_upload_bytes{};
    std::uint64_t texture_samples{};
    std::uint64_t rejected_transfers{};
};

class GraphicsSynthesizer final {
public:
    static constexpr std::uint32_t kFramebufferWidth = 640U;
    static constexpr std::uint32_t kFramebufferHeight = 448U;
    static constexpr std::size_t kMaxQueuedTransfersPerPath = 32U;

    GraphicsSynthesizer();
    void reset();

    [[nodiscard]] bool submit(GifPathId path, const GifTransfer& transfer);
    [[nodiscard]] bool has_transfer(GifPathId path, std::uint64_t id) const noexcept;
    [[nodiscard]] std::size_t service(std::size_t qword_budget = 32U);
    [[nodiscard]] bool take_completion(GifPathId path, std::uint64_t& id) noexcept;

    [[nodiscard]] std::uint32_t pixel(std::uint32_t x, std::uint32_t y) const noexcept;
    [[nodiscard]] const std::vector<std::uint32_t>& framebuffer() const noexcept {
        return framebuffer_;
    }
    [[nodiscard]] const GsCounters& counters() const noexcept { return counters_; }
    [[nodiscard]] std::uint64_t register_value(std::uint8_t address) const noexcept {
        return registers_[address];
    }
    [[nodiscard]] const std::vector<GifPathId>& completion_history() const noexcept {
        return completion_history_;
    }

private:
    struct Vertex final {
        double x{};
        double y{};
        double u{};
        double v{};
        std::uint32_t z{};
        std::uint32_t color{};
    };

    struct QueuedTransfer final {
        GifTransfer transfer{};
        std::size_t packet_index{};
        std::size_t payload_index{};
        bool tag_consumed{};
    };

    struct CompletedTransfer final {
        GifPathId path{GifPathId::Path1};
        std::uint64_t id{};
    };

    [[nodiscard]] bool select_next_transfer();
    void finish_active_transfer();
    void consume_packet_payload(const GifPacket& packet, std::size_t payload_index);
    void consume_image_payload(const GifPacket& packet, std::size_t payload_index);
    [[nodiscard]] std::uint32_t texture_sample(double u, double v);
    void consume_packed_register(const GifPacket& packet, std::size_t entry_index,
                                 const GifQword& value);
    void consume_register_list(const GifPacket& packet, std::size_t entry_index,
                               const GifQword& value);
    void write_register64(std::uint8_t address, std::uint64_t value);
    void write_register_packed(std::uint8_t address, const GifQword& value);
    void write_prim(std::uint32_t value) noexcept;
    void push_vertex(const GifQword& value);
    void push_vertex64(std::uint64_t value, std::uint8_t address);
    void assemble_primitive(const Vertex& vertex);
    void draw_point(const Vertex& vertex);
    void draw_line(const Vertex& a, const Vertex& b);
    void draw_triangle(Vertex a, Vertex b, Vertex c);
    void draw_sprite(const Vertex& a, const Vertex& b);
    void plot(int x, int y, std::uint32_t color, std::uint32_t depth = 0U);
    [[nodiscard]] bool inside_scissor(int x, int y) const noexcept;
    [[nodiscard]] std::uint64_t scissor_register() const noexcept;
    [[nodiscard]] std::uint64_t frame_register() const noexcept;

    std::array<std::uint64_t, 256> registers_{};
    std::vector<std::uint32_t> framebuffer_{};
    std::vector<std::uint8_t> local_memory_{};
    std::array<std::deque<QueuedTransfer>, 3> path_queues_{};
    std::deque<CompletedTransfer> completed_{};
    QueuedTransfer active_transfer_{};
    GifPathId active_path_{GifPathId::Path1};
    bool active_{};
    std::array<Vertex, 3> primitive_vertices_{};
    std::size_t primitive_vertex_count_{};
    Vertex primitive_anchor_{};
    Vertex primitive_previous_{};
    bool primitive_anchor_valid_{};
    bool primitive_previous_valid_{};
    std::uint32_t current_prim_{};
    std::uint32_t current_color_{0xFFFFFFFFU};
    std::uint32_t current_u_{};
    std::uint32_t current_v_{};
    std::uint32_t transfer_direction_{3U};
    std::size_t image_pixel_cursor_{};
    std::size_t image_pixels_remaining_{};
    std::uint64_t image_input_bits_{};
    std::uint8_t image_input_bit_count_{};
    GsCounters counters_{};
    std::vector<GifPathId> completion_history_{};
};

} // namespace pcsx360
