cmake_minimum_required(VERSION 3.21)
project(ExternalXLink LANGUAGES ${CONSUMER_LANGUAGE})

include(expected.cmake)

set(package_path PATHS "${SDK_PREFIX}" NO_DEFAULT_PATH)
if(REJECT_COMPONENT)
    find_package(
        XLink
        5
        CONFIG
        REQUIRED
        COMPONENTS ${REJECT_COMPONENT} ${package_path}
    )
    message(FATAL_ERROR "Unexpectedly accepted ${REJECT_COMPONENT}")
endif()
if(REJECT_MAJOR)
    find_package(XLink ${REJECT_MAJOR} CONFIG REQUIRED ${package_path})
    message(FATAL_ERROR "Unexpectedly accepted package major ${REJECT_MAJOR}")
endif()

string(REPLACE "," ";" present "${EXPECTED_COMPONENTS}")
if(ADDITIVE)
    set(requestable ${present})
    list(REMOVE_ITEM requestable security_linux fabric_configuration_linux)
    list(GET requestable 0 first)
    list(GET requestable -1 last)
    find_package(XLink 5 CONFIG REQUIRED COMPONENTS ${first} ${package_path})
    find_package(
        XLink
        5
        CONFIG
        REQUIRED
        COMPONENTS ${last}
        OPTIONAL_COMPONENTS
            security_linux
            fabric_configuration_linux
            ${package_path}
    )
    if(XLink_security_linux_FOUND OR XLink_fabric_configuration_linux_FOUND)
        message(
            FATAL_ERROR
            "An optional component with a missing dependency was imported"
        )
    endif()
    set(expected_targets
        ${first}
        ${last}
        ${expected_requires_${first}}
        ${expected_requires_${last}}
    )
    list(REMOVE_DUPLICATES expected_targets)
elseif(COMPONENT STREQUAL "default")
    find_package(XLink 5 CONFIG REQUIRED ${package_path})
    set(expected_targets ${present})
    list(GET present 0 library)
else()
    find_package(
        XLink
        5
        CONFIG
        REQUIRED
        COMPONENTS ${COMPONENT}
        OPTIONAL_COMPONENTS unavailable_test_component ${package_path}
    )
    if(XLink_unavailable_test_component_FOUND)
        message(
            FATAL_ERROR
            "Unexpectedly enabled an unavailable optional component"
        )
    endif()
    set(expected_targets ${COMPONENT} ${expected_requires_${COMPONENT}})
    set(library ${COMPONENT})
endif()
get_property(imported DIRECTORY PROPERTY IMPORTED_TARGETS)
list(FILTER imported INCLUDE REGEX "^xlink::")
list(TRANSFORM expected_targets PREPEND "xlink::")
list(SORT expected_targets)
list(SORT imported)
list(SORT present)
list(SORT XLink_CAPABILITIES)
if(
    NOT "${expected_targets}" STREQUAL "${imported}"
    OR NOT "${present}" STREQUAL "${XLink_CAPABILITIES}"
    OR DEFINED XLink_PROFILE
    OR (NOT ALLOW_SSL AND TARGET OpenSSL::Crypto)
    OR (ALLOW_SSL AND NOT TARGET OpenSSL::Crypto)
)
    message(
        FATAL_ERROR
        "Request for '${COMPONENT}' imported '${imported}' and reported '${XLink_CAPABILITIES}'"
    )
endif()

if(ADDITIVE)
    return()
endif()
set(source "${library}.c")
add_executable(consumer "${source}")
set_source_files_properties(
    "${source}"
    PROPERTIES LANGUAGE ${CONSUMER_LANGUAGE}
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
target_link_libraries(consumer PRIVATE xlink::${library})
if(COMPONENT STREQUAL "default")
    # Every installed header must be self-contained in either language.
    if(CONSUMER_LANGUAGE STREQUAL "C")
        set(ext c)
    else()
        set(ext cpp)
    endif()
    file(GLOB_RECURSE headers RELATIVE "${SDK_HEADERS}" "${SDK_HEADERS}/*.h")
    foreach(header IN LISTS headers)
        set(probe "${CMAKE_CURRENT_BINARY_DIR}/headers/${header}.${ext}")
        file(
            WRITE "${probe}"
            "#include <xlink/${header}>\ntypedef int xlink_header_compiles;\n"
        )
        target_sources(consumer PRIVATE "${probe}")
    endforeach()
endif()
enable_testing()
add_test(NAME installed.${COMPONENT} COMMAND consumer)
