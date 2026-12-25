#include "pcsx360/gs_memory.hpp"

#include <cstdint>
#include <cstdio>

int main() {
    struct Case {
        std::uint32_t psm;
        std::uint32_t page_width;
        std::uint32_t page_height;
        std::uint32_t buffer_width;
    };
    constexpr Case cases[] = {
        {0x00U, 64U, 32U, 2U}, {0x01U, 64U, 32U, 2U},
        {0x02U, 64U, 64U, 2U}, {0x0AU, 64U, 64U, 2U},
        {0x13U, 128U, 64U, 4U}, {0x14U, 128U, 128U, 4U},
        {0x30U, 64U, 32U, 2U}, {0x31U, 64U, 32U, 2U},
        {0x32U, 64U, 64U, 2U}, {0x3AU, 64U, 64U, 2U},
        {0x1BU, 64U, 32U, 2U}, {0x24U, 64U, 32U, 2U},
        {0x2CU, 64U, 32U, 2U}
    };
    constexpr std::uint32_t base = 0x120U;
    for (const Case& item : cases) {
        for (std::uint32_t y = 0U; y < item.page_height * 2U; ++y) {
            for (std::uint32_t x = 0U; x < item.page_width * 2U; ++x) {
                const auto location = pcsx360::gs_detail::pixel_location(
                    x, y, base, item.buffer_width, item.psm);
                std::printf("P %u %u %u %u %zu %u %u\n",
                    item.psm, item.buffer_width, x, y, location.byte,
                    static_cast<unsigned int>(location.bits),
                    static_cast<unsigned int>(location.shift));
            }
        }
    }
    for (std::size_t i = 0U; i < 128U; ++i)
        std::printf("C T32I8 %zu %u\n", i,
            static_cast<unsigned int>(pcsx360::gs_detail::clutTableT32I8[i]));
    for (std::size_t i = 0U; i < 16U; ++i) {
        std::printf("C T32I4 %zu %u\n", i,
            static_cast<unsigned int>(pcsx360::gs_detail::clutTableT32I4[i]));
        std::printf("C T16I4 %zu %u\n", i,
            static_cast<unsigned int>(pcsx360::gs_detail::clutTableT16I4[i]));
    }
    for (std::size_t i = 0U; i < 32U; ++i)
        std::printf("C T16I8 %zu %u\n", i,
            static_cast<unsigned int>(pcsx360::gs_detail::clutTableT16I8[i]));
    return 0;
}
