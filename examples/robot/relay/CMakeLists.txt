add_library(xlink_ref_udp_role STATIC udp.c)
target_link_libraries(
    xlink_ref_udp_role
    PUBLIC xlink::transport xlink::can
    PRIVATE xlink::record_io_linux
)
target_include_directories(
    xlink_ref_udp_role
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
)

add_executable(xlink_ref_relay main.c can.c)
target_link_libraries(
    xlink_ref_relay
    PRIVATE
        xlink_ref_files
        xlink_ref_udp_role
        xlink::network
        xlink::socketcan_transport
)
