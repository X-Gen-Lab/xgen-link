cmake_minimum_required(VERSION 3.21)
project(XLink VERSION 5.0.0 LANGUAGES C)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

include(cmake/XLinkComponents.cmake)
include(cmake/XLinkTargets.cmake)

option(XLINK_BUILD_TESTS "Build behavioral and integration tests" OFF)
option(XLINK_BUILD_EXAMPLES "Build executable deployments" OFF)
if(XLINK_BUILD_EXAMPLES OR XLINK_BUILD_TESTS)
    add_subdirectory(tools/support/can)
    add_subdirectory(examples)
endif()
if(XLINK_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

configure_package_config_file(
    cmake/XLinkConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfig.cmake"
    INSTALL_DESTINATION "${xlink_package_dir}"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfigVersion.cmake"
    COMPATIBILITY SameMajorVersion
)
install(
    FILES
        "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/XLinkConfigVersion.cmake"
    DESTINATION "${xlink_package_dir}"
)
