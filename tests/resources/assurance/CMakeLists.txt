cmake_minimum_required(VERSION 3.21)
project(XLinkAssuranceMeasurement LANGUAGES C)

add_subdirectory("../../.." xlink EXCLUDE_FROM_ALL)
if(NOT TARGET xlink::management OR NOT TARGET xlink::assurance)
    message(
        FATAL_ERROR
        "The reference deployment needs xlink::management and xlink::assurance"
    )
endif()

foreach(case policy protected)
    set(image "m6_${case}")
    set(filename "m6-${case}")
    add_executable("${image}" "${case}.c")
    set(component xlink::management)
    if(case STREQUAL "protected")
        set(component xlink::assurance)
    endif()
    target_link_libraries("${image}" PRIVATE "${component}")
    set_target_properties(
        "${image}"
        PROPERTIES
            C_STANDARD 11
            C_STANDARD_REQUIRED YES
            C_EXTENSIONS OFF
            OUTPUT_NAME "${filename}"
    )
    if(CMAKE_CROSSCOMPILING)
        set_target_properties("${image}" PROPERTIES SUFFIX ".elf")
        target_link_options(
            "${image}"
            PRIVATE "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/${filename}.map"
        )
    endif()
    if(CMAKE_SYSTEM_PROCESSOR STREQUAL "armv6-m")
        target_sources(
            "${image}"
            PRIVATE "../../../tools/support/firmware/cortex_m0.c"
        )
        target_link_options(
            "${image}"
            PRIVATE
                "-T${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/support/firmware/cortex-m0.ld"
        )
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(avr|attiny85)$")
        target_link_options("${image}" PRIVATE "-Wl,--undefined=__bss_end")
    endif()
endforeach()
