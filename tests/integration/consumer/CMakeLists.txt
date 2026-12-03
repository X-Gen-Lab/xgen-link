cmake_minimum_required(VERSION 3.21)
if(CONSUMER_LANGUAGE)
    project(ExternalXLink LANGUAGES ${CONSUMER_LANGUAGE})
else()
    project(ExternalXLink LANGUAGES C CXX)
endif()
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
if(CONSUMER_LANGUAGE)
    find_package(
        XLink
        1
        CONFIG
        REQUIRED
        COMPONENTS "${COMPONENT}"
        PATHS "${SDK_PREFIX}"
        NO_DEFAULT_PATH
    )
    if(
        NOT TARGET xlink::${COMPONENT}
        OR (COMPONENT STREQUAL "kernel" AND TARGET xlink::transport)
        OR TARGET xlink::xlink
        OR TARGET OpenSSL::Crypto
    )
        message(
            FATAL_ERROR
            "Standalone ${COMPONENT} component imported an unexpected SDK or target"
        )
    endif()
    set(source "${COMPONENT}.c")
    if(COMPONENT STREQUAL "socketcan_transport")
        set(source transport.c)
    endif()
    add_executable(consumer "${source}")
    if(COMPONENT STREQUAL "socketcan_transport")
        target_compile_definitions(consumer PRIVATE XLINK_TEST_SOCKETCAN_PORT=1)
    endif()
    set_source_files_properties(
        "${source}"
        PROPERTIES LANGUAGE "${CONSUMER_LANGUAGE}"
    )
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
    target_link_libraries(consumer PRIVATE xlink::${COMPONENT})
    enable_testing()
    add_test(NAME installed.${COMPONENT} COMMAND consumer)
    return()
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
