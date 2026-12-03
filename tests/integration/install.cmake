file(REMOVE_RECURSE "${SDK_TEST_DIR}")
set(prefix "${SDK_TEST_DIR}/relocated")
execute_process(
    COMMAND
        "${CMAKE_COMMAND}" --install "${PARENT_BUILD}" --config
        "${BUILD_CONFIG}" --prefix "${SDK_TEST_DIR}/original"
    COMMAND_ERROR_IS_FATAL ANY
)
file(RENAME "${SDK_TEST_DIR}/original" "${prefix}")

# Keep the expected product surface independent of the producer's install rules.
set(present kernel)
set(missing
    wire
    reliable
    rpc
    routing
    ota
    unavailable_test_component
)
set(expected_headers base/status.h runtime/kernel.h)
if(WITH_CODEC)
    list(APPEND present codec)
    list(
        APPEND expected_headers
        codec/canonical.h
        codec/compact.h
        codec/protected.h
    )
else()
    list(APPEND missing codec)
endif()
foreach(
    component
    IN
    ITEMS time security management assurance security_linux
)
    string(TOUPPER "${component}" setting)
    if(WITH_${setting})
        list(APPEND present ${component})
    else()
        list(APPEND missing ${component})
    endif()
endforeach()
if(WITH_TIME)
    list(APPEND expected_headers time/clock.h)
endif()
if(WITH_SECURITY)
    list(APPEND expected_headers security/session.h)
endif()
if(WITH_MANAGEMENT)
    list(APPEND expected_headers management/snapshot.h)
endif()
if(WITH_ASSURANCE)
    list(APPEND expected_headers security/assurance.h)
endif()
if(WITH_SECURITY_LINUX)
    list(APPEND expected_headers ports/linux/security.h)
endif()
if(WITH_TRANSPORT)
    list(APPEND present transport)
    list(
        APPEND expected_headers
        bindings/can/frame.h
        transport/budget.h
        transport/rx.h
        transport/tx.h
    )
else()
    list(APPEND missing transport)
endif()
if(WITH_MESSAGING)
    list(APPEND present messaging)
    list(
        APPEND expected_headers
        messaging/delivery.h
        messaging/port.h
        messaging/stream.h
    )
else()
    list(APPEND missing messaging)
endif()
if(WITH_MESSAGING_CAN)
    list(APPEND present messaging_can)
    list(APPEND expected_headers messaging/can.h)
else()
    list(APPEND missing messaging_can)
endif()
if(WITH_NETWORK)
    list(APPEND present network)
    list(APPEND expected_headers network/router.h)
else()
    list(APPEND missing network)
endif()
if(WITH_NETWORK_CAN)
    list(APPEND present network_can)
    list(APPEND expected_headers network/can.h)
else()
    list(APPEND missing network_can)
endif()
if(WITH_GATEWAY)
    list(APPEND present gateway)
    list(APPEND expected_headers network/gateway.h)
else()
    list(APPEND missing gateway)
endif()
if(WITH_NETWORK OR WITH_ENDPOINT)
    list(APPEND expected_headers base/requirements.h)
endif()
if(WITH_ENDPOINT)
    list(APPEND present endpoint)
    list(APPEND expected_headers bindings/can/publisher.h runtime/endpoint.h)
else()
    list(APPEND missing endpoint)
endif()
if(WITH_SOCKETCAN_TRANSPORT)
    list(APPEND present socketcan_transport)
    list(APPEND expected_headers ports/linux/socketcan.h)
else()
    list(APPEND missing socketcan_transport)
endif()
set(installed "${prefix}/${INCLUDE_SUBDIR}/xlink")
file(GLOB_RECURSE installed_headers RELATIVE "${installed}" "${installed}/*")
list(SORT expected_headers)
if(NOT "${expected_headers}" STREQUAL "${installed_headers}")
    message(
        FATAL_ERROR
        "Installed headers: expected '${expected_headers}', found '${installed_headers}'"
    )
endif()

set(expected_archives)
foreach(component IN LISTS present)
    list(
        APPEND expected_archives
        "${STATIC_PREFIX}xlink_${component}${STATIC_SUFFIX}"
    )
