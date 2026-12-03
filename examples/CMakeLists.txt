if(NOT CMAKE_CROSSCOMPILING)
    if(TARGET xlink_transport)
        add_executable(xlink_transport_schedule transport_schedule.c)
        target_link_libraries(xlink_transport_schedule PRIVATE xlink::transport)
    endif()
    add_executable(xlink_kernel_local kernel_local.c)
    target_link_libraries(xlink_kernel_local PRIVATE xlink::kernel)
endif()
if(NOT XLINK_BUILD_WIRE)
    return()
endif()

if(CMAKE_SYSTEM_PROCESSOR STREQUAL "attiny85")
    add_executable(xlink_tiny_telemetry flagship/tiny_telemetry.c)
    target_link_libraries(xlink_tiny_telemetry PRIVATE xlink::xlink)
    target_link_options(
        xlink_tiny_telemetry
        PRIVATE "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/xlink_tiny_telemetry.map"
    )
    return()
endif()

add_executable(xlink_tiny_endpoint flagship/tiny_endpoint.c)
target_link_libraries(xlink_tiny_endpoint PRIVATE xlink::xlink)

if(NOT CMAKE_CROSSCOMPILING)
    if(XLINK_HAS_POSIX)
        add_executable(xlink_uart flagship/uart.c)
        target_link_libraries(xlink_uart PRIVATE xlink::xlink)
    endif()
    if(
        XLINK_PROFILE STREQUAL "full"
        AND XLINK_HAS_ROUTING
        AND XLINK_HAS_SECURITY
    )
        add_executable(xlink_capacity flagship/capacity.c)
        target_link_libraries(xlink_capacity PRIVATE xlink::xlink)
    endif()
    add_executable(xlink_wire_peer flagship_ecosystem/wire_peer.c)
    target_link_libraries(xlink_wire_peer PRIVATE xlink::xlink)
    if(XLINK_HAS_ROUTING AND XLINK_HAS_FRAGMENTATION)
        add_executable(xlink_network flagship/network.c)
        target_link_libraries(xlink_network PRIVATE xlink::xlink)
        if(XLINK_HAS_SOCKETCAN)
            target_sources(xlink_network PRIVATE flagship/network_linux.c)
        endif()
    endif()
endif()
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "avr")
    target_compile_definitions(
        xlink_tiny_endpoint
        PRIVATE XLINK_LEAF_RUNTIME_BYTES=384 XLINK_LEAF_MESSAGING_BYTES=144
    )
elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "msp430")
    target_compile_definitions(
        xlink_tiny_endpoint
        PRIVATE XLINK_LEAF_RUNTIME_BYTES=400 XLINK_LEAF_MESSAGING_BYTES=160
    )
elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "armv6-m")
    target_compile_definitions(
        xlink_tiny_endpoint
        PRIVATE
            XLINK_LEAF_RUNTIME_BYTES=512
            XLINK_LEAF_MESSAGING_BYTES=208
            XLINK_SEMIHOST=1
    )
    set(images xlink_tiny_endpoint)
    if(XLINK_HAS_ROUTING)
        foreach(role leaf router)
            set(target xlink_${role}_probe)
            add_executable(
                ${target}
                ../tests/integration/firmware/${role}_probe.c
            )
            target_link_libraries(${target} PRIVATE xlink::xlink)
            target_link_options(
                ${target}
                PRIVATE "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/${target}.map"
            )
            list(APPEND images ${target})
        endforeach()
    endif()
    foreach(target IN LISTS images)
        target_sources(
            ${target}
            PRIVATE ../tests/integration/firmware/cortex_m0.c
        )
        target_link_options(
            ${target}
            PRIVATE
                "-T${CMAKE_CURRENT_SOURCE_DIR}/../tests/integration/firmware/cortex-m0.ld"
        )
    endforeach()
endif()

if(CMAKE_CROSSCOMPILING AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_link_options(
        xlink_tiny_endpoint
        PRIVATE "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/xlink_tiny_endpoint.map"
    )
endif()
