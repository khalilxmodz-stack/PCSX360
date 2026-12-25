#include "pcsx360/gs.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace pcsx360 {
namespace {

[[nodiscard]] std::uint32_t interpolate_color(std::uint32_t a, std::uint32_t b,
                                               std::uint32_t c, double wa,
                                               double wb, double wc) noexcept {
    std::uint32_t result = 0U;
    for (unsigned int shift : {0U, 8U, 16U, 24U}) {
        const double value =
            static_cast<double>((a >> shift) & 0xFFU) * wa +
            static_cast<double>((b >> shift) & 0xFFU) * wb +
            static_cast<double>((c >> shift) & 0xFFU) * wc;
        const auto channel = static_cast<std::uint32_t>(
            std::clamp(std::lround(value), 0L, 255L));
        result |= channel << shift;
    }
    return result;
}

[[nodiscard]] double edge(double ax, double ay, double bx, double by,
                          double px, double py) noexcept {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

} // namespace

GraphicsSynthesizer::GraphicsSynthesizer()
    : framebuffer_(static_cast<std::size_t>(kFramebufferWidth) * kFramebufferHeight, 0U),
      local_memory_(4U * 1024U * 1024U, 0U) {
    reset();
}

void GraphicsSynthesizer::reset() {
    registers_.fill(0U);
    for (auto& queue : path_queues_)
        queue.clear();
    completed_.clear();
    active_transfer_ = {};
    active_path_ = GifPathId::Path1;
    active_ = false;
    primitive_vertices_ = {};
    primitive_vertex_count_ = 0U;
    primitive_anchor_ = {};
    primitive_previous_ = {};
    primitive_anchor_valid_ = false;
    primitive_previous_valid_ = false;
    current_prim_ = 0U;
    current_color_ = 0xFFFFFFFFU;
    counters_ = {};
    completion_history_.clear();
    std::fill(framebuffer_.begin(), framebuffer_.end(), 0U);
    std::fill(local_memory_.begin(), local_memory_.end(), 0U);
    current_u_ = 0U;
    current_v_ = 0U;
    transfer_direction_ = 3U;
    image_pixel_cursor_ = 0U;
    image_pixels_remaining_ = 0U;

    const std::uint64_t scissor =
        (static_cast<std::uint64_t>(kFramebufferWidth - 1U) << 16U) |
        (static_cast<std::uint64_t>(kFramebufferHeight - 1U) << 48U);
    registers_[0x40U] = scissor;
    registers_[0x41U] = scissor;
    registers_[0x4CU] = 10U << 16U; // FRAME_1: FBW=10, PSMCT32.
    registers_[0x4DU] = 10U << 16U;
}

bool GraphicsSynthesizer::submit(GifPathId path, const GifTransfer& transfer) {
    const std::size_t index = static_cast<std::size_t>(path);
    if (index >= path_queues_.size() || transfer.packets.empty()) {
        ++counters_.rejected_transfers;
        return false;
    }
    if (has_transfer(path, transfer.id))
        return true;

    std::size_t queued = path_queues_[index].size();
    if (active_ && active_path_ == path)
        ++queued;
    for (const CompletedTransfer& done : completed_)
        if (done.path == path)
            ++queued;
    if (queued >= kMaxQueuedTransfersPerPath) {
        ++counters_.rejected_transfers;
        return false;
    }

    QueuedTransfer item{};
    item.transfer = transfer;
    path_queues_[index].push_back(std::move(item));
    return true;
}

bool GraphicsSynthesizer::has_transfer(GifPathId path, std::uint64_t id) const noexcept {
    const std::size_t index = static_cast<std::size_t>(path);
    if (index >= path_queues_.size())
        return false;
    if (active_ && active_path_ == path && active_transfer_.transfer.id == id)
        return true;
    for (const QueuedTransfer& item : path_queues_[index])
        if (item.transfer.id == id)
            return true;
    for (const CompletedTransfer& done : completed_)
        if (done.path == path && done.id == id)
            return true;
    return false;
}

bool GraphicsSynthesizer::select_next_transfer() {
    // Priority is Path 1, then Path 2, then Path 3 when the GIF bus goes idle.
    for (std::size_t index = 0; index < path_queues_.size(); ++index) {
        if (path_queues_[index].empty())
            continue;
        active_transfer_ = std::move(path_queues_[index].front());
        path_queues_[index].pop_front();
        active_path_ = static_cast<GifPathId>(index);
        active_ = true;
        return true;
    }
    return false;
}

void GraphicsSynthesizer::finish_active_transfer() {
    completed_.push_back({active_path_, active_transfer_.transfer.id});
    completion_history_.push_back(active_path_);
    if (completion_history_.size() > 64U)
        completion_history_.erase(completion_history_.begin());
    counters_.packets += active_transfer_.transfer.packets.size();
    active_transfer_ = {};
    active_ = false;
}

std::size_t GraphicsSynthesizer::service(std::size_t qword_budget) {
    std::size_t consumed = 0U;
    while (consumed < qword_budget) {
        if (!active_ && !select_next_transfer())
            break;

        if (active_transfer_.packet_index >= active_transfer_.transfer.packets.size()) {
            finish_active_transfer();
            continue;
        }

        const GifPacket& packet =
            active_transfer_.transfer.packets[active_transfer_.packet_index];
        if (!active_transfer_.tag_consumed) {
            if (packet.tag.pre)
                write_prim(packet.tag.prim);
            active_transfer_.tag_consumed = true;
            ++counters_.gif_qwords;
            ++consumed;
            continue;
        }

        if (active_transfer_.payload_index < packet.payload.size()) {
            consume_packet_payload(packet, active_transfer_.payload_index);
            ++active_transfer_.payload_index;
            ++counters_.gif_qwords;
            ++consumed;
            continue;
        }

        ++active_transfer_.packet_index;
        active_transfer_.payload_index = 0U;
        active_transfer_.tag_consumed = false;
        if (active_transfer_.packet_index >= active_transfer_.transfer.packets.size())
            finish_active_transfer();
    }
    return consumed;
}

bool GraphicsSynthesizer::take_completion(GifPathId path, std::uint64_t& id) noexcept {
    const auto found = std::find_if(completed_.begin(), completed_.end(),
                                    [path](const CompletedTransfer& item) {
                                        return item.path == path;
                                    });
    if (found == completed_.end())
        return false;
    id = found->id;
    completed_.erase(found);
    return true;
}

std::uint32_t GraphicsSynthesizer::pixel(std::uint32_t x, std::uint32_t y) const noexcept {
    if (x >= kFramebufferWidth || y >= kFramebufferHeight)
        return 0U;
    return framebuffer_[static_cast<std::size_t>(y) * kFramebufferWidth + x];
}

void GraphicsSynthesizer::consume_packet_payload(const GifPacket& packet,
                                                   std::size_t payload_index) {
    if (packet.tag.format == GifFormat::Image || packet.tag.format == GifFormat::Image2) {
        ++counters_.image_qwords;
        consume_image_payload(packet, payload_index);
        return;
    }
    const GifQword& value = packet.payload[payload_index];
    if (packet.tag.format == GifFormat::Packed)
        consume_packed_register(packet, payload_index, value);
    else if (packet.tag.format == GifFormat::RegisterList)
        consume_register_list(packet, payload_index, value);
}

void GraphicsSynthesizer::consume_image_payload(const GifPacket& packet,
                                                  std::size_t payload_index) {
    if (transfer_direction_ != 0U || image_pixels_remaining_ == 0U)
        return;

    const std::uint64_t blit = registers_[0x50U];
    const std::uint32_t base = static_cast<std::uint32_t>((blit >> 32U) & 0x3FFFU) * 256U;
    const std::uint32_t width_units = static_cast<std::uint32_t>((blit >> 48U) & 0x3FU);
    const std::uint32_t pitch = width_units == 0U ? 64U : width_units * 64U;
    const std::uint32_t psm = static_cast<std::uint32_t>((blit >> 56U) & 0x3FU);
    if (psm != 0x00U && psm != 0x01U)
        return;

    const std::uint64_t position = registers_[0x51U];
    const std::uint32_t dst_x = static_cast<std::uint32_t>((position >> 32U) & 0x7FFU);
    const std::uint32_t dst_y = static_cast<std::uint32_t>((position >> 48U) & 0x7FFU);
    const std::uint64_t region = registers_[0x52U];
    const std::uint32_t width = static_cast<std::uint32_t>(region & 0xFFFU);
    const std::uint32_t height = static_cast<std::uint32_t>((region >> 32U) & 0xFFFU);
    if (width == 0U || height == 0U)
        return;

    const GifQword& data = packet.payload[payload_index];
    for (std::uint32_t lane = 0U; lane < 4U && image_pixels_remaining_ != 0U; ++lane) {
        const std::uint32_t pixel = data[lane];
        const std::size_t row = image_pixel_cursor_ / width;
        const std::size_t column = image_pixel_cursor_ % width;
        if (row >= height)
            break;
        const std::size_t destination =
            (static_cast<std::size_t>(base) +
             ((static_cast<std::size_t>(dst_y) + row) * pitch +
              static_cast<std::size_t>(dst_x) + column) * 4U) % local_memory_.size();
        for (unsigned int byte = 0U; byte < 4U; ++byte)
            local_memory_[(destination + byte) % local_memory_.size()] =
                static_cast<std::uint8_t>(pixel >> (byte * 8U));
        ++image_pixel_cursor_;
        --image_pixels_remaining_;
        counters_.texture_upload_bytes += 4U;
    }
}

void GraphicsSynthesizer::consume_packed_register(const GifPacket& packet,
                                                    std::size_t entry_index,
                                                    const GifQword& value) {
    if (packet.tag.nreg == 0U)
        return;
    const std::uint8_t descriptor =
        packet.tag.registers[entry_index % packet.tag.nreg] & 0x0FU;
    if (descriptor == 0x0EU) { // A+D
        const std::uint8_t address = static_cast<std::uint8_t>(value[2] & 0xFFU);
        const std::uint64_t data = static_cast<std::uint64_t>(value[0]) |
                                   (static_cast<std::uint64_t>(value[1]) << 32U);
        write_register64(address, data);
        return;
    }
    if (descriptor != 0x0FU)
        write_register_packed(descriptor, value);
}

void GraphicsSynthesizer::consume_register_list(const GifPacket& packet,
                                                 std::size_t entry_index,
                                                 const GifQword& value) {
    if (packet.tag.nreg == 0U)
        return;
    const std::size_t total_entries =
        static_cast<std::size_t>(packet.tag.nloop) * packet.tag.nreg;
    const std::size_t first_entry = entry_index * 2U;
    for (std::size_t half = 0; half < 2U; ++half) {
        const std::size_t item = first_entry + half;
        if (item >= total_entries)
            break;
        const std::uint8_t descriptor =
            packet.tag.registers[item % packet.tag.nreg] & 0x0FU;
        if (descriptor == 0x0EU || descriptor == 0x0FU)
            continue;
        const std::uint64_t data = half == 0U
            ? static_cast<std::uint64_t>(value[0]) |
                  (static_cast<std::uint64_t>(value[1]) << 32U)
            : static_cast<std::uint64_t>(value[2]) |
                  (static_cast<std::uint64_t>(value[3]) << 32U);
        write_register64(descriptor, data);
    }
}

void GraphicsSynthesizer::write_register64(std::uint8_t address, std::uint64_t value) {
    ++counters_.register_writes;
    switch (address) {
    case 0x00U:
        registers_[address] = value;
        write_prim(static_cast<std::uint32_t>(value));
        break;
    case 0x01U:
        registers_[address] = value;
        current_color_ = static_cast<std::uint32_t>(value);
        break;
    case 0x02U: { // ST
        registers_[address] = value;
        current_u_ = value == 0U ? 0U : static_cast<std::uint32_t>(value);
        current_v_ = static_cast<std::uint32_t>(value >> 32U);
        break;
    }
    case 0x03U: // UV, 10.4 fixed-point coordinates.
        registers_[address] = value;
        current_u_ = static_cast<std::uint32_t>(value & 0x3FFFU);
        current_v_ = static_cast<std::uint32_t>((value >> 16U) & 0x3FFFU);
        break;
    case 0x04U:
    case 0x05U:
        registers_[address] = value;
        push_vertex64(value, address);
        break;
    case 0x0CU:
    case 0x0DU:
        registers_[address] = value;
        break;
    case 0x0FU:
        break;
    case 0x53U: // TRXDIR: host-to-local starts an image upload.
        registers_[address] = value;
        transfer_direction_ = static_cast<std::uint32_t>(value & 3U);
        if (transfer_direction_ == 0U) {
            image_pixel_cursor_ = 0U;
            const std::uint64_t region = registers_[0x52U];
            image_pixels_remaining_ =
                static_cast<std::size_t>(region & 0xFFFU) *
                static_cast<std::size_t>((region >> 32U) & 0xFFFU);
        }
        break;
    default:
        registers_[address] = value;
        break;
    }
}

void GraphicsSynthesizer::write_register_packed(std::uint8_t address,
                                                 const GifQword& value) {
    ++counters_.register_writes;
    switch (address) {
    case 0x00U:
        registers_[address] = value[0];
        write_prim(value[0]);
        break;
    case 0x01U:
        registers_[address] = static_cast<std::uint64_t>(value[0]) |
                              (static_cast<std::uint64_t>(value[1]) << 32U);
        current_color_ = value[0];
        break;
    case 0x02U:
        registers_[address] = static_cast<std::uint64_t>(value[0]) |
                              (static_cast<std::uint64_t>(value[1]) << 32U);
        current_u_ = value[0];
        current_v_ = value[1];
        break;
    case 0x03U:
        registers_[address] = static_cast<std::uint64_t>(value[0]) |
                              (static_cast<std::uint64_t>(value[1]) << 32U);
        current_u_ = value[0] & 0x3FFFU;
        current_v_ = (value[0] >> 16U) & 0x3FFFU;
        break;
    case 0x04U:
    case 0x05U:
        registers_[address] = static_cast<std::uint64_t>(value[0]) |
                              (static_cast<std::uint64_t>(value[1]) << 32U);
        push_vertex(value);
        break;
    case 0x0CU:
    case 0x0DU:
        registers_[address] = static_cast<std::uint64_t>(value[0]) |
                              (static_cast<std::uint64_t>(value[1]) << 32U);
        break;
    case 0x0FU:
        break;
    default:
        registers_[address] = static_cast<std::uint64_t>(value[0]) |
                              (static_cast<std::uint64_t>(value[1]) << 32U);
        break;
    }
}

void GraphicsSynthesizer::write_prim(std::uint32_t value) noexcept {
    current_prim_ = value & 0x7FFU;
    primitive_vertex_count_ = 0U;
    primitive_anchor_valid_ = false;
    primitive_previous_valid_ = false;
}

void GraphicsSynthesizer::push_vertex(const GifQword& value) {
    const std::uint32_t context = (current_prim_ >> 9U) & 1U;
    const std::uint64_t offset = registers_[0x18U + context];
    const std::int32_t x = static_cast<std::int32_t>(value[0] & 0xFFFFU) -
                           static_cast<std::int32_t>(offset & 0xFFFFU);
    const std::int32_t y = static_cast<std::int32_t>((value[0] >> 16U) & 0xFFFFU) -
                           static_cast<std::int32_t>((offset >> 32U) & 0xFFFFU);
    Vertex vertex{};
    vertex.x = static_cast<double>(x) / 16.0;
    vertex.y = static_cast<double>(y) / 16.0;
    vertex.u = static_cast<double>(current_u_) / 16.0;
    vertex.v = static_cast<double>(current_v_) / 16.0;
    vertex.z = value[1];
    vertex.color = current_color_;
    assemble_primitive(vertex);
}

void GraphicsSynthesizer::push_vertex64(std::uint64_t value, std::uint8_t address) {
    GifQword packed{{static_cast<std::uint32_t>(value),
                     static_cast<std::uint32_t>(value >> 32U), 0U, 0U}};
    if (address == 0x04U || address == 0x05U)
        push_vertex(packed);
}

void GraphicsSynthesizer::assemble_primitive(const Vertex& vertex) {
    switch (current_prim_ & 7U) {
    case 0U:
        draw_point(vertex);
        ++counters_.primitives;
        break;
    case 1U:
        if (primitive_vertex_count_ == 0U) {
            primitive_vertices_[0] = vertex;
            primitive_vertex_count_ = 1U;
        } else {
            draw_line(primitive_vertices_[0], vertex);
            primitive_vertex_count_ = 0U;
            ++counters_.primitives;
        }
        break;
    case 2U:
        if (!primitive_previous_valid_) {
            primitive_previous_ = vertex;
            primitive_previous_valid_ = true;
        } else {
            draw_line(primitive_previous_, vertex);
            primitive_previous_ = vertex;
            ++counters_.primitives;
        }
        break;
    case 3U:
        primitive_vertices_[primitive_vertex_count_++] = vertex;
        if (primitive_vertex_count_ == 3U) {
            draw_triangle(primitive_vertices_[0], primitive_vertices_[1],
                          primitive_vertices_[2]);
            primitive_vertex_count_ = 0U;
            ++counters_.primitives;
        }
        break;
    case 4U:
        if (primitive_vertex_count_ < 2U) {
            primitive_vertices_[primitive_vertex_count_++] = vertex;
        } else {
            if ((counters_.primitives & 1U) == 0U)
                draw_triangle(primitive_vertices_[0], primitive_vertices_[1], vertex);
            else
                draw_triangle(primitive_vertices_[1], primitive_vertices_[0], vertex);
            primitive_vertices_[0] = primitive_vertices_[1];
            primitive_vertices_[1] = vertex;
            ++counters_.primitives;
        }
        break;
    case 5U:
        if (!primitive_anchor_valid_) {
            primitive_anchor_ = vertex;
            primitive_anchor_valid_ = true;
        } else if (!primitive_previous_valid_) {
            primitive_previous_ = vertex;
            primitive_previous_valid_ = true;
        } else {
            draw_triangle(primitive_anchor_, primitive_previous_, vertex);
            primitive_previous_ = vertex;
            ++counters_.primitives;
        }
        break;
    case 6U:
        if (primitive_vertex_count_ == 0U) {
            primitive_vertices_[0] = vertex;
            primitive_vertex_count_ = 1U;
        } else {
            draw_sprite(primitive_vertices_[0], vertex);
            primitive_vertex_count_ = 0U;
            ++counters_.primitives;
        }
        break;
    default:
        break;
    }
}

std::uint64_t GraphicsSynthesizer::scissor_register() const noexcept {
    const std::uint32_t context = (current_prim_ >> 9U) & 1U;
    return registers_[0x40U + context];
}

std::uint64_t GraphicsSynthesizer::frame_register() const noexcept {
    const std::uint32_t context = (current_prim_ >> 9U) & 1U;
    return registers_[0x4CU + context];
}

bool GraphicsSynthesizer::inside_scissor(int x, int y) const noexcept {
    const std::uint64_t scissor = scissor_register();
    const int x0 = static_cast<int>(scissor & 0x7FFU);
    const int x1 = static_cast<int>((scissor >> 16U) & 0x7FFU);
    const int y0 = static_cast<int>((scissor >> 32U) & 0x7FFU);
    const int y1 = static_cast<int>((scissor >> 48U) & 0x7FFU);
    return x >= x0 && x <= x1 && y >= y0 && y <= y1;
}

void GraphicsSynthesizer::plot(int x, int y, std::uint32_t color) {
    if (x < 0 || y < 0 || x >= static_cast<int>(kFramebufferWidth) ||
        y >= static_cast<int>(kFramebufferHeight) || !inside_scissor(x, y))
        return;
    const std::uint32_t psm =
        static_cast<std::uint32_t>((frame_register() >> 24U) & 0x3FU);
    if (psm != 0x00U && psm != 0x01U && psm != 0x02U && psm != 0x0AU)
        return;
    framebuffer_[static_cast<std::size_t>(y) * kFramebufferWidth +
                 static_cast<std::size_t>(x)] = color;
    ++counters_.fragments;
}

void GraphicsSynthesizer::draw_point(const Vertex& vertex) {
    plot(static_cast<int>(std::floor(vertex.x)),
         static_cast<int>(std::floor(vertex.y)), vertex.color);
}

void GraphicsSynthesizer::draw_line(const Vertex& a, const Vertex& b) {
    int x0 = static_cast<int>(std::lround(a.x));
    int y0 = static_cast<int>(std::lround(a.y));
    const int x1 = static_cast<int>(std::lround(b.x));
    const int y1 = static_cast<int>(std::lround(b.y));
    const int dx = std::abs(x1 - x0);
    const int sx = x0 < x1 ? 1 : -1;
    const int dy = -std::abs(y1 - y0);
    const int sy = y0 < y1 ? 1 : -1;
    int error = dx + dy;
    for (;;) {
        plot(x0, y0, a.color);
        if (x0 == x1 && y0 == y1)
            break;
        const int twice = 2 * error;
        if (twice >= dy) { error += dy; x0 += sx; }
        if (twice <= dx) { error += dx; y0 += sy; }
    }
}

std::uint32_t GraphicsSynthesizer::texture_sample(double u, double v) {
    const std::uint32_t context = (current_prim_ >> 9U) & 1U;
    const std::uint64_t tex0 = registers_[0x06U + context];
    const std::uint32_t psm = static_cast<std::uint32_t>((tex0 >> 20U) & 0x3FU);
    const std::uint32_t tw = static_cast<std::uint32_t>((tex0 >> 26U) & 0x0FU);
    const std::uint32_t th = static_cast<std::uint32_t>((tex0 >> 30U) & 0x0FU);
    const std::uint32_t width = 1U << tw;
    const std::uint32_t height = 1U << th;
    const std::uint32_t tbp = static_cast<std::uint32_t>(tex0 & 0x3FFFU) * 256U;
    const std::uint32_t tbw = static_cast<std::uint32_t>((tex0 >> 14U) & 0x3FU);
    const std::uint32_t pitch = tbw == 0U ? width : tbw * 64U;
    const std::uint64_t clamp = registers_[0x08U + context];
    const std::uint32_t mode_u = static_cast<std::uint32_t>(clamp & 3U);
    const std::uint32_t min_u = static_cast<std::uint32_t>((clamp >> 4U) & 0x3FFU);
    const std::uint32_t max_u = static_cast<std::uint32_t>((clamp >> 14U) & 0x3FFU);
    const std::uint32_t mode_v = static_cast<std::uint32_t>((clamp >> 24U) & 3U);
    const std::uint32_t min_v = static_cast<std::uint32_t>((clamp >> 28U) & 0x3FFU);
    const std::uint32_t max_v = static_cast<std::uint32_t>((clamp >> 38U) & 0x3FFU);

    const auto address_coordinate = [](double coordinate, std::uint32_t extent,
                                       std::uint32_t mode, std::uint32_t minimum,
                                       std::uint32_t maximum) {
        int value = static_cast<int>(std::floor(coordinate));
        const int size = static_cast<int>(std::max(1U, extent));
        if (mode == 0U) {
            value %= size;
            if (value < 0) value += size;
            return value;
        }
        if (mode == 2U)
            return std::clamp(value, static_cast<int>(minimum),
                              static_cast<int>(std::max(minimum, maximum)));
        return std::clamp(value, 0, size - 1);
    };
    const int x = address_coordinate(u, width, mode_u, min_u, max_u);
    const int y = address_coordinate(v, height, mode_v, min_v, max_v);
    const std::size_t address =
        (static_cast<std::size_t>(tbp) +
         (static_cast<std::size_t>(y) * pitch + static_cast<std::size_t>(x)) * 4U) %
        local_memory_.size();
    const auto read_byte = [&](std::size_t offset) {
        return static_cast<std::uint32_t>(local_memory_[(address + offset) % local_memory_.size()]);
    };

    std::uint32_t color = read_byte(0U) | (read_byte(1U) << 8U) |
                          (read_byte(2U) << 16U) | (read_byte(3U) << 24U);
    if (psm == 0x01U)
        color = (color & 0x00FFFFFFU) | 0x80000000U;
    else if (psm == 0x02U) {
        const std::uint32_t value = color & 0xFFFFU;
        const std::uint32_t r = (value & 0x1FU) * 255U / 31U;
        const std::uint32_t g = ((value >> 5U) & 0x1FU) * 255U / 31U;
        const std::uint32_t b = ((value >> 10U) & 0x1FU) * 255U / 31U;
        color = r | (g << 8U) | (b << 16U) |
                (((value >> 15U) & 1U) != 0U ? 0xFF000000U : 0U);
    } else if (psm != 0x00U) {
        return 0xFFFFFFFFU;
    }
    ++counters_.texture_samples;
    return color;
}

void GraphicsSynthesizer::draw_triangle(Vertex a, Vertex b, Vertex c) {
    double area = edge(a.x, a.y, b.x, b.y, c.x, c.y);
    if (std::fabs(area) < 0.0001)
        return;
    if (area < 0.0) {
        std::swap(b, c);
        area = -area;
    }

    const int min_x = std::max(0, static_cast<int>(std::floor(
        std::min({a.x, b.x, c.x}))));
    const int max_x = std::min(static_cast<int>(kFramebufferWidth) - 1,
        static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
    const int min_y = std::max(0, static_cast<int>(std::floor(
        std::min({a.y, b.y, c.y}))));
    const int max_y = std::min(static_cast<int>(kFramebufferHeight) - 1,
        static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
    const bool gouraud = (current_prim_ & (1U << 3U)) != 0U;

    for (int y = min_y; y <= max_y; ++y) {
        for (int x = min_x; x <= max_x; ++x) {
            const double px = static_cast<double>(x) + 0.5;
            const double py = static_cast<double>(y) + 0.5;
            const double wa = edge(b.x, b.y, c.x, c.y, px, py) / area;
            const double wb = edge(c.x, c.y, a.x, a.y, px, py) / area;
            const double wc = edge(a.x, a.y, b.x, b.y, px, py) / area;
            constexpr double tolerance = -1.0e-9;
            if (wa < tolerance || wb < tolerance || wc < tolerance)
                continue;
            std::uint32_t color = gouraud
                ? interpolate_color(a.color, b.color, c.color, wa, wb, wc)
                : a.color;
            if ((current_prim_ & (1U << 4U)) != 0U) {
                const double u = a.u * wa + b.u * wb + c.u * wc;
                const double v = a.v * wa + b.v * wb + c.v * wc;
                const std::uint32_t texel = texture_sample(u, v);
                const std::uint32_t tfx = static_cast<std::uint32_t>(
                    (registers_[0x06U + ((current_prim_ >> 9U) & 1U)] >> 35U) & 3U);
                if (tfx == 1U) { // DECAL
                    color = (texel & 0x00FFFFFFU) | (color & 0xFF000000U);
                } else { // MODULATE is the default texture function.
                    std::uint32_t modulated = 0U;
                    for (unsigned int shift : {0U, 8U, 16U, 24U}) {
                        const std::uint32_t tc = (texel >> shift) & 0xFFU;
                        const std::uint32_t vc = (color >> shift) & 0xFFU;
                        modulated |= std::min(255U, (tc * vc) / 128U) << shift;
                    }
                    color = modulated;
                }
            }
            plot(x, y, color);
        }
    }
}

void GraphicsSynthesizer::draw_sprite(const Vertex& a, const Vertex& b) {
    const int x0 = static_cast<int>(std::floor(std::min(a.x, b.x)));
    const int x1 = static_cast<int>(std::ceil(std::max(a.x, b.x)));
    const int y0 = static_cast<int>(std::floor(std::min(a.y, b.y)));
    const int y1 = static_cast<int>(std::ceil(std::max(a.y, b.y)));
    const bool textured = (current_prim_ & (1U << 4U)) != 0U;
    const double width = std::max(1.0, b.x - a.x);
    const double height = std::max(1.0, b.y - a.y);
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            std::uint32_t color = a.color;
            if (textured) {
                const double tx = static_cast<double>(x) - a.x;
                const double ty = static_cast<double>(y) - a.y;
                const std::uint32_t texel = texture_sample(
                    a.u + (b.u - a.u) * tx / width,
                    a.v + (b.v - a.v) * ty / height);
                color = texel;
            }
            plot(x, y, color);
        }
    }
}

} // namespace pcsx360
