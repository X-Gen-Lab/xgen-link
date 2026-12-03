# The example's application owns all OS resources and has two static local nodes.
set(XLINK_PROFILE standard CACHE STRING "XLink client capability preset")
set(XLINK_HAS_POSIX OFF CACHE BOOL "Use the kernel port supplied by this app")
set(XLINK_HAS_SOCKETCAN
    OFF
    CACHE BOOL
    "Use the kernel port supplied by this app"
)
set(XLINK_HAS_OPENSSL OFF CACHE BOOL "No host crypto in this deployment")
set(XLINK_BUILD_DAEMON OFF CACHE BOOL "Library-only deployment")
get_filename_component(xlink_source "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
add_subdirectory(
    "${xlink_source}"
    "${CMAKE_CURRENT_BINARY_DIR}/xlink"
    EXCLUDE_FROM_ALL
)
