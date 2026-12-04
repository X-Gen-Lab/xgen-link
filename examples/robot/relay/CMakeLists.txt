add_executable(xlink_ref_relay main.c udp.c can.c)
target_link_libraries(
    xlink_ref_relay
    PRIVATE xlink_ref_files xlink::network xlink::socketcan_transport
)
