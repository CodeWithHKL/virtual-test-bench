# PC-side tools for the Virtual Test Bench.
#
#   vtb_c_shared   the firmware's portable C code (protocol, sensing), compiled for the PC
#   vtb_host       C++20 library with the TCP link, device client, plan parser, runner and reports
#   vtb-runner     command-line test runner
#   vtb_unit_tests GoogleTest unit tests
#
# Linux/WSL only, since it uses POSIX sockets. Built apart from the firmware
# because it uses the native compiler.
cmake_minimum_required(VERSION 3.25)
project(vtb_host VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

get_filename_component(VTB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(VTB_FIRMWARE_LIB "${VTB_ROOT}/firmware/lib")

option(VTB_WERROR "Treat compiler warnings as errors" OFF)
set(VTB_SANITIZE "" CACHE STRING "Sanitizers to build with: empty, 'address,undefined' or 'thread'")

# ---- Sanitizers (everything, GoogleTest included) --------------------------
if(VTB_SANITIZE)
    message(STATUS "Building with -fsanitize=${VTB_SANITIZE}")
    add_compile_options(-fsanitize=${VTB_SANITIZE} -fno-omit-frame-pointer -fno-sanitize-recover=all)
    add_link_options(-fsanitize=${VTB_SANITIZE})
endif()

# ---- Warnings (our own code only) -------------------------------------------
add_library(vtb_cxx_warnings INTERFACE)
target_compile_options(vtb_cxx_warnings INTERFACE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    -Wold-style-cast -Wnon-virtual-dtor -Woverloaded-virtual -Wformat=2 -Wimplicit-fallthrough
    $<$<BOOL:${VTB_WERROR}>:-Werror>)

# ---- The firmware's portable C code, compiled for the PC --------------------
# Same sources as the firmware, so both sides frame data identically.
add_library(vtb_c_shared STATIC
    ${VTB_FIRMWARE_LIB}/protocol/src/protocol.c
    ${VTB_FIRMWARE_LIB}/sensing/src/sim_sensor.c
    ${VTB_FIRMWARE_LIB}/sensing/src/sensor_diag.c)
# SYSTEM, because the C-style casts in the inline helpers would trip the C++
# warnings in every file that includes them.
target_include_directories(vtb_c_shared SYSTEM PUBLIC
    ${VTB_FIRMWARE_LIB}/protocol/include
    ${VTB_FIRMWARE_LIB}/sensing/include)
target_compile_options(vtb_c_shared PRIVATE -Wall -Wextra -Wshadow $<$<BOOL:${VTB_WERROR}>:-Werror>)

# ---- C++ library ---------------------------------------------------------------
find_package(Threads REQUIRED)

add_library(vtb_host STATIC
    src/vtb/frame.cpp
    src/vtb/messages.cpp
    src/vtb/tcp_link.cpp
    src/vtb/device_client.cpp
    src/vtb/plan_parser.cpp
    src/vtb/runner.cpp
    src/vtb/report_json.cpp
    src/vtb/report_html.cpp
    src/vtb/report_junit.cpp)
target_include_directories(vtb_host PUBLIC src)
target_link_libraries(vtb_host PUBLIC vtb_c_shared Threads::Threads PRIVATE vtb_cxx_warnings)
target_compile_definitions(vtb_host PUBLIC VTB_HOST_VERSION="${PROJECT_VERSION}")

add_executable(vtb-runner app/main.cpp)
target_link_libraries(vtb-runner PRIVATE vtb_host vtb_cxx_warnings)

# ---- Tests ---------------------------------------------------------------------
enable_testing()

include(FetchContent)
FetchContent_Declare(googletest
    URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
    URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(vtb_unit_tests
    tests/fake_device.cpp
    tests/test_protocol.cpp
    tests/test_sensing.cpp
    tests/test_thread_safe_queue.cpp
    tests/test_messages.cpp
    tests/test_plan_parser.cpp
    tests/test_device_client.cpp
    tests/test_runner.cpp
    tests/test_report.cpp)
target_link_libraries(vtb_unit_tests PRIVATE vtb_host GTest::gtest_main vtb_cxx_warnings)
target_compile_definitions(vtb_unit_tests PRIVATE VTB_PLANS_DIR="${VTB_ROOT}/plans")

include(GoogleTest)
# PRE_TEST discovers tests when ctest runs instead of at build time, so the
# TSan build can run under setarch -R (see scripts/build.sh).
gtest_discover_tests(vtb_unit_tests DISCOVERY_MODE PRE_TEST PROPERTIES LABELS unit TIMEOUT 60)

# Every plan in plans/ must at least parse.
file(GLOB VTB_PLANS CONFIGURE_DEPENDS ${VTB_ROOT}/plans/*.vtp)
foreach(plan IN LISTS VTB_PLANS)
    get_filename_component(plan_name ${plan} NAME_WE)
    add_test(NAME plan_check_${plan_name} COMMAND vtb-runner --check ${plan})
    set_tests_properties(plan_check_${plan_name} PROPERTIES LABELS unit)
endforeach()

# End to end test that runs the smoke plan against the real firmware in QEMU.
set(VTB_FIRMWARE_ELF "${VTB_ROOT}/build/firmware/sensor_node.elf"
    CACHE FILEPATH "Sensor node firmware image for the integration test")
add_test(NAME sensor_node_integration
    COMMAND bash ${VTB_ROOT}/scripts/integration-test.sh
            ${VTB_FIRMWARE_ELF} $<TARGET_FILE:vtb-runner> ${VTB_ROOT}/plans/smoke.vtp ${CMAKE_BINARY_DIR}/reports)
set_tests_properties(sensor_node_integration PROPERTIES LABELS integration TIMEOUT 180)
