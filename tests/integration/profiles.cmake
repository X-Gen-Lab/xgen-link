cmake_minimum_required(VERSION 3.21)

set(work "${SDK_TEST_DIR}")
file(MAKE_DIRECTORY "${work}")
set(configure
    "${CMAKE_COMMAND}"
    -S
    "${SOURCE_DIR}"
    -G
    "${GENERATOR}"
    "-DCMAKE_C_COMPILER=${C_COMPILER}"
    "-DCMAKE_BUILD_TYPE=${BUILD_CONFIG}"
    -DXLINK_BUILD_TESTS=OFF
    -DXLINK_BUILD_EXAMPLES=OFF
    -DXLINK_BUILD_SECURITY_LINUX=OFF
)
if(GENERATOR_PLATFORM)
    list(APPEND configure -A "${GENERATOR_PLATFORM}")
endif()
if(GENERATOR_TOOLSET)
    list(APPEND configure -T "${GENERATOR_TOOLSET}")
endif()
set(expected_micro codec can_frame can_publisher)
set(expected_local kernel)
set(expected_embedded
    kernel
    codec
    transport
    can_frame
    can
    can_publisher
    endpoint_can
    uart
    udp
    messaging
    messaging_can
    time
    runtime
    system
    system_runtime
    stm32_can
    stm32_uart
)
set(expected_router
    codec
    transport
    can_frame
    can
    uart
    udp
    network
    network_can
    system
)
set(expected_full
    ${expected_embedded}
    network
    network_can
    gateway
    security
    management
    assurance
    diagnostics
    fabric
    fabric_evidence
    spi
    rs485
)
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    foreach(profile embedded router full)
        list(
            APPEND expected_${profile}
            socketcan_transport
            record_io_linux
            executor_linux
        )
    endforeach()
    list(APPEND expected_full ipc_linux)
endif()

function(configure_profile profile build)
    execute_process(
        COMMAND ${configure} -B "${build}" "-DXLINK_PROFILE=${profile}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(NOT result EQUAL 0)
        message(
            FATAL_ERROR
            "Profile '${profile}' configuration failed: ${output}${error}"
        )
    endif()
endfunction()

function(check_archives profile build prefix)
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" --build "${build}" --config "${BUILD_CONFIG}"
            --parallel 2
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(NOT result EQUAL 0)
        message(
            FATAL_ERROR
            "Profile '${profile}' build failed: ${output}${error}"
        )
    endif()
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" --install "${build}" --config "${BUILD_CONFIG}"
            --prefix "${prefix}"
        OUTPUT_QUIET
        COMMAND_ERROR_IS_FATAL ANY
    )
    file(GLOB_RECURSE exports RELATIVE "${prefix}" "${prefix}/*/XLink-*.cmake")
    set(installed)
    foreach(export IN LISTS exports)
        get_filename_component(name "${export}" NAME)
        if(name MATCHES "^XLink-([a-z0-9_]+)\\.cmake$")
            list(APPEND installed "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    set(expected ${expected_${profile}} ${ARGN})
    list(SORT expected)
    list(SORT installed)
    if(NOT "${expected}" STREQUAL "${installed}")
        message(
            FATAL_ERROR
            "Profile '${profile}': expected ${expected}, installed ${installed}"
        )
    endif()
endfunction()

# Reconfigure one cache repeatedly. Explicit switches persist and automatic
# switches are recalculated from the selected profile.
set(build "${work}/build")
file(REMOVE_RECURSE "${build}")
foreach(
    profile
    IN
    ITEMS full micro local embedded router
)
    file(REMOVE_RECURSE "${work}/${profile}")
    configure_profile("${profile}" "${build}")
    check_archives("${profile}" "${build}" "${work}/${profile}")
endforeach()
file(REMOVE_RECURSE "${work}/override")
configure_profile(local "${build}" -DXLINK_BUILD_TRANSPORT=ON)
check_archives(local "${build}" "${work}/override" transport)
execute_process(
    COMMAND
        ${configure} -B "${build}" -DXLINK_PROFILE=local -DXLINK_BUILD_CODEC=OFF
        -DXLINK_BUILD_MESSAGING=ON
    RESULT_VARIABLE result
    OUTPUT_QUIET
    ERROR_VARIABLE error
)
if(result EQUAL 0 OR NOT error MATCHES "'messaging' requires 'codec' enabled")
    message(
        FATAL_ERROR
        "Unexpected result for disabled mandatory dependency: ${error}"
    )
endif()
message(
    STATUS
    "Verified five SDK profiles, profile switching and explicit overrides"
)
