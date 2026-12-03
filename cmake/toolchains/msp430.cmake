set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR msp430)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER msp430-elf-gcc)
set(CMAKE_C_FLAGS_INIT
    "-mcpu=msp430 -msmall -mhwmult=none -msim -ffunction-sections -fdata-sections -fstack-usage"
)
set(CMAKE_EXE_LINKER_FLAGS_INIT
    "-mcpu=msp430 -msmall -mhwmult=none -msim -Wl,--gc-sections"
)
