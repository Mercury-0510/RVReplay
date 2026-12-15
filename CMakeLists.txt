# ctest --test-dir 要求 CMake 3.20+。
cmake_minimum_required(VERSION 3.20)

project(RVReplay LANGUAGES C)

set(RISCV_XLEN "64" CACHE STRING "Guest register width: 32 or 64")
set_property(CACHE RISCV_XLEN PROPERTY STRINGS 32 64)
if(NOT RISCV_XLEN MATCHES "^(32|64)$")
    message(FATAL_ERROR "RISCV_XLEN must be 32 or 64")
endif()
add_compile_definitions(RISCV_XLEN=${RISCV_XLEN})

# 为编辑器提供编译参数。
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

function(configure_sim_target target)
    set_target_properties(${target} PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra -Werror)
    endif()
endfunction()

add_library(sim_memory STATIC
    src/system/image.c
    src/system/memory.c
    src/system/uart.c
    src/system/timer.c
    src/system/plic.c
    src/system/virtio.c
    src/system/virtio_blk.c
    src/system/loader.c
)
configure_sim_target(sim_memory)

# 关闭时轨迹选项以退出码 2 拒绝，依赖轨迹的测试在运行期自报跳过。
option(ENABLE_TRACE "Compile per-cycle trace support" ON)

add_library(riscv_core STATIC
    src/core/core.c
    src/core/branch_predictor.c
    src/core/fetch.c
    src/core/memory.c
    src/core/mmu.c
    src/core/commit.c
    src/core/atomic.c
    src/core/decode.c
    src/core/execute.c
    src/core/csr.c
    src/core/pmp.c
)
foreach(operation MUL DIV)
    set(RISCV_${operation}_CYCLES "1" CACHE STRING "Blocking EX cycles for ${operation} instructions")
    set(latency "${RISCV_${operation}_CYCLES}")
    if(NOT latency MATCHES "^[1-9][0-9]*$" OR latency GREATER 4294967295)
        message(FATAL_ERROR "RISCV_${operation}_CYCLES must be a positive 32-bit integer")
    endif()
    target_compile_definitions(riscv_core PUBLIC M_EX_${operation}_CYCLES=${latency}u)
endforeach()
if(ENABLE_TRACE)
    find_package(ZLIB REQUIRED)
    target_sources(riscv_core PRIVATE src/utils/trace.c src/utils/trace_encoder.c)
    if(WIN32)
        target_link_libraries(riscv_core PRIVATE ZLIB::ZLIB)
    else()
        find_package(Threads REQUIRED)
        target_link_libraries(riscv_core PRIVATE ZLIB::ZLIB Threads::Threads)
    endif()
endif()
target_include_directories(riscv_core PUBLIC src)
# 必须用 $<BOOL:> 把 ON/OFF 转成 1/0：直接写 ${ENABLE_TRACE} 会得到
# -DENABLE_TRACE=ON，而 #if 里的 ON 不是宏、求值为 0，会把功能静默关掉。
target_compile_definitions(riscv_core PUBLIC ENABLE_TRACE=$<BOOL:${ENABLE_TRACE}>)
configure_sim_target(riscv_core)

add_library(sim_machine STATIC src/system/machine.c)
target_link_libraries(sim_machine PUBLIC riscv_core sim_memory)
configure_sim_target(sim_machine)

add_executable(simulator src/main.c src/cli.c)
target_link_libraries(simulator PRIVATE sim_machine)
configure_sim_target(simulator)

option(BUILD_TESTING "Build tests and register them with CTest" OFF)
include(CTest)
if(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    foreach(test core devices system image mmu interrupts virtio)
        add_executable(test_${test} tests/test_${test}.c)
        target_link_libraries(test_${test} PRIVATE sim_machine)
        configure_sim_target(test_${test})
        add_test(NAME ${test} COMMAND test_${test})
    endforeach()
    add_test(NAME tools COMMAND ${Python3_EXECUTABLE}
                                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_tools.py
                                $<TARGET_FILE:simulator> ${RISCV_XLEN})
    set_tests_properties(core devices system image mmu interrupts virtio tools PROPERTIES TIMEOUT 60)
endif()

find_program(CLANG_FORMAT_EXECUTABLE NAMES clang-format)
if(CLANG_FORMAT_EXECUTABLE)
    file(GLOB_RECURSE FORMAT_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.h")
    add_custom_target(fmt
        COMMAND ${CLANG_FORMAT_EXECUTABLE} -i ${FORMAT_SOURCES}
        COMMENT "Formatting project C sources"
        VERBATIM)
endif()
