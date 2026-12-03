set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR attiny85)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER avr-gcc)
set(CMAKE_C_FLAGS_INIT
    "-mmcu=attiny85 -ffunction-sections -fdata-sections -fstack-usage"
)
set(CMAKE_EXE_LINKER_FLAGS_INIT "-mmcu=attiny85 -Wl,--gc-sections")
