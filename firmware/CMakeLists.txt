cmake_minimum_required(VERSION 3.21)

project(vtb_firmware VERSION 0.2.1 LANGUAGES C)

# GNU extensions for inline asm and range designators in the vector table
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

set(VTB_LINKER_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/bsp/linker/mps2_an385.ld)
set(VTB_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ---- Shared settings ----------------------------------------------------------

# Strict warnings for our own code (not applied to third-party FreeRTOS).
add_library(vtb_warnings INTERFACE)
target_compile_options(vtb_warnings INTERFACE
    -Wall -Wextra -Wshadow -Wundef -Wdouble-promotion -Wformat=2
)

# Code generation flags for everything that runs on the chip.
add_library(vtb_codegen INTERFACE)
target_compile_options(vtb_codegen INTERFACE
    -ffunction-sections -fdata-sections   # one section per function, for --gc-sections
    -fno-common
    -g3
)

# ---- Libraries ---------------------------------------------------------------------
# OBJECT libraries, because nothing references the vector table and the linker
# would drop startup.c from a static library.

# Board support
add_library(vtb_bsp OBJECT
    bsp/src/startup.c
    bsp/src/uart.c
    bsp/src/console.c
    bsp/src/fault.c
    bsp/src/semihosting.c
    bsp/src/watchdog.c
    bsp/src/reset.c
)
target_include_directories(vtb_bsp PUBLIC bsp/include)
target_link_libraries(vtb_bsp PUBLIC vtb_codegen PRIVATE vtb_warnings)

# Portable libraries, also built for the PC tests
add_library(vtb_protocol OBJECT lib/protocol/src/protocol.c)
target_include_directories(vtb_protocol PUBLIC lib/protocol/include)
target_link_libraries(vtb_protocol PUBLIC vtb_codegen PRIVATE vtb_warnings)

add_library(vtb_sensing OBJECT lib/sensing/src/sim_sensor.c lib/sensing/src/sensor_diag.c)
target_include_directories(vtb_sensing PUBLIC lib/sensing/include)
target_link_libraries(vtb_sensing PUBLIC vtb_codegen vtb_protocol PRIVATE vtb_warnings)

# FreeRTOS kernel (vendored, unmodified) with the sensor node's configuration
set(FREERTOS_DIR third_party/FreeRTOS-Kernel)
add_library(freertos_kernel OBJECT
    ${FREERTOS_DIR}/tasks.c
    ${FREERTOS_DIR}/queue.c
    ${FREERTOS_DIR}/list.c
    ${FREERTOS_DIR}/stream_buffer.c
    ${FREERTOS_DIR}/event_groups.c
    ${FREERTOS_DIR}/timers.c
    ${FREERTOS_DIR}/portable/GCC/ARM_CM3/port.c
)
target_include_directories(freertos_kernel PUBLIC
    ${FREERTOS_DIR}/include
    ${FREERTOS_DIR}/portable/GCC/ARM_CM3
    apps/sensor_node/config
)
target_link_libraries(freertos_kernel PUBLIC vtb_codegen)

# ---- Programs ----------------------------------------------------------------------

# Link settings plus .bin and .map outputs
function(vtb_firmware_image name)
    set_target_properties(${name} PROPERTIES
        SUFFIX ".elf"
        LINK_DEPENDS ${VTB_LINKER_SCRIPT}
    )
    target_compile_definitions(${name} PRIVATE
        VTB_VERSION="${PROJECT_VERSION}"
        VTB_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
        VTB_VERSION_MINOR=${PROJECT_VERSION_MINOR}
        VTB_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    )
    target_link_options(${name} PRIVATE
        -T${VTB_LINKER_SCRIPT}
        -nostartfiles                         # own startup code
        --specs=nano.specs                    # newlib-nano
        --specs=nosys.specs                   # stub system calls (no OS)
        -Wl,--gc-sections                     
        -Wl,-Map=$<TARGET_FILE_DIR:${name}>/${name}.map
        -Wl,--print-memory-usage
        -Wl,--no-warn-rwx-segments
    )
    add_custom_command(TARGET ${name} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}> $<TARGET_FILE_DIR:${name}>/${name}.bin
        COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${name}>
        VERBATIM
    )
endfunction()

# Bare-metal boot self-test
set(SELFTEST_SOURCES apps/selftest/main.c apps/selftest/systick.c)

add_executable(selftest ${SELFTEST_SOURCES})
target_link_libraries(selftest PRIVATE vtb_bsp vtb_warnings)
vtb_firmware_image(selftest)

add_executable(selftest_fault ${SELFTEST_SOURCES})
target_link_libraries(selftest_fault PRIVATE vtb_bsp vtb_warnings)
target_compile_definitions(selftest_fault PRIVATE VTB_INJECT_FAULT=1)
vtb_firmware_image(selftest_fault)

# FreeRTOS sensor node
add_executable(sensor_node
    apps/sensor_node/main.c
    apps/sensor_node/log.c
    apps/sensor_node/sensors.c
    apps/sensor_node/comm.c
    apps/sensor_node/supervisor.c
    apps/sensor_node/rtos_hooks.c
)
target_link_libraries(sensor_node PRIVATE vtb_bsp vtb_protocol vtb_sensing freertos_kernel vtb_warnings)
vtb_firmware_image(sensor_node)

# ---- Tests (each boots an image in QEMU) ------------------------------------------
enable_testing()

# Must print no FAIL and exit with code 0.
add_test(NAME selftest_boot COMMAND bash ${VTB_ROOT}/scripts/run-qemu.sh $<TARGET_FILE:selftest>)
set_tests_properties(selftest_boot PROPERTIES FAIL_REGULAR_EXPRESSION "FAIL" TIMEOUT 30)

# Deliberate crash. The HardFault handler must report the cause.
add_test(NAME selftest_hardfault COMMAND bash ${VTB_ROOT}/scripts/run-qemu.sh $<TARGET_FILE:selftest_fault>)
set_tests_properties(selftest_hardfault PROPERTIES
    PASS_REGULAR_EXPRESSION "\\[fault\\] HardFault: UNDEFINSTR"
    TIMEOUT 30
)

# The sensor node is tested end to end by sensor_node_integration in
# host/CMakeLists.txt.
