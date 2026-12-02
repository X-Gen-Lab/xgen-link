cmake_minimum_required(VERSION 3.21)
project(XLink VERSION 1.0.0 LANGUAGES C)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(XLINK_PROFILE full CACHE STRING "Producer capability preset")
set(profiles tiny standard advanced full)
set_property(CACHE XLINK_PROFILE PROPERTY STRINGS ${profiles})
list(FIND profiles "${XLINK_PROFILE}" XLINK_PROFILE_LEVEL)
if(XLINK_PROFILE_LEVEL LESS 0)
    message(FATAL_ERROR "Unknown XLINK_PROFILE '${XLINK_PROFILE}'")
endif()

set(standard OFF)
set(advanced OFF)
if(XLINK_PROFILE_LEVEL GREATER_EQUAL 1)
    set(standard ON)
endif()
if(XLINK_PROFILE_LEVEL GREATER_EQUAL 2)
    set(advanced ON)
endif()
option(XLINK_HAS_ROUTING "Forward transit traffic" ${advanced})
option(XLINK_HAS_DISCOVERY "Maintain the device directory" ${advanced})
option(XLINK_HAS_SECURITY "Enable endpoint AEAD providers" ${advanced})
option(XLINK_HAS_PUBSUB "Publish and subscribe to topics" ${standard})
option(
    XLINK_HAS_FRAGMENTATION
    "Segment packets on bounded CAN links"
    ${standard}
)
option(XLINK_HAS_STREAM "Transfer application stream blocks" ${standard})
option(
    XLINK_HAS_COMPACT_CAN
    "Single-frame CAN channels for fixed control data"
    ${standard}
)
option(XLINK_HAS_OTA "Enable the signed update service" ON)
set(host_crypto OFF)
if(advanced AND NOT CMAKE_CROSSCOMPILING AND UNIX AND XLINK_HAS_SECURITY)
    set(host_crypto ON)
endif()
option(
    XLINK_HAS_OPENSSL
    "Build host AEAD and signed image providers"
    ${host_crypto}
)
option(XLINK_HAS_POSIX "Enable nonblocking POSIX descriptor bindings" ${UNIX})
set(host_shared_memory OFF)
if(XLINK_PROFILE_LEVEL EQUAL 3 AND XLINK_HAS_POSIX AND NOT CMAKE_CROSSCOMPILING)
    set(host_shared_memory ON)
endif()
if(host_shared_memory OR XLINK_HAS_SHARED_MEMORY)
    include(CheckCSourceCompiles)
    check_c_source_compiles(
        [=[
        #include <limits.h>
        #include <stdatomic.h>
        #include <stdint.h>
        _Static_assert(UINT_MAX == UINT32_MAX && ATOMIC_INT_LOCK_FREE == 2,
                       "The mapping requires lock-free 32-bit unsigned atomics");
        int main(void) { return 0; }
    ]=]
        XLINK_LOCK_FREE_32
    )
    if(NOT XLINK_LOCK_FREE_32)
        set(host_shared_memory OFF)
    endif()
endif()
option(
    XLINK_HAS_SHARED_MEMORY
    "SPSC datagrams in a coherent shared mapping"
    ${host_shared_memory}
)
if(XLINK_HAS_SHARED_MEMORY AND NOT XLINK_LOCK_FREE_32)
    message(
        FATAL_ERROR
        "Shared memory requires always-lock-free 32-bit unsigned C11 atomics"
    )
endif()
set(can_default OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND XLINK_HAS_POSIX)
    set(can_default ON)
endif()
option(XLINK_HAS_SOCKETCAN "Enable Linux SocketCAN binding" ${can_default})
if(XLINK_HAS_SOCKETCAN AND NOT XLINK_HAS_POSIX)
    message(FATAL_ERROR "SocketCAN requires POSIX descriptor bindings")
endif()
option(XLINK_BUILD_TESTS "Build behavioral and integration tests" OFF)
option(XLINK_BUILD_EXAMPLES "Build executable deployments" OFF)
set(host_daemon OFF)
if(XLINK_HAS_POSIX AND XLINK_HAS_ROUTING)
    set(host_daemon ON)
endif()
option(XLINK_BUILD_DAEMON "Build the Unix/UDP routing daemon" ${host_daemon})
set(full_topology OFF)
if(XLINK_PROFILE_LEVEL EQUAL 3 AND XLINK_HAS_ROUTING AND XLINK_HAS_SECURITY)
    set(full_topology ON)
