set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR avr)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER avr-gcc)
set(CMAKE_C_FLAGS_INIT
    "-mmcu=atmega328p -ffunction-sections -fdata-sections -fstack-usage"
)
set(CMAKE_EXE_LINKER_FLAGS_INIT "-mmcu=atmega328p -Wl,--gc-sections")
