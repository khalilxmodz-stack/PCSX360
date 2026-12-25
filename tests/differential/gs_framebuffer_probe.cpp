#include "pcsx360/gs.hpp"

#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: pcsx360_gs_frame_probe OUTPUT.ppm\n";
        return 2;
    }

    pcsx360::GraphicsSynthesizer gs;
    pcsx360::GifPacket triangle{};
    triangle.tag.format = pcsx360::GifFormat::Packed;
    triangle.tag.nloop = 3U;
    triangle.tag.nreg = 2U;
    triangle.tag.pre = true;
    triangle.tag.prim = 3U | (1U << 3U); // Gouraud triangle list.
    triangle.tag.registers[0] = 1U; // RGBAQ.
    triangle.tag.registers[1] = 5U; // XYZ2.
    triangle.tag.payload_qwords = 6U;

    constexpr std::array<std::uint32_t, 3> xy{{
        (64U * 16U) | ((64U * 16U) << 16U),
        (576U * 16U) | ((96U * 16U) << 16U),
        (320U * 16U) | ((400U * 16U) << 16U)
    }};
    constexpr std::array<std::uint32_t, 3> colors{{
        0xFF0000FFU, 0xFF00FF00U, 0xFFFF0000U
    }};
    for (std::size_t i = 0U; i < 3U; ++i) {
        triangle.payload.push_back({colors[i], 0U, 0U, 0U});
        triangle.payload.push_back({xy[i], 0x40000000U, 0U, 0U});
    }

    pcsx360::GifTransfer transfer{};
    transfer.id = 0x47534652414D45ULL;
    transfer.packets.push_back(triangle);
    transfer.qword_count = 7U;
    if (!gs.submit(pcsx360::GifPathId::Path1, transfer)) {
        std::cerr << "failed to submit GS reference triangle\n";
        return 1;
    }
    (void)gs.service(64U);

    std::ofstream output(argv[1], std::ios::binary);
    if (!output) {
        std::cerr << "failed to create output image\n";
        return 1;
    }
    output << "P6\n" << pcsx360::GraphicsSynthesizer::kFramebufferWidth << ' '
           << pcsx360::GraphicsSynthesizer::kFramebufferHeight << "\n255\n";
    for (const std::uint32_t pixel : gs.framebuffer()) {
        const char rgb[3]{
            static_cast<char>(pixel & 0xFFU),
            static_cast<char>((pixel >> 8U) & 0xFFU),
            static_cast<char>((pixel >> 16U) & 0xFFU)
        };
        output.write(rgb, sizeof(rgb));
    }
    if (!output) {
        std::cerr << "failed while writing PPM image\n";
        return 1;
    }
    std::cout << "wrote " << argv[1] << " (640x448 PPM)\n";
    return 0;
}
