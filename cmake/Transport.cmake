add_library(
    xlink_transport
    STATIC
    src/transport/budget.c
    src/transport/endpoint.c
    src/transport/leaf.c
    src/transport/frame.c
    src/transport/rx.c
    src/transport/tx.c
)
add_library(xlink::transport ALIAS xlink_transport)
target_link_libraries(xlink_transport PUBLIC xlink::kernel)
set_target_properties(
    xlink_transport
    PROPERTIES
        EXPORT_NAME transport
        C_STANDARD 11
        C_STANDARD_REQUIRED YES
        C_EXTENSIONS OFF
)
list(APPEND XLINK_CAPABILITIES transport)

set(transport_targets xlink_transport)
set(transport_headers
    include/xlink/transport_budget.h
    include/xlink/transport_endpoint.h
    include/xlink/transport_leaf.h
    include/xlink/transport_frame.h
    include/xlink/transport_rx.h
    include/xlink/transport_tx.h
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(xlink_socketcan_transport STATIC src/transport/socketcan.c)
    add_library(xlink::socketcan_transport ALIAS xlink_socketcan_transport)
    target_link_libraries(xlink_socketcan_transport PUBLIC xlink::transport)
    set_target_properties(
        xlink_socketcan_transport
        PROPERTIES
            EXPORT_NAME socketcan_transport
            C_STANDARD 11
            C_STANDARD_REQUIRED YES
            C_EXTENSIONS OFF
    )
    list(APPEND XLINK_CAPABILITIES socketcan_transport)
    list(APPEND transport_targets xlink_socketcan_transport)
    list(APPEND transport_headers include/xlink/transport_socketcan.h)
endif()
install(
    TARGETS ${transport_targets}
    EXPORT XLinkTransportTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(
    FILES ${transport_headers}
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/xlink"
)
install(
    EXPORT XLinkTransportTargets
    NAMESPACE xlink::
    DESTINATION "${package_dir}"
)
