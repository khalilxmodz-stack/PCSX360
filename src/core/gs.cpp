#include "pcsx360/gs.hpp"
#include "pcsx360/gs_memory.hpp"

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


[[nodiscard]] std::uint32_t read_local_pixel(const std::vector<std::uint8_t>& memory,
                                            const gs_detail::PixelLocation& location) noexcept {
    const std::size_t address = location.byte % memory.size();
    std::uint32_t value = 0U;
    for (unsigned int i = 0; i < (location.bits + location.shift > 32U ? 4U : 4U); ++i)
        value |= static_cast<std::uint32_t>(memory[(address + i) % memory.size()]) << (i * 8U);
    if (location.bits == 4U || location.bits == 8U || location.bits == 16U)
        return (value >> location.shift) & ((1U << location.bits) - 1U);
    return value;
}

void write_local_pixel(std::vector<std::uint8_t>& memory,
                       const gs_detail::PixelLocation& location,
                       std::uint32_t value, std::uint32_t psm,
                       std::uint32_t mask = 0U) noexcept {
    const std::size_t address = location.byte % memory.size();
    std::uint32_t old = 0U;
    for (unsigned int i = 0; i < 4U; ++i)
        old |= static_cast<std::uint32_t>(memory[(address + i) % memory.size()]) << (i * 8U);
    std::uint32_t bits = location.bits == 32U ? 0xFFFFFFFFU : ((1U << location.bits) - 1U);
    if (psm == 0x01U || psm == 0x31U) bits = 0x00FFFFFFU;
    const std::uint32_t field_mask = bits << location.shift;
    const std::uint32_t write_mask = field_mask & ~(mask << location.shift);
    const std::uint32_t output = (old & ~write_mask) |
        ((value & bits) << location.shift & write_mask);
    for (unsigned int i = 0; i < 4U; ++i)
        memory[(address + i) % memory.size()] = static_cast<std::uint8_t>(output >> (i * 8U));
}

[[nodiscard]] std::uint32_t expand_16(std::uint32_t value, std::uint64_t texa) noexcept {
    const std::uint32_t r = ((value >> 10U) & 0x1FU) << 3U;
    const std::uint32_t g = ((value >> 5U) & 0x1FU) << 3U;
    const std::uint32_t b = (value & 0x1FU) << 3U;
    const bool alpha_bit = (value & 0x8000U) != 0U;
    const bool aem = ((texa >> 15U) & 1U) != 0U;
    const std::uint32_t alpha = alpha_bit ? static_cast<std::uint32_t>((texa >> 32U) & 0xFFU)
        : ((!aem || (value & 0x7FFFU) != 0U) ? static_cast<std::uint32_t>(texa & 0xFFU) : 0U);
    return (alpha << 24U) | (r << 16U) | (g << 8U) | b;
}

