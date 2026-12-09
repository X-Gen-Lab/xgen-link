cmake_minimum_required(VERSION 3.21)
project(xlink_freertos_demo LANGUAGES C)
set(FREERTOS_KERNEL_PATH "" CACHE PATH "FreeRTOS-Kernel V11.2.0 checkout")
if(NOT EXISTS "${FREERTOS_KERNEL_PATH}/tasks.c")
    message(
        FATAL_ERROR
        "Set FREERTOS_KERNEL_PATH to the FreeRTOS-Kernel checkout"
    )
endif()

add_library(freertos_config INTERFACE)
target_include_directories(
    freertos_config
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}"
)
set(FREERTOS_PORT GCC_POSIX CACHE STRING "FreeRTOS simulation port")
add_subdirectory("${FREERTOS_KERNEL_PATH}" freertos)
include("../../robot/rtos.cmake")

add_executable(xlink_freertos main.c ../owner.c ../../../ports/freertos/wake.c)
xlink_rtos_owner(xlink_freertos)
target_link_libraries(xlink_freertos PRIVATE freertos_kernel freertos_config)
