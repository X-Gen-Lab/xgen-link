cmake_minimum_required(VERSION 3.21)
project(XLinkConfigProbe LANGUAGES C)

find_package(
    XLink
    5
    CONFIG
    REQUIRED
    COMPONENTS codec can_frame transport uart udp
    OPTIONAL_COMPONENTS spi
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
if(TARGET xlink::spi)
    target_compile_definitions(xlink_config_probe PRIVATE XLINK_PROBE_SPI=1)
    target_link_libraries(xlink_config_probe PRIVATE xlink::spi)
endif()