endif()
option(
    XLINK_HAS_TOPOLOGY
    "Compute authenticated leased mesh routes"
    ${full_topology}
)
if(XLINK_HAS_TOPOLOGY AND (NOT XLINK_HAS_ROUTING OR NOT XLINK_HAS_SECURITY))
    message(
        FATAL_ERROR
        "Mesh topology requires routing and authenticated endpoints"
    )
endif()

add_library(
    xlink
    STATIC
    src/codec/wire.c
    src/core/runtime.c
    src/core/route.c
    src/core/admission.c
    src/core/dispatch.c
    src/messaging/messaging.c
    src/messaging/send.c
    src/messaging/receive.c
    src/os/executor.c
    src/bindings/stream.c
    src/bindings/datagram.c
    src/bindings/can.c
    src/bindings/segments.c
    src/services/services.c
    src/services/announcer.c
    src/services/update.c
    src/services/directory.c
)
add_library(xlink::xlink ALIAS xlink)
if(XLINK_HAS_COMPACT_CAN)
    target_sources(xlink PRIVATE src/bindings/compact_can.c)
endif()
if(XLINK_HAS_SHARED_MEMORY)
    target_sources(xlink PRIVATE src/bindings/shared_memory.c)
endif()
if(XLINK_HAS_TOPOLOGY)
    target_sources(xlink PRIVATE src/core/topology.c)
endif()
if(XLINK_HAS_SECURITY)
    target_sources(xlink PRIVATE src/crypto/security.c)
endif()
if(XLINK_HAS_OPENSSL)
    find_package(OpenSSL 1.1.1 REQUIRED COMPONENTS Crypto)
    if(XLINK_HAS_SECURITY)
        target_sources(xlink PRIVATE src/crypto/openssl.c)
    endif()
    if(XLINK_HAS_OTA)
        target_sources(xlink PRIVATE src/services/image_openssl.c)
    endif()
    target_link_libraries(xlink PRIVATE OpenSSL::Crypto)
endif()
if(XLINK_HAS_POSIX)
    if(NOT UNIX)
        message(FATAL_ERROR "POSIX descriptors require a Unix platform")
    endif()
    target_sources(xlink PRIVATE src/bindings/posix.c)
endif()
if(XLINK_HAS_SOCKETCAN)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "SocketCAN requires Linux")
    endif()
    target_sources(xlink PRIVATE src/bindings/socketcan.c)
endif()

configure_file(cmake/config.h.in generated/xlink/config.h)
target_compile_features(xlink PUBLIC c_std_11)
set_target_properties(xlink PROPERTIES C_STANDARD_REQUIRED YES C_EXTENSIONS OFF)
target_include_directories(
    xlink
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

set(XLINK_CAPABILITIES wire reliable rpc)
foreach(
    cap
    TOPOLOGY
    ROUTING
    DISCOVERY
    SECURITY
    PUBSUB
    FRAGMENTATION
    COMPACT_CAN
    SHARED_MEMORY
    STREAM
    OTA
    OPENSSL
    POSIX
    SOCKETCAN
)
    if(XLINK_HAS_${cap})
        string(TOLOWER "${cap}" name)
        list(APPEND XLINK_CAPABILITIES "${name}")
    endif()
endforeach()
if(XLINK_BUILD_EXAMPLES OR XLINK_BUILD_TESTS)
    add_subdirectory(examples)
endif()
if(XLINK_BUILD_DAEMON)
    if(NOT XLINK_HAS_POSIX OR NOT XLINK_HAS_ROUTING)
        message(FATAL_ERROR "xlinkd requires POSIX and routing")
    else()
        add_executable(xlinkd apps/xlinkd.c)
        target_link_libraries(xlinkd PRIVATE xlink::xlink)
        install(TARGETS xlinkd RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    endif()
endif()
if(XLINK_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

install(
    TARGETS xlink
    EXPORT XLinkTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(DIRECTORY include/xlink DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(
    FILES "${CMAKE_CURRENT_BINARY_DIR}/generated/xlink/config.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/xlink"
)
set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/XLink")
configure_package_config_file(
    cmake/XLinkConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfig.cmake"
    INSTALL_DESTINATION "${package_dir}"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfigVersion.cmake"
    COMPATIBILITY SameMajorVersion
)
install(EXPORT XLinkTargets NAMESPACE xlink:: DESTINATION "${package_dir}")
install(
    FILES
        "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfigVersion.cmake"
    DESTINATION "${package_dir}"
)
