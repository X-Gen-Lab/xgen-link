cmake_minimum_required(VERSION 3.21)
project(XLinkConfigProbe LANGUAGES C)

find_package(
    XLink
    3
    CONFIG
    REQUIRED
    COMPONENTS codec can_frame transport uart udp
)
add_executable(xlink_config_probe probe.c)
target_link_libraries(
    xlink_config_probe
    PRIVATE
        xlink::codec
        xlink::can_frame
        xlink::transport
        xlink::uart
        xlink::udp
)
