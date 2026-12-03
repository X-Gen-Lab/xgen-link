cmake_minimum_required(VERSION 3.21)
project(XLink VERSION 2.3.0 LANGUAGES C)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(
    XLINK_BUILD_TRANSPORT
    "Build single-hop CAN transport and platform ports"
    ON
)
option(
    XLINK_BUILD_CODEC
    "Build the independent Canonical and Compact codecs"
    ${XLINK_BUILD_TRANSPORT}
)
option(
    XLINK_BUILD_MESSAGING
    "Build reliable delivery, RPC and bounded streams"
    ${XLINK_BUILD_CODEC}
)
if(XLINK_BUILD_MESSAGING AND NOT XLINK_BUILD_CODEC)
    message(FATAL_ERROR "XLINK_BUILD_MESSAGING requires XLINK_BUILD_CODEC")
endif()
option(
    XLINK_BUILD_NETWORK
    "Build static routing and group distribution"
    ${XLINK_BUILD_CODEC}
)
set(gateway_default OFF)
if(XLINK_BUILD_NETWORK AND XLINK_BUILD_MESSAGING)
    set(gateway_default ON)
endif()
option(
    XLINK_BUILD_GATEWAY
    "Build the authorized RPC gateway"
    ${gateway_default}
)
if(XLINK_BUILD_NETWORK AND NOT XLINK_BUILD_CODEC)
    message(FATAL_ERROR "XLINK_BUILD_NETWORK requires XLINK_BUILD_CODEC")
endif()
if(XLINK_BUILD_GATEWAY AND NOT XLINK_BUILD_MESSAGING)
    message(FATAL_ERROR "XLINK_BUILD_GATEWAY requires XLINK_BUILD_MESSAGING")
endif()
option(
    XLINK_BUILD_TIME
    "Build bounded time and freshness evidence"
    ${XLINK_BUILD_CODEC}
)
option(
    XLINK_BUILD_SECURITY
    "Build protected Canonical sessions"
    ${XLINK_BUILD_CODEC}
)
option(
    XLINK_BUILD_MANAGEMENT
    "Build authenticated control-plane snapshots"
    ${XLINK_BUILD_TIME}
)
option(
    XLINK_BUILD_SECURITY_LINUX
    "Build OpenSSL and durable Linux security providers"
    OFF
)
if(XLINK_BUILD_SECURITY AND NOT XLINK_BUILD_CODEC)
    message(FATAL_ERROR "XLINK_BUILD_SECURITY requires XLINK_BUILD_CODEC")
endif()
if(XLINK_BUILD_MANAGEMENT AND NOT XLINK_BUILD_TIME)
    message(FATAL_ERROR "XLINK_BUILD_MANAGEMENT requires XLINK_BUILD_TIME")
endif()
if(XLINK_BUILD_SECURITY_LINUX)
    if(NOT XLINK_BUILD_SECURITY OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(
            FATAL_ERROR
            "XLINK_BUILD_SECURITY_LINUX requires Linux and XLINK_BUILD_SECURITY"
        )
    endif()
    find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)
endif()
option(XLINK_BUILD_TESTS "Build behavioral and integration tests" OFF)
option(XLINK_BUILD_EXAMPLES "Build executable deployments" OFF)

