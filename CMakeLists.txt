cmake_minimum_required(VERSION 3.25)

project(PCSX360 VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(pcsx360_core STATIC
    src/core/ee_cpu.cpp
    src/core/dmac.cpp
    src/core/gif.cpp
    src/core/gs.cpp
    src/core/memory.cpp
    src/core/vif.cpp
    src/core/vu.cpp
)
target_include_directories(pcsx360_core PUBLIC include)
target_compile_options(pcsx360_core PRIVATE -Wall -Wextra -Wpedantic)

if(XSDK)
    add_executable(pcsx360
        src/xbox360/main.cpp
    )
    target_link_libraries(pcsx360 PRIVATE pcsx360_core)
    target_compile_options(pcsx360 PRIVATE -Wall -Wextra -Wpedantic)
    xsdk_add_xex(pcsx360)
else()
    include(CTest)
    if(BUILD_TESTING)
        add_executable(pcsx360_core_tests tests/core_tests.cpp)
        target_link_libraries(pcsx360_core_tests PRIVATE pcsx360_core)
        target_compile_options(pcsx360_core_tests PRIVATE -Wall -Wextra -Wpedantic)
        add_test(NAME pcsx360-core COMMAND pcsx360_core_tests)

        add_executable(pcsx360_gs_frame_probe tests/differential/gs_framebuffer_probe.cpp)
        target_link_libraries(pcsx360_gs_frame_probe PRIVATE pcsx360_core)
        target_compile_options(pcsx360_gs_frame_probe PRIVATE -Wall -Wextra -Wpedantic)
        add_test(
            NAME pcsx360-gs-frame-probe
            COMMAND $<TARGET_FILE:pcsx360_gs_frame_probe>
                    ${CMAKE_CURRENT_BINARY_DIR}/pcsx360_gs_reference.ppm
        )

        # The source-derived PCSX2 comparison is enabled when the pinned
        # reference source has been checked out (host CI does this explicitly).
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2/pcsx2/R5900OpcodeTables.cpp"
           AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2/pcsx2/MMI.cpp"
           AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2/pcsx2/R5900OpcodeImpl.cpp"
           AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2/pcsx2/VUops.cpp"
           AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2/pcsx2/VU1microInterp.cpp"
           AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2/pcsx2/Gif_Unit.h"
           AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2/pcsx2/GS/GSTables.cpp")
            find_package(Python3 REQUIRED COMPONENTS Interpreter)
            add_executable(pcsx360_mmi_probe tests/differential/mmi_probe.cpp)
            target_link_libraries(pcsx360_mmi_probe PRIVATE pcsx360_core)
            target_compile_options(pcsx360_mmi_probe PRIVATE -Wall -Wextra -Wpedantic)
            add_test(
                NAME pcsx360-mmi-pcsx2-differential
                COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/differential/compare_pcsx2_mmi.py
                        $<TARGET_FILE:pcsx360_mmi_probe>
                        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2
            )

            add_executable(pcsx360_mmi_accumulator_probe
                tests/differential/mmi_accumulator_probe.cpp
            )
            target_link_libraries(pcsx360_mmi_accumulator_probe PRIVATE pcsx360_core)
            target_compile_options(pcsx360_mmi_accumulator_probe PRIVATE -Wall -Wextra -Wpedantic)
            add_test(
                NAME pcsx360-mmi-hi-lo-pcsx2-differential
                COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/differential/compare_pcsx2_mmi_accumulators.py
                        $<TARGET_FILE:pcsx360_mmi_accumulator_probe>
                        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2
            )

            add_executable(pcsx360_ee_scalar_probe
                tests/differential/ee_scalar_probe.cpp
            )
            target_link_libraries(pcsx360_ee_scalar_probe PRIVATE pcsx360_core)
            target_compile_options(pcsx360_ee_scalar_probe PRIVATE -Wall -Wextra -Wpedantic)
            add_test(
                NAME pcsx360-r5900-scalar-pcsx2-differential
                COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/differential/compare_pcsx2_ee_scalar.py
                        $<TARGET_FILE:pcsx360_ee_scalar_probe>
                        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2
            )

            add_executable(pcsx360_ee_branch_probe
                tests/differential/ee_branch_probe.cpp
            )
            target_link_libraries(pcsx360_ee_branch_probe PRIVATE pcsx360_core)
            target_compile_options(pcsx360_ee_branch_probe PRIVATE -Wall -Wextra -Wpedantic)
            add_test(
                NAME pcsx360-r5900-branch-pcsx2-differential
                COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/differential/compare_pcsx2_ee_branches.py
                        $<TARGET_FILE:pcsx360_ee_branch_probe>
                        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2
            )

            add_executable(pcsx360_ee_memory_probe
                tests/differential/ee_memory_probe.cpp
            )
            target_link_libraries(pcsx360_ee_memory_probe PRIVATE pcsx360_core)
            target_compile_options(pcsx360_ee_memory_probe PRIVATE -Wall -Wextra -Wpedantic)
            add_test(
                NAME pcsx360-r5900-memory-pcsx2-differential
                COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/differential/compare_pcsx2_memory.py
                        $<TARGET_FILE:pcsx360_ee_memory_probe>
                        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2
            )

            add_executable(pcsx360_cop0_probe tests/differential/cop0_probe.cpp)
            target_link_libraries(pcsx360_cop0_probe PRIVATE pcsx360_core)
            target_compile_options(pcsx360_cop0_probe PRIVATE -Wall -Wextra -Wpedantic)
            add_test(
                NAME pcsx360-cop0-pcsx2-differential
                COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/differential/compare_pcsx2_cop0.py
                        $<TARGET_FILE:pcsx360_cop0_probe>
                        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2
            )

            add_executable(pcsx360_cop1_probe tests/differential/cop1_probe.cpp)
            target_link_libraries(pcsx360_cop1_probe PRIVATE pcsx360_core)
            target_compile_options(pcsx360_cop1_probe PRIVATE -Wall -Wextra -Wpedantic)
            add_test(
                NAME pcsx360-cop1-pcsx2-differential
                COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/differential/compare_pcsx2_cop1.py
                        $<TARGET_FILE:pcsx360_cop1_probe>
                        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2
            )
            add_executable(pcsx360_gs_swizzle_probe tests/differential/gs_swizzle_probe.cpp)
            target_link_libraries(pcsx360_gs_swizzle_probe PRIVATE pcsx360_core)
            target_compile_options(pcsx360_gs_swizzle_probe PRIVATE -Wall -Wextra -Wpedantic)
            add_test(
                NAME pcsx360-gs-pcsx2-swizzle-differential
                COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/differential/compare_pcsx2_gs_swizzle.py
                        $<TARGET_FILE:pcsx360_gs_swizzle_probe>
                        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2/pcsx2/GS/GSTables.cpp
            )

            add_executable(pcsx360_vu_probe tests/differential/vu_probe.cpp)
            target_link_libraries(pcsx360_vu_probe PRIVATE pcsx360_core)
            target_compile_options(pcsx360_vu_probe PRIVATE -Wall -Wextra -Wpedantic)
            add_test(
                NAME pcsx360-vu0-vu1-pcsx2-differential
                COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/differential/compare_pcsx2_vu.py
                        $<TARGET_FILE:pcsx360_vu_probe>
                        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pcsx2
            )
        endif()
    endif()
endif()
