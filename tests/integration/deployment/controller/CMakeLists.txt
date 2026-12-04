cmake_minimum_required(VERSION 3.21)
project(XLinkReferenceController LANGUAGES C)
if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "armv6-m")
    message(FATAL_ERROR "Build this image with the Cortex-M0 toolchain")
endif()

add_subdirectory("../../../.." xlink EXCLUDE_FROM_ALL)
set(role "${CMAKE_CURRENT_SOURCE_DIR}/../../../../examples/robot/controller")
set(startup "${CMAKE_CURRENT_SOURCE_DIR}/../../firmware")
add_executable(
    controller
    firmware.c
    "${role}/controller.c"
    "${role}/feedback_bus.c"
    "${startup}/cortex_m0.c"
)
set_target_properties(controller PROPERTIES SUFFIX ".elf" C_EXTENSIONS OFF)
target_compile_options(controller PRIVATE -ffreestanding)
target_include_directories(controller PRIVATE "${role}" "${role}/..")
target_link_libraries(controller PRIVATE xlink::endpoint xlink::time)
target_link_options(
    controller
    PRIVATE
        "-T${startup}/cortex-m0.ld"
        "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/controller.map"
)
