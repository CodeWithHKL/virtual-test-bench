# CMake toolchain file for bare-metal ARM Cortex-M3 (arm-none-eabi-gcc).

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

set(CMAKE_C_COMPILER   arm-none-eabi-gcc)
set(CMAKE_CXX_COMPILER arm-none-eabi-g++)
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)
set(CMAKE_OBJCOPY      arm-none-eabi-objcopy CACHE FILEPATH "objcopy")
set(CMAKE_SIZE         arm-none-eabi-size    CACHE FILEPATH "size")

# Compiler checks can't link a program without an OS, so build a library.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(VTB_CPU_FLAGS "-mcpu=cortex-m3 -mthumb")
set(CMAKE_C_FLAGS_INIT          "${VTB_CPU_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT        "${VTB_CPU_FLAGS}")
set(CMAKE_ASM_FLAGS_INIT        "${VTB_CPU_FLAGS}")
# Needed at link time too, to pick the Cortex-M3 newlib and libgcc.
set(CMAKE_EXE_LINKER_FLAGS_INIT "${VTB_CPU_FLAGS}")

# Never search the host system for libraries or headers.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
