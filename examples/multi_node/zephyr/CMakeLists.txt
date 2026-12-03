cmake_minimum_required(VERSION 3.21)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(xlink_zephyr_demo LANGUAGES C)
set(CMAKE_INSTALL_LIBDIR
    lib
    CACHE STRING
    "Library layout for the firmware subbuild"
)
set(XLINK_BUILD_TRANSPORT OFF)
add_subdirectory("../../.." xlink EXCLUDE_FROM_ALL)
target_link_libraries(
    xlink_kernel
    PRIVATE "$<BUILD_INTERFACE:zephyr_interface>"
)
target_sources(app PRIVATE main.c ../owner.c)
target_link_libraries(app PRIVATE xlink::kernel)
