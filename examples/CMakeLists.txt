if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(xlink_kernel_local multi_node/main.c)
target_link_libraries(xlink_kernel_local PRIVATE xlink::kernel)

if(TARGET xlink::transport)
    add_executable(xlink_transport_schedule realtime_control/main.c)
    target_link_libraries(xlink_transport_schedule PRIVATE xlink::transport)
endif()

if(TARGET xlink::messaging)
    add_executable(xlink_messaging_demo reliable_rpc/main.c)
    target_link_libraries(xlink_messaging_demo PRIVATE xlink::messaging)
endif()
if(TARGET xlink::messaging_can AND XLINK_BUILD_TESTS)
    add_executable(
        xlink_messaging_can_demo
        reliable_rpc/main.c
        reliable_rpc/can_link.c
    )
    target_compile_definitions(
        xlink_messaging_can_demo
        PRIVATE XLINK_DEMO_CAN=1
    )
    target_link_libraries(xlink_messaging_can_demo PRIVATE xlink::messaging_can)
    if(TARGET xlink::socketcan_transport)
        target_compile_definitions(
            xlink_messaging_can_demo
            PRIVATE XLINK_DEMO_SOCKETCAN=1
        )
        target_include_directories(
            xlink_messaging_can_demo
            PRIVATE "${PROJECT_SOURCE_DIR}/tests/integration"
        )
        target_link_libraries(
            xlink_messaging_can_demo
            PRIVATE xlink::socketcan_transport
        )
    endif()
endif()

if(TARGET xlink::network_can AND TARGET xlink::messaging_can)
    add_executable(xlink_routed_rpc routing/main.c reliable_rpc/can_link.c)
    target_link_libraries(
        xlink_routed_rpc
        PRIVATE xlink::network_can xlink::messaging_can
    )
    if(TARGET xlink::socketcan_transport AND XLINK_BUILD_TESTS)
        target_compile_definitions(
            xlink_routed_rpc
            PRIVATE XLINK_DEMO_SOCKETCAN=1
        )
        target_include_directories(
            xlink_routed_rpc
            PRIVATE "${PROJECT_SOURCE_DIR}/tests/integration"
        )
        target_link_libraries(
            xlink_routed_rpc
            PRIVATE xlink::socketcan_transport
        )
    endif()
endif()
if(TARGET xlink::gateway)
    add_executable(xlink_gateway_rpc gateway/main.c)
    target_link_libraries(xlink_gateway_rpc PRIVATE xlink::gateway)
endif()

if(
    TARGET xlink::assurance
    AND TARGET xlink::network
    AND TARGET xlink::security_linux
)
    add_executable(xlink_trusted_sample trusted_sample/main.c)
    target_link_libraries(
        xlink_trusted_sample
        PRIVATE xlink::assurance xlink::network xlink::security_linux
    )
endif()

if(TARGET xlink::codec)
    add_subdirectory(robot)
endif()
