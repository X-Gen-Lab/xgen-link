cmake_minimum_required(VERSION 3.21)
project(XLinkReferenceConfig LANGUAGES C)

add_subdirectory("../../../.." xlink EXCLUDE_FROM_ALL)
add_subdirectory("../../config" config)
add_executable(config_firmware firmware.c)
set_target_properties(
    config_firmware
    PROPERTIES
        OUTPUT_NAME "config"
        SUFFIX ".elf"
        C_STANDARD 11
        C_STANDARD_REQUIRED YES
        C_EXTENSIONS OFF
)
target_include_directories(config_firmware PRIVATE "${CONFIG_INPUT_DIR}")
target_link_libraries(config_firmware PRIVATE xlink_ref_config_server)
target_link_options(
    config_firmware
    PRIVATE
        "-Wl,--undefined=__bss_end,-Map,${CMAKE_CURRENT_BINARY_DIR}/config.map"
)
