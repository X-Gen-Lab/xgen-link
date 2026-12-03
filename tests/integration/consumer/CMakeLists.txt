cmake_minimum_required(VERSION 3.21)
project(ExternalXLink LANGUAGES C CXX)
if(REJECT_COMPONENT)
    find_package(
        XLink
        1
        CONFIG
        REQUIRED
        COMPONENTS "${REJECT_COMPONENT}"
        PATHS "${SDK_PREFIX}"
        NO_DEFAULT_PATH
    )
    message(FATAL_ERROR "Package unexpectedly accepted ${REJECT_COMPONENT}")
endif()
string(REPLACE "," ";" expected "${EXPECTED_COMPONENTS}")
find_package(
    XLink
    1
    CONFIG
    REQUIRED
    COMPONENTS ${expected}
    PATHS "${SDK_PREFIX}"
    NO_DEFAULT_PATH
)
list(SORT expected)
list(SORT XLink_CAPABILITIES)
if(
    NOT XLink_PROFILE STREQUAL EXPECTED_PROFILE
    OR NOT "${XLink_CAPABILITIES}" STREQUAL "${expected}"
)
    message(
        FATAL_ERROR
        "Package reports '${XLink_PROFILE}: ${XLink_CAPABILITIES}', expected '${EXPECTED_PROFILE}: ${expected}'"
    )
endif()

# Each header is the first and only include in a distinct translation unit.
# Keep the translation unit valid even for a header disabled by this profile.
file(GLOB_RECURSE headers RELATIVE "${SDK_HEADERS}" "${SDK_HEADERS}/*.h")
add_executable(consumer main.cpp packet.c)
set_target_properties(
    consumer
    PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED YES
        C_EXTENSIONS OFF
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED YES
        CXX_EXTENSIONS OFF
)
target_link_libraries(consumer PRIVATE xlink::xlink)
foreach(header IN LISTS headers)
    foreach(ext c cpp)
        set(source "${CMAKE_CURRENT_BINARY_DIR}/headers/${header}.${ext}")
        file(
            WRITE "${source}"
            "#include <xlink/${header}>\ntypedef int xlink_header_compiles;\n"
        )
        target_sources(consumer PRIVATE "${source}")
    endforeach()
endforeach()
enable_testing()
add_test(NAME installed.consumer COMMAND consumer)
