#include "pcsx360/vu.hpp"

#include <cstdint>
#include <iomanip>
#include <iostream>

int main() {
    std::uint32_t unit_index = 0U;
    std::uint32_t opcode = 0U;
    std::uint32_t mask = 0U;
    std::uint32_t a[4]{};
    std::uint32_t b[4]{};

    while (std::cin >> std::hex >> unit_index >> opcode >> mask
                    >> a[0] >> a[1] >> a[2] >> a[3]
                    >> b[0] >> b[1] >> b[2] >> b[3]) {
        pcsx360::VectorUnit vu(unit_index != 0U);
        vu.set_vf(1U, {{a[0], a[1], a[2], a[3]}});
        vu.set_vf(2U, {{b[0], b[1], b[2], b[3]}});

        const std::uint32_t fields = (2U << 16U) | (1U << 11U) |
                                       (3U << 6U) | opcode;
        const std::uint32_t prime = (15U << 21U) | fields;
        (void)vu.execute_macro(prime);
        const std::uint32_t instruction = (mask << 21U) | fields;
        const pcsx360::VuStepStatus result = vu.execute_macro(instruction);
        const auto& output = vu.vf(3U);

        std::cout << std::dec << static_cast<unsigned int>(result) << ' '
                  << std::hex << std::setw(8) << std::setfill('0') << vu.mac_flags() << ' '
                  << std::setw(8) << vu.status_flags();
        for (const std::uint32_t lane : output.lane)
            std::cout << ' ' << std::setw(8) << lane;
        std::cout << '\n';
    }

    return std::cin.bad() ? 1 : 0;
}
