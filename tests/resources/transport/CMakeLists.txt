cmake_minimum_required(VERSION 3.21)
project(XLinkTransportMeasurement LANGUAGES C)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_subdirectory("../../.." xlink EXCLUDE_FROM_ALL)

set(corpus "${CMAKE_CURRENT_BINARY_DIR}/m3_vectors.h")
add_custom_command(
    OUTPUT "${corpus}"
    COMMAND
        Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/vectors.py"
        "${corpus}"
    DEPENDS
        vectors.py
        "../../../tests/vectors/encoding.json"
        "../../../tests/research/m1/codec/workloads.json"
        "../../../tests/research/m1/transport/vectors.json"
    VERBATIM
)
add_custom_target(m3_vectors DEPENDS "${corpus}")
set(images)
if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "attiny85")
    list(APPEND images classic fd)
endif()
if(TARGET xlink::endpoint_can)
    list(APPEND images compact)
    if(NOT CMAKE_CROSSCOMPILING OR CMAKE_SYSTEM_PROCESSOR STREQUAL "attiny85")
        list(APPEND images direct publisher)
    endif()
endif()
foreach(image IN LISTS images)
    set(component xlink::endpoint_can)
    if(image STREQUAL "publisher")
        add_executable(m3_publisher publisher.c)
        set(component xlink::can_publisher)
    elseif(image STREQUAL "compact" OR image STREQUAL "direct")
        add_executable("m3_${image}" compact.c)
        if(image STREQUAL "direct")
            target_compile_definitions(m3_direct PRIVATE M3_DIRECT=1)
        endif()
    else()
        set(component xlink::can)
        add_executable("m3_${image}" interleaved.c)
        if(image STREQUAL "classic")
            target_compile_definitions("m3_${image}" PRIVATE M3_MTU=8)
        else()
            target_compile_definitions("m3_${image}" PRIVATE M3_MTU=64)
        endif()
    endif()
    add_dependencies("m3_${image}" m3_vectors)
    target_include_directories(
        "m3_${image}"
        PRIVATE "${CMAKE_CURRENT_BINARY_DIR}"
    )
    target_compile_features("m3_${image}" PRIVATE c_std_11)
    set_target_properties(
        "m3_${image}"
        PROPERTIES C_EXTENSIONS OFF OUTPUT_NAME "m3-${image}"
    )
    target_link_libraries("m3_${image}" PRIVATE ${component})
    if(CMAKE_CROSSCOMPILING)
        target_compile_options("m3_${image}" PRIVATE -ffreestanding)
        set_target_properties("m3_${image}" PROPERTIES SUFFIX ".elf")
        target_link_options(
            "m3_${image}"
            PRIVATE "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/m3-${image}.map"
        )
    endif()
    if(CMAKE_SYSTEM_PROCESSOR STREQUAL "armv6-m")
        target_sources(
            "m3_${image}"
            PRIVATE "../../../tools/support/firmware/cortex_m0.c"
        )
        target_link_options(
            "m3_${image}"
            PRIVATE
                "-T${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/support/firmware/cortex-m0.ld"
        )
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(avr|attiny85)$")
        # AVR ld only publishes this observer boundary on request when .bss is empty.
        target_link_options("m3_${image}" PRIVATE "-Wl,--undefined=__bss_end")
    endif()
endforeach()