endforeach()
list(SORT expected_archives)
set(lib "${prefix}/${LIB_SUBDIR}")
file(GLOB archives RELATIVE "${lib}" "${lib}/*${STATIC_SUFFIX}")
file(GLOB programs "${prefix}/${BIN_SUBDIR}/*")
if(NOT "${archives}" STREQUAL "${expected_archives}" OR programs)
    message(
        FATAL_ERROR
        "Expected archives '${expected_archives}', found '${archives}' and programs '${programs}'"
    )
endif()

string(JOIN "," components ${present})
set(configure
    "${CMAKE_COMMAND}"
    -S
    "${FIXTURE}"
    -G
    "${GENERATOR}"
    "-DSDK_PREFIX=${prefix}"
    "-DSDK_HEADERS=${installed}"
    "-DEXPECTED_COMPONENTS=${components}"
    "-DCMAKE_BUILD_TYPE=${BUILD_CONFIG}"
    "-DCMAKE_C_COMPILER=${C_COMPILER}"
    "-DCMAKE_C_FLAGS=${C_FLAGS}"
    "-DCMAKE_CXX_FLAGS=${CXX_FLAGS}"
    "-DCMAKE_EXE_LINKER_FLAGS=${LINK_FLAGS}"
)
if(CXX_COMPILER)
    list(APPEND configure "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
if(GENERATOR_PLATFORM)
    list(APPEND configure -A "${GENERATOR_PLATFORM}")
endif()
if(GENERATOR_TOOLSET)
    list(APPEND configure -T "${GENERATOR_TOOLSET}")
endif()

# A fresh consumer project per request exposes accidental imports even when
# the missing dependencies would be available to another project on the host.
foreach(component IN ITEMS default ${present})
    set(allow_ssl OFF)
    set(disable_ssl ON)
    if(
        WITH_SECURITY_LINUX
        AND (component STREQUAL "default" OR component STREQUAL "security_linux")
    )
        set(allow_ssl ON)
        set(disable_ssl OFF)
    endif()
    foreach(language C CXX)
        set(build "${SDK_TEST_DIR}/${component}-${language}")
        execute_process(
            COMMAND
                ${configure} -B "${build}" "-DCOMPONENT=${component}"
                "-DCONSUMER_LANGUAGE=${language}" "-DALLOW_SSL=${allow_ssl}"
                "-DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=${disable_ssl}"
            COMMAND_ERROR_IS_FATAL ANY
        )
        execute_process(
            COMMAND
                "${CMAKE_COMMAND}" --build "${build}" --config "${BUILD_CONFIG}"
            COMMAND_ERROR_IS_FATAL ANY
        )
        execute_process(
            COMMAND
                "${CMAKE_CTEST_COMMAND}" --test-dir "${build}" -C
                "${BUILD_CONFIG}" --no-tests=error --output-on-failure
            COMMAND_ERROR_IS_FATAL ANY
        )
    endforeach()
endforeach()

# Check the package's own rejection message; a compiler failure cannot satisfy it.
foreach(component IN LISTS missing)
    execute_process(
        COMMAND
            ${configure} -B "${SDK_TEST_DIR}/rejection" -DCONSUMER_LANGUAGE=C
            "-DREJECT_COMPONENT=${component}"
        RESULT_VARIABLE result
        ERROR_VARIABLE error
        OUTPUT_QUIET
    )
    if(result EQUAL 0 OR NOT error MATCHES "set XLink_FOUND to FALSE")
        message(
            FATAL_ERROR
            "Expected the SDK to reject '${component}': ${error}"
        )
    endif()
endforeach()
execute_process(
    COMMAND
        ${configure} -B "${SDK_TEST_DIR}/old-major" -DCONSUMER_LANGUAGE=C
        -DREJECT_MAJOR=1
    RESULT_VARIABLE result
    ERROR_VARIABLE error
    OUTPUT_QUIET
)
if(result EQUAL 0 OR NOT error MATCHES "requested version .1.")
    message(
        FATAL_ERROR
        "Expected the SDK to reject the Wire v1 package major: ${error}"
    )
endif()
list(LENGTH installed_headers header_count)
message(
    STATUS
    "Verified ${components} and ${header_count} installed headers in C11 and C++17"
)
