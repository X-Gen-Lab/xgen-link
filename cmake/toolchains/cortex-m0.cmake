set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR armv6-m)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_C_FLAGS_INIT
    "-mcpu=cortex-m0 -mthumb -ffunction-sections -fdata-sections -fstack-usage"
)
set(CMAKE_EXE_LINKER_FLAGS_INIT
    "-mcpu=cortex-m0 -mthumb -nostartfiles -Wl,--gc-sections"
)
