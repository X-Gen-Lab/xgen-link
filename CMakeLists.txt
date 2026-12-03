cmake_minimum_required(VERSION 3.21)
project(XLink VERSION 1.0.0 LANGUAGES C)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(XLINK_BUILD_WIRE "Build the Wire v1 SDK and its platform adapters" ON)
option(XLINK_BUILD_TRANSPORT "Build the deterministic single-hop transport" ON)
option(XLINK_BUILD_TESTS "Build behavioral and integration tests" OFF)
option(XLINK_BUILD_EXAMPLES "Build executable deployments" OFF)

add_library(xlink_kernel STATIC src/kernel/kernel.c src/kernel/partition.c)
add_library(xlink::kernel ALIAS xlink_kernel)
target_compile_features(xlink_kernel PUBLIC c_std_11)
set_target_properties(
    xlink_kernel
    PROPERTIES EXPORT_NAME kernel C_STANDARD_REQUIRED YES C_EXTENSIONS OFF
)
target_include_directories(
    xlink_kernel
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/XLink")
install(
    TARGETS xlink_kernel
    EXPORT XLinkKernelTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(
    FILES include/xlink/kernel.h include/xlink/status.h
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/xlink"
)
install(
    EXPORT XLinkKernelTargets
    NAMESPACE xlink::
    DESTINATION "${package_dir}"
)

set(XLINK_CAPABILITIES kernel)
if(XLINK_BUILD_TRANSPORT)
    include(cmake/Transport.cmake)
endif()
if(XLINK_BUILD_WIRE)
    include(cmake/Wire.cmake)
elseif(XLINK_BUILD_TRANSPORT)
    set(XLINK_PROFILE transport)
else()
    set(XLINK_PROFILE kernel)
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
