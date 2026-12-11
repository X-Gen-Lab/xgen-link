cmake_minimum_required(VERSION 3.21)
project(XLinkFabricMeasurement LANGUAGES C)

add_subdirectory("../../.." xlink EXCLUDE_FROM_ALL)
add_executable(fabric_workload workload.c)
target_link_libraries(fabric_workload PRIVATE xlink::fabric)
set_target_properties(
    fabric_workload
    PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS OFF
)
if(CMAKE_CROSSCOMPILING)
    set_target_properties(fabric_workload PROPERTIES SUFFIX ".elf")
    target_link_options(
        fabric_workload
        PRIVATE "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/fabric_workload.map"
    )
endif()
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "armv6-m")
    target_sources(
        fabric_workload
        PRIVATE "../../../tools/support/firmware/cortex_m0.c"
    )
    target_link_options(
        fabric_workload
        PRIVATE
            "-T${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/support/firmware/cortex-m0.ld"
    )
elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "avr")
    target_link_options(fabric_workload PRIVATE "-Wl,--undefined=__bss_end")
endif()
