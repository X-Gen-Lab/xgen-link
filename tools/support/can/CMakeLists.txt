add_library(xlink_demo_raw_can INTERFACE)
target_include_directories(
    xlink_demo_raw_can
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}"
)

if(TARGET xlink::messaging_can)
    add_library(xlink_demo_can STATIC can_link.c)
    target_link_libraries(
        xlink_demo_can
        PUBLIC xlink::messaging_can xlink_demo_raw_can
    )
    if(TARGET xlink::socketcan_transport)
        target_compile_definitions(xlink_demo_can PUBLIC XLINK_DEMO_SOCKETCAN=1)
        target_link_libraries(xlink_demo_can PUBLIC xlink::socketcan_transport)
    endif()
endif()
