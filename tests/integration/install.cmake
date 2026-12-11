cmake_minimum_required(VERSION 3.21)

file(REMOVE_RECURSE "${SDK_TEST_DIR}")
set(prefix "${SDK_TEST_DIR}/relocated")
execute_process(
    COMMAND
        "${CMAKE_COMMAND}" --install "${PARENT_BUILD}" --config
        "${BUILD_CONFIG}" --prefix "${SDK_TEST_DIR}/original"
    COMMAND_ERROR_IS_FATAL ANY
)
file(RENAME "${SDK_TEST_DIR}/original" "${prefix}")

include("${FIXTURE}/expected.cmake")
string(REPLACE "," ";" present "${COMPONENTS}")
if(NOT present)
    message(FATAL_ERROR "Pass the configured SDK component selection")
endif()
set(expected_headers ${expected_common_headers})
set(missing ${expected_components})
foreach(component IN LISTS present)
    if(NOT component IN_LIST expected_components)
        message(FATAL_ERROR "Unrecognized public component '${component}'")
    endif()
    list(APPEND expected_headers ${expected_headers_${component}})
    list(REMOVE_ITEM missing "${component}")
endforeach()
list(
    APPEND missing
    wire
    reliable
    rpc
    routing
    ota
    unavailable_test_component
)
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
        component STREQUAL "security_linux"
        OR component STREQUAL "fabric_configuration_linux"
        OR (
            component STREQUAL "default"
            AND (
                "security_linux" IN_LIST present
                OR "fabric_configuration_linux" IN_LIST present
            )
        )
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

# Repeated package loads preserve previous imports. Optional dependencies that
# are not usable must leave the previously imported targets untouched.
execute_process(
    COMMAND
        ${configure} -B "${SDK_TEST_DIR}/additive" -DCONSUMER_LANGUAGE=C
        -DADDITIVE=ON -DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=ON
    COMMAND_ERROR_IS_FATAL ANY
)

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
    if(
        result EQUAL 0
        OR NOT error
            MATCHES
            "Unavailable XLink components or dependencies: ${component}"
    )
        message(
            FATAL_ERROR
            "Expected the SDK to reject '${component}': ${error}"
        )
    endif()
endforeach()
foreach(major IN ITEMS 1 2 3 4)
    execute_process(
        COMMAND
            ${configure} -B "${SDK_TEST_DIR}/old-major" -DCONSUMER_LANGUAGE=C
            "-DREJECT_MAJOR=${major}"
        RESULT_VARIABLE result
        ERROR_VARIABLE error
        OUTPUT_QUIET
    )
    if(result EQUAL 0 OR NOT error MATCHES "requested version .${major}.")
        message(
            FATAL_ERROR
            "Expected the SDK to reject package major ${major}: ${error}"
        )
    endif()
endforeach()
list(LENGTH installed_headers header_count)
message(
    STATUS
    "Verified ${components} and ${header_count} installed headers in C11 and C++17"
)