[[nodiscard]] std::uint32_t read_texel_color(const std::vector<std::uint8_t>& memory,
                                             int x, int y, std::uint32_t bp,
                                             std::uint32_t bw, std::uint32_t psm,
                                             std::uint64_t texa,
                                             std::uint64_t tex0,
                                             std::uint64_t texclut) noexcept {
    const auto location = gs_detail::pixel_location(
        static_cast<std::uint32_t>(std::max(0, x)),
        static_cast<std::uint32_t>(std::max(0, y)), bp, bw, psm);
    const std::uint32_t value = read_local_pixel(memory, location);
    if (psm == 0x01U) {
        const std::uint32_t alpha =
            ((((texa >> 15U) & 1U) == 0U) || (value & 0x00FFFFFFU) != 0U)
                ? static_cast<std::uint32_t>(texa & 0xFFU) : 0U;
        return (value & 0x00FFFFFFU) | (alpha << 24U);
    }
    if (psm == 0x02U || psm == 0x0AU)
        return expand_16(value, texa);

    const bool indexed8 = psm == 0x13U || psm == 0x1BU;
    const bool indexed4 = psm == 0x14U || psm == 0x24U || psm == 0x2CU;
    if (indexed8 || indexed4) {
        const std::uint32_t csa = static_cast<std::uint32_t>((tex0 >> 56U) & 0x1FU);
        const std::uint32_t cbp = static_cast<std::uint32_t>((tex0 >> 37U) & 0x3FFFU);
        const std::uint32_t cpsm_field = static_cast<std::uint32_t>((tex0 >> 51U) & 0x0FU);
        const std::uint32_t cpsm = cpsm_field == 0U ? 0U :
            cpsm_field == 1U ? 1U : cpsm_field == 2U ? 2U :
            cpsm_field == 0x0AU ? 0x0AU : 0U;
        const std::uint32_t index_mask = indexed8 ? 0xFFU : 0x0FU;
        const std::uint32_t index = value & index_mask;
        std::uint32_t palette_x = 0U, palette_y = 0U;
        std::uint32_t palette_bw = static_cast<std::uint32_t>(texclut & 0x3FU);
        if (((tex0 >> 55U) & 1U) != 0U) { // CSM2: palette is a normal GS surface.
            const std::uint32_t palette_index =
                (index + ((csa & 0x0FU) << 4U)) & 0xFFU;
            palette_x = (static_cast<std::uint32_t>((texclut >> 6U) & 0x3FU) << 4U) +
                (palette_index & 0x0FU);
            palette_y = static_cast<std::uint32_t>((texclut >> 12U) & 0x3FFU) +
                (palette_index >> 4U);
            if (palette_bw == 0U) palette_bw = 1U;
        } else { // CSM1: apply the PS2's format-specific CLUT permutation.
            std::uint32_t mapped = index;
            if (cpsm == 0U || cpsm == 1U) {
                mapped = indexed8
                    ? static_cast<std::uint32_t>(gs_detail::clutTableT32I8[index & 0x7FU]) +
                          (index & 0x80U)
                    : static_cast<std::uint32_t>(gs_detail::clutTableT32I4[index & 0x0FU]);
            } else {
                mapped = indexed8
                    ? static_cast<std::uint32_t>(gs_detail::clutTableT16I8[index & 0x1FU]) +
                          (index & 0xE0U)
                    : static_cast<std::uint32_t>(gs_detail::clutTableT16I4[index & 0x0FU]);
            }
            mapped = (mapped + ((csa & 0x0FU) << 4U)) & 0xFFU;
            palette_x = mapped & 0x0FU;
            palette_y = mapped >> 4U;
            palette_bw = 1U;
        }

        const auto palette_location = gs_detail::pixel_location(
            palette_x, palette_y, cbp, palette_bw, cpsm);
        const std::uint32_t entry = read_local_pixel(memory, palette_location);
        if (cpsm == 2U || cpsm == 0x0AU)
            return expand_16(entry, texa);
        if (cpsm == 1U)
            return (entry & 0x00FFFFFFU) |
                (((entry & 0x00FFFFFFU) != 0U || ((texa >> 15U) & 1U) == 0U)
                    ? static_cast<std::uint32_t>(texa & 0xFFU) << 24U : 0U);
        return entry;
    }
    return value;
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
    image_input_bits_ = 0U;
    image_input_bit_count_ = 0U;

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
    const std::uint32_t base = static_cast<std::uint32_t>((blit >> 32U) & 0x3FFFU);
    const std::uint32_t buffer_width = static_cast<std::uint32_t>((blit >> 48U) & 0x3FU);
    const std::uint32_t psm = static_cast<std::uint32_t>((blit >> 56U) & 0x3FU);
    const std::uint32_t bits = psm == 0x01U ? 32U :
        (psm == 0x02U || psm == 0x0AU) ? 16U :
        (psm == 0x13U || psm == 0x1BU) ? 8U :
        (psm == 0x14U || psm == 0x24U || psm == 0x2CU) ? 4U : 32U;
    const bool supported = psm == 0x00U || psm == 0x01U || psm == 0x02U ||
        psm == 0x0AU || psm == 0x13U || psm == 0x14U ||
        psm == 0x1BU || psm == 0x24U || psm == 0x2CU;
    if (!supported) {
        ++counters_.rejected_transfers;
        return;
    }

    const std::uint64_t position = registers_[0x51U];
    const std::uint32_t dst_x = static_cast<std::uint32_t>((position >> 32U) & 0x7FFU);
    const std::uint32_t dst_y = static_cast<std::uint32_t>((position >> 48U) & 0x7FFU);
    const std::uint64_t region = registers_[0x52U];
    const std::uint32_t width = static_cast<std::uint32_t>(region & 0xFFFU);
    const std::uint32_t height = static_cast<std::uint32_t>((region >> 32U) & 0xFFFU);
    if (width == 0U || height == 0U)
        return;

    const GifQword& data = packet.payload[payload_index];
    const std::uint64_t mask = bits == 32U ? 0xFFFFFFFFULL : ((1ULL << bits) - 1ULL);
    for (std::uint32_t lane = 0U; lane < 4U; ++lane) {
        image_input_bits_ |= static_cast<std::uint64_t>(data[lane]) << image_input_bit_count_;
        image_input_bit_count_ = static_cast<std::uint8_t>(image_input_bit_count_ + 32U);
        while (image_input_bit_count_ >= bits && image_pixels_remaining_ != 0U) {
            const std::uint32_t pixel = static_cast<std::uint32_t>(image_input_bits_ & mask);
            image_input_bits_ >>= bits;
            image_input_bit_count_ = static_cast<std::uint8_t>(image_input_bit_count_ - bits);
            const std::size_t row = image_pixel_cursor_ / width;
            const std::size_t column = image_pixel_cursor_ % width;
            if (row >= height)
                break;
            const auto location = gs_detail::pixel_location(
                dst_x + static_cast<std::uint32_t>(column),
                dst_y + static_cast<std::uint32_t>(row), base, buffer_width, psm);
            const std::uint32_t stored = psm == 0x01U
                ? (pixel & 0x00FFFFFFU) : pixel;
            write_local_pixel(local_memory_, location, stored, psm);
            ++image_pixel_cursor_;
            --image_pixels_remaining_;
            counters_.texture_upload_bytes += (bits + 7U) / 8U;
        }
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
            image_input_bits_ = 0U;
            image_input_bit_count_ = 0U;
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

void GraphicsSynthesizer::plot(int x, int y, std::uint32_t color, std::uint32_t depth) {
    if (x < 0 || y < 0 || x >= static_cast<int>(kFramebufferWidth) ||
        y >= static_cast<int>(kFramebufferHeight) || !inside_scissor(x, y))
        return;
    const std::uint32_t context = (current_prim_ >> 9U) & 1U;
    const std::uint64_t frame = frame_register();
    const std::uint32_t psm = static_cast<std::uint32_t>((frame >> 24U) & 0x3FU);
    if (psm != 0x00U && psm != 0x01U && psm != 0x02U && psm != 0x0AU)
        return;

    const std::size_t framebuffer_index =
        static_cast<std::size_t>(y) * kFramebufferWidth + static_cast<std::size_t>(x);
    // FRAME.FBP is measured in 8 KiB pages; GSOffset uses 256-byte blocks.
    const std::uint32_t fb_base = static_cast<std::uint32_t>(frame & 0x1FFU) << 5U;
    const std::uint32_t fbw = static_cast<std::uint32_t>((frame >> 16U) & 0x3FU);
    const auto fb_location = gs_detail::pixel_location(
        static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), fb_base, fbw, psm);
    const std::uint32_t stored_destination = read_local_pixel(local_memory_, fb_location);
    const std::uint32_t destination = psm == 0x02U || psm == 0x0AU
        ? expand_16(stored_destination, registers_[0x3BU])
        : psm == 0x01U
            ? (stored_destination & 0x00FFFFFFU) |
                (framebuffer_[framebuffer_index] & 0xFF000000U)
            : stored_destination;
    const std::uint64_t test = registers_[0x47U + context];
    const std::uint32_t source_alpha = (color >> 24U) & 0xFFU;
    bool alpha_pass = true;
    if ((test & 1U) != 0U) {
        const std::uint32_t function = static_cast<std::uint32_t>((test >> 1U) & 7U);
        const std::uint32_t reference = static_cast<std::uint32_t>((test >> 4U) & 0xFFU);
        switch (function) {
        case 0U: alpha_pass = false; break;
        case 1U: alpha_pass = true; break;
        case 2U: alpha_pass = source_alpha < reference; break;
        case 3U: alpha_pass = source_alpha <= reference; break;
        case 4U: alpha_pass = source_alpha == reference; break;
        case 5U: alpha_pass = source_alpha >= reference; break;
        case 6U: alpha_pass = source_alpha > reference; break;
        case 7U: alpha_pass = source_alpha != reference; break;
        }
    }
    const std::uint32_t alpha_fail = static_cast<std::uint32_t>((test >> 12U) & 3U);
    if (!alpha_pass && alpha_fail == 0U)
        return;

    const std::uint64_t zbuf = registers_[0x4EU + context];
    bool depth_pass = true;
    const bool depth_enabled = (test & (1ULL << 16U)) != 0U;
    const std::uint32_t zpsm = static_cast<std::uint32_t>((zbuf >> 24U) & 0x0FU);
    // ZBUF.ZBP is also an 8 KiB page index, not a 256-byte block index.
    const std::uint32_t zbp = static_cast<std::uint32_t>(zbuf & 0x1FFU) << 5U;
    const auto z_location = gs_detail::pixel_location(static_cast<std::uint32_t>(x),
        static_cast<std::uint32_t>(y), zbp, fbw,
        zpsm == 0U ? 0x30U : zpsm == 1U ? 0x31U : zpsm == 2U ? 0x32U : 0x3AU);
    std::uint32_t old_depth = read_local_pixel(local_memory_, z_location);
    const std::uint32_t depth_mask = zpsm == 1U ? 0x00FFFFFFU :
        (zpsm == 2U || zpsm == 0x0AU) ? 0x0000FFFFU : 0xFFFFFFFFU;
    const std::uint32_t test_depth = depth & depth_mask;
    old_depth &= depth_mask;
    if (depth_enabled) {
        const std::uint32_t compare = static_cast<std::uint32_t>((test >> 17U) & 3U);
        switch (compare) {
        case 0U: depth_pass = false; break;
        case 1U: depth_pass = true; break;
        case 2U: depth_pass = test_depth >= old_depth; break;
        case 3U: depth_pass = test_depth > old_depth; break;
        }
    }
    if (!depth_pass)
        return;

    bool write_color = alpha_pass ? true : (alpha_fail == 1U || alpha_fail == 3U);
    bool write_depth = alpha_pass ? true : alpha_fail == 2U;
    if (alpha_fail == 3U)
        color = (color & 0x00FFFFFFU) | (destination & 0xFF000000U);

    if (alpha_pass && (current_prim_ & (1U << 6U)) != 0U) {
        const std::uint64_t blend = registers_[0x42U + context];
        const std::uint32_t a_mode = static_cast<std::uint32_t>(blend & 3U);
        const std::uint32_t b_mode = static_cast<std::uint32_t>((blend >> 2U) & 3U);
        const std::uint32_t c_mode = static_cast<std::uint32_t>((blend >> 4U) & 3U);
        const std::uint32_t d_mode = static_cast<std::uint32_t>((blend >> 6U) & 3U);
        const std::uint32_t fixed = static_cast<std::uint32_t>((blend >> 32U) & 0xFFU);
        const auto select_rgb = [&](std::uint32_t mode, unsigned int shift) {
            if (mode == 0U) return (color >> shift) & 0xFFU;
            if (mode == 1U) return (destination >> shift) & 0xFFU;
            return 0U;
        };
        const std::uint32_t c_value = c_mode == 0U ? source_alpha :
            c_mode == 1U ? ((destination >> 24U) & 0xFFU) : fixed;
        std::uint32_t blended = color & 0xFF000000U;
        for (unsigned int shift : {0U, 8U, 16U}) {
            const std::int32_t av = static_cast<std::int32_t>(select_rgb(a_mode, shift));
            const std::int32_t bv = static_cast<std::int32_t>(select_rgb(b_mode, shift));
            const std::int32_t dv = static_cast<std::int32_t>(select_rgb(d_mode, shift));
            const std::int32_t value = std::clamp(((av - bv) * static_cast<std::int32_t>(c_value)) /
                128 + dv, 0, 255);
            blended |= static_cast<std::uint32_t>(value) << shift;
        }
        color = blended;
    }

    if (write_color) {
        const std::uint32_t packed = (psm == 0x02U || psm == 0x0AU)
            ? (((color & 0xFFU) >> 3U) |
               ((((color >> 8U) & 0xFFU) >> 3U) << 5U) |
               ((((color >> 16U) & 0xFFU) >> 3U) << 10U) |
               (((color >> 31U) & 1U) << 15U))
            : color;
        const std::uint32_t fbmask = static_cast<std::uint32_t>(frame >> 32U);
        write_local_pixel(local_memory_, fb_location, packed, psm, fbmask);
        framebuffer_[framebuffer_index] = (psm == 0x02U || psm == 0x0AU)
            ? expand_16(packed, registers_[0x3BU])
            : color;
    }
    if (write_depth && (zbuf & (1ULL << 32U)) == 0U) {
        write_local_pixel(local_memory_, z_location, test_depth, zpsm);
    }
    ++counters_.fragments;
}

void GraphicsSynthesizer::draw_point(const Vertex& vertex) {
    plot(static_cast<int>(std::floor(vertex.x)),
         static_cast<int>(std::floor(vertex.y)), vertex.color, vertex.z);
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
        plot(x0, y0, a.color, a.z);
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
    const std::uint32_t tbp = static_cast<std::uint32_t>(tex0 & 0x3FFFU);
    const std::uint32_t tbw = static_cast<std::uint32_t>((tex0 >> 14U) & 0x3FU);
    const std::uint64_t clamp = registers_[0x08U + context];
    const std::uint32_t mode_u = static_cast<std::uint32_t>(clamp & 3U);
    const std::uint32_t min_u = static_cast<std::uint32_t>((clamp >> 4U) & 0x3FFU);
    const std::uint32_t max_u = static_cast<std::uint32_t>((clamp >> 14U) & 0x3FFU);
    const std::uint32_t mode_v = static_cast<std::uint32_t>((clamp >> 24U) & 3U);
    const std::uint32_t min_v = static_cast<std::uint32_t>((clamp >> 28U) & 0x3FFU);
    const std::uint32_t max_v = static_cast<std::uint32_t>((clamp >> 38U) & 0x3FFU);
    const std::uint64_t texa = registers_[0x3BU];
    const std::uint64_t texclut = registers_[0x1CU];

    const auto map_coordinate = [](int value, std::uint32_t extent,
                                   std::uint32_t mode, std::uint32_t minimum,
                                   std::uint32_t maximum) {
        const int size = static_cast<int>(std::max(1U, extent));
        if (mode == 0U) {
            value %= size;
            if (value < 0) value += size;
        } else if (mode == 2U) {
            value = std::clamp(value, static_cast<int>(minimum),
                               static_cast<int>(std::max(minimum, maximum)));
        } else if (mode == 3U) {
            value = (value & static_cast<int>(minimum)) | static_cast<int>(maximum);
            value = std::clamp(value, 0, size - 1);
        } else {
            value = std::clamp(value, 0, size - 1);
        }
        return value;
    };

    const auto sample_point = [&](int x, int y) {
        x = map_coordinate(x, width, mode_u, min_u, max_u);
        y = map_coordinate(y, height, mode_v, min_v, max_v);
        const std::uint32_t color = read_texel_color(local_memory_, x, y, tbp, tbw,
            psm, texa, tex0, texclut);
        ++counters_.texture_samples;
        return color;
    };

    const std::uint64_t tex1 = registers_[0x14U + context];
    const std::uint32_t mag_filter = static_cast<std::uint32_t>((tex1 >> 5U) & 1U);
    const std::uint32_t min_filter = static_cast<std::uint32_t>((tex1 >> 6U) & 7U);
    const bool bilinear = mag_filter != 0U || min_filter == 1U ||
                          min_filter == 4U || min_filter == 5U;
    if (!bilinear)
        return sample_point(static_cast<int>(std::floor(u)),
                            static_cast<int>(std::floor(v)));

    const double fx = u - 0.5;
    const double fy = v - 0.5;
    const int x0 = static_cast<int>(std::floor(fx));
    const int y0 = static_cast<int>(std::floor(fy));
    const double tx = fx - std::floor(fx);
    const double ty = fy - std::floor(fy);
    const std::uint32_t c00 = sample_point(x0, y0);
    const std::uint32_t c10 = sample_point(x0 + 1, y0);
    const std::uint32_t c01 = sample_point(x0, y0 + 1);
    const std::uint32_t c11 = sample_point(x0 + 1, y0 + 1);
    std::uint32_t result = 0U;
    for (unsigned int shift : {0U, 8U, 16U, 24U}) {
        const double top = static_cast<double>((c00 >> shift) & 0xFFU) * (1.0 - tx) +
                           static_cast<double>((c10 >> shift) & 0xFFU) * tx;
        const double bottom = static_cast<double>((c01 >> shift) & 0xFFU) * (1.0 - tx) +
                              static_cast<double>((c11 >> shift) & 0xFFU) * tx;
        const auto channel = static_cast<std::uint32_t>(
            std::clamp(std::lround(top * (1.0 - ty) + bottom * ty), 0L, 255L));
        result |= channel << shift;
    }
    return result;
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
            const auto z = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
                static_cast<std::int64_t>(std::llround(a.z * wa + b.z * wb + c.z * wc)),
                0, 0xFFFFFFFFLL));
            plot(x, y, color, z);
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
            const double tz = static_cast<double>(y - y0) / std::max(1, y1 - y0);
            const auto z = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
                static_cast<std::int64_t>(std::llround(static_cast<double>(a.z) * (1.0 - tz) + static_cast<double>(b.z) * tz)),
                0, 0xFFFFFFFFLL));
            plot(x, y, color, z);
        }
    }
}

} // namespace pcsx360