set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/XLink")
set(XLINK_CAPABILITIES)
function(xlink_component name)
    set(target "xlink_${name}")
    add_library(${target} STATIC ${ARGN})
    add_library(xlink::${name} ALIAS ${target})
    target_compile_features(${target} PUBLIC c_std_11)
    set_target_properties(
        ${target}
        PROPERTIES
            EXPORT_NAME "${name}"
            C_STANDARD 11
            C_STANDARD_REQUIRED YES
            C_EXTENSIONS OFF
    )
    target_include_directories(
        ${target}
        PUBLIC
            "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
            "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    )
    install(
        TARGETS ${target}
        EXPORT ${target}Targets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    )
    install(
        EXPORT ${target}Targets
        FILE "XLink-${name}.cmake"
        NAMESPACE xlink::
        DESTINATION "${package_dir}"
    )
    list(APPEND XLINK_CAPABILITIES "${name}")
    set(XLINK_CAPABILITIES "${XLINK_CAPABILITIES}" PARENT_SCOPE)
endfunction()

set(public_include "${CMAKE_INSTALL_INCLUDEDIR}/xlink")
xlink_component(kernel src/runtime/kernel.c src/runtime/partition.c)
install(FILES include/xlink/base/status.h DESTINATION "${public_include}/base")
install(
    FILES include/xlink/runtime/kernel.h
    DESTINATION "${public_include}/runtime"
)

if(XLINK_BUILD_CODEC)
    xlink_component(codec
        src/codec/canonical/record.c
        src/codec/compact/sample.c
        src/codec/protected/record.c
    )
    install(
        DIRECTORY include/xlink/codec
        DESTINATION "${public_include}"
        FILES_MATCHING
        PATTERN "*.h"
    )
endif()
if(XLINK_BUILD_TIME)
    xlink_component(time src/time/clock.c)
    install(
        FILES include/xlink/time/clock.h
        DESTINATION "${public_include}/time"
    )
endif()
if(XLINK_BUILD_SECURITY)
    xlink_component(security src/security/session.c)
    target_link_libraries(xlink_security PUBLIC xlink::codec)
    install(
        FILES include/xlink/security/session.h
        DESTINATION "${public_include}/security"
    )
endif()
if(XLINK_BUILD_MANAGEMENT)
    xlink_component(management src/management/snapshot.c)
    target_link_libraries(xlink_management PUBLIC xlink::time)
    install(
        FILES include/xlink/management/snapshot.h
        DESTINATION "${public_include}/management"
    )
endif()
if(XLINK_BUILD_SECURITY AND XLINK_BUILD_MANAGEMENT)
    xlink_component(assurance src/security/assurance.c)
    target_link_libraries(
        xlink_assurance
        PUBLIC xlink::security xlink::management
    )
    install(
        FILES include/xlink/security/assurance.h
        DESTINATION "${public_include}/security"
    )
endif()
if(XLINK_BUILD_SECURITY_LINUX)
    xlink_component(security_linux ports/linux/aead.c ports/linux/counter_store.c)
    target_link_libraries(
        xlink_security_linux
        PUBLIC xlink::security
        PRIVATE OpenSSL::Crypto
    )
    install(
        FILES include/xlink/ports/linux/security.h
        DESTINATION "${public_include}/ports/linux"
    )
endif()
if(XLINK_BUILD_MESSAGING)
    xlink_component(messaging
        src/messaging/delivery.c
        src/messaging/port.c
        src/messaging/stream.c
    )
    target_link_libraries(xlink_messaging PUBLIC xlink::codec)
    install(
        FILES
            include/xlink/messaging/delivery.h
            include/xlink/messaging/port.h
            include/xlink/messaging/stream.h
        DESTINATION "${public_include}/messaging"
    )
endif()
if(XLINK_BUILD_NETWORK OR (XLINK_BUILD_TRANSPORT AND XLINK_BUILD_CODEC))
    install(
        FILES include/xlink/base/requirements.h
        DESTINATION "${public_include}/base"
    )
endif()
if(XLINK_BUILD_NETWORK)
    xlink_component(network src/network/router.c)
    target_link_libraries(xlink_network PUBLIC xlink::codec)
    if(XLINK_BUILD_SECURITY)
        target_compile_definitions(
            xlink_network
            PRIVATE XLINK_NETWORK_PROTECTED=1
        )
    endif()
    install(
        FILES include/xlink/network/router.h
        DESTINATION "${public_include}/network"
    )
endif()
if(XLINK_BUILD_GATEWAY)
    xlink_component(gateway src/network/gateway.c)
    target_link_libraries(xlink_gateway PUBLIC xlink::messaging)
    install(
        FILES include/xlink/network/gateway.h
        DESTINATION "${public_include}/network"
    )
endif()
if(XLINK_BUILD_TRANSPORT)
    xlink_component(transport
        src/bindings/can/frame.c
        src/transport/budget.c
        src/transport/rx.c
        src/transport/tx.c
    )
    install(
        DIRECTORY include/xlink/transport
        DESTINATION "${public_include}"
        FILES_MATCHING
        PATTERN "*.h"
    )
    install(
        FILES include/xlink/bindings/can/frame.h
        DESTINATION "${public_include}/bindings/can"
    )

    if(XLINK_BUILD_CODEC)
        xlink_component(endpoint src/runtime/endpoint.c src/bindings/can/publisher.c)
        target_link_libraries(
            xlink_endpoint
            PUBLIC xlink::kernel xlink::codec xlink::transport
        )
        install(
            FILES include/xlink/runtime/endpoint.h
            DESTINATION "${public_include}/runtime"
        )
        install(
            FILES include/xlink/bindings/can/publisher.h
            DESTINATION "${public_include}/bindings/can"
        )
    endif()
    if(XLINK_BUILD_MESSAGING)
        xlink_component(messaging_can src/messaging/can.c)
        target_link_libraries(
            xlink_messaging_can
            PUBLIC xlink::messaging xlink::transport
        )
        install(
            FILES include/xlink/messaging/can.h
            DESTINATION "${public_include}/messaging"
        )
    endif()
    if(XLINK_BUILD_NETWORK)
        xlink_component(network_can src/network/can.c)
        target_link_libraries(
            xlink_network_can
            PUBLIC xlink::network xlink::transport
        )
        install(
            FILES include/xlink/network/can.h
            DESTINATION "${public_include}/network"
        )
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        xlink_component(socketcan_transport ports/linux/socketcan.c)
        target_link_libraries(xlink_socketcan_transport PUBLIC xlink::transport)
        install(
            FILES include/xlink/ports/linux/socketcan.h
            DESTINATION "${public_include}/ports/linux"
        )
    endif()
endif()

if(XLINK_BUILD_EXAMPLES OR XLINK_BUILD_TESTS)
    add_subdirectory(examples)
endif()
if(XLINK_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

configure_package_config_file(
    cmake/XLinkConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfig.cmake"
    INSTALL_DESTINATION "${package_dir}"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfigVersion.cmake"
    COMPATIBILITY SameMajorVersion
)
install(
    FILES
        "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfigVersion.cmake"
    DESTINATION "${package_dir}"
)
