cmake_minimum_required(VERSION 3.21)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(xlink_zephyr_demo LANGUAGES C)
set(CMAKE_INSTALL_LIBDIR
    lib
    CACHE STRING
    "Library layout for the firmware subbuild"
)
include("../../robot/rtos.cmake")
foreach(
    component
    IN
    ITEMS kernel codec transport endpoint time
)
    if(TARGET xlink_${component})
        target_link_libraries(
            xlink_${component}
            PRIVATE "$<BUILD_INTERFACE:zephyr_interface>"
        )
    endif()
endforeach()
target_sources(app PRIVATE main.c ../owner.c ../../../ports/zephyr/wake.c)
xlink_rtos_owner(app)
