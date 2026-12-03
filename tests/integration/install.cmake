file(REMOVE_RECURSE "${SDK_TEST_DIR}")
set(prefix "${SDK_TEST_DIR}/relocated")
execute_process(
    COMMAND
        "${CMAKE_COMMAND}" --install "${PARENT_BUILD}" --config
        "${BUILD_CONFIG}" --prefix "${SDK_TEST_DIR}/original"
    COMMAND_ERROR_IS_FATAL ANY
)
file(RENAME "${SDK_TEST_DIR}/original" "${prefix}")

set(missing unavailable_test_component)
set(present kernel)
set(installed "${prefix}/${INCLUDE_SUBDIR}/xlink")
if(WITH_WIRE)
    file(
        GLOB_RECURSE source_headers
        RELATIVE "${SOURCE_HEADERS}"
        "${SOURCE_HEADERS}/*.h"
    )
    list(FILTER source_headers EXCLUDE REGEX "^transport_")
    set(generated "${PARENT_BUILD}/generated/xlink")
    file(
        GLOB_RECURSE generated_headers
        RELATIVE "${generated}"
        "${generated}/*.h"
    )
    set(expected_headers ${source_headers} ${generated_headers})
    list(REMOVE_DUPLICATES expected_headers)
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -E compare_files "${generated}/config.h"
            "${installed}/config.h"
        COMMAND_ERROR_IS_FATAL ANY
    )
    file(
        STRINGS "${generated}/config.h"
        flags
        REGEX "^#define XLINK_HAS_[A-Z0-9_]+ [01]$"
    )
    if(NOT flags)
        message(
            FATAL_ERROR
            "The producer configuration contains no capability flags"
        )
    endif()
    list(APPEND present wire reliable rpc)
    foreach(flag IN LISTS flags)
        string(REGEX MATCH "XLINK_HAS_([A-Z0-9_]+) ([01])$" match "${flag}")
        string(TOLOWER "${CMAKE_MATCH_1}" component)
        if(CMAKE_MATCH_2)
            list(APPEND present "${component}")
        else()
            list(APPEND missing "${component}")
        endif()
    endforeach()
else()
    set(expected_headers kernel.h status.h)
    list(APPEND missing wire)
endif()

if(WITH_TRANSPORT)
    list(APPEND present transport)
    list(
        APPEND expected_headers
        transport_budget.h
        transport_endpoint.h
        transport_leaf.h
        transport_frame.h
        transport_rx.h
        transport_tx.h
    )
else()
    list(APPEND missing transport)
endif()
if(WITH_SOCKETCAN_TRANSPORT)
    list(APPEND present socketcan_transport)
    list(APPEND expected_headers transport_socketcan.h)
else()
    list(APPEND missing socketcan_transport)
endif()
file(GLOB_RECURSE installed_headers RELATIVE "${installed}" "${installed}/*.h")
list(SORT expected_headers)
list(SORT installed_headers)
if(
    NOT expected_headers
    OR NOT "${expected_headers}" STREQUAL "${installed_headers}"
)
    message(
        FATAL_ERROR
        "Installed public headers differ: expected '${expected_headers}', installed '${installed_headers}'"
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
    "-DEXPECTED_PROFILE=${PROFILE}"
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
function(build_consumer build)
    execute_process(
        COMMAND ${configure} -B "${build}" ${ARGN}
        COMMAND_ERROR_IS_FATAL ANY
    )
    execute_process(
        COMMAND "${CMAKE_COMMAND}" --build "${build}" --config "${BUILD_CONFIG}"
        COMMAND_ERROR_IS_FATAL ANY
    )
    execute_process(
        COMMAND
            "${CMAKE_CTEST_COMMAND}" --test-dir "${build}" -C "${BUILD_CONFIG}"
            --no-tests=error --output-on-failure
        COMMAND_ERROR_IS_FATAL ANY
    )
endfunction()
if(WITH_WIRE)
    build_consumer("${SDK_TEST_DIR}/wire")
endif()
foreach(language C CXX)
    build_consumer("${SDK_TEST_DIR}/kernel-${language}" "-DCONSUMER_LANGUAGE=${language}" -DCOMPONENT=kernel -DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=ON)
    if(WITH_TRANSPORT)
        build_consumer("${SDK_TEST_DIR}/transport-${language}" "-DCONSUMER_LANGUAGE=${language}" -DCOMPONENT=transport -DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=ON)
    endif()
    if(WITH_SOCKETCAN_TRANSPORT)
        build_consumer("${SDK_TEST_DIR}/socketcan-${language}" "-DCONSUMER_LANGUAGE=${language}" -DCOMPONENT=socketcan_transport -DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=ON)
    endif()
endforeach()

# Probe each missing requirement separately. A compiler/dependency/configuration
# failure cannot satisfy the expected package-level rejection.
foreach(component IN LISTS missing)
    execute_process(
        COMMAND
            ${configure} -B "${SDK_TEST_DIR}/rejection"
            "-DREJECT_COMPONENT=${component}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(result EQUAL 0 OR NOT error MATCHES "set XLink_FOUND to FALSE")
        message(
            FATAL_ERROR
            "Expected the relocated SDK to reject '${component}': ${output}\n${error}"
        )
    endif()
endforeach()
list(LENGTH installed_headers count)
message(
    STATUS
    "${PROFILE}: ${count} public headers checked in C11 and C++17; rejected '${missing}'"
)
