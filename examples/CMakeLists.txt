if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_subdirectory(local)
if(TARGET xlink::can AND TARGET xlink::transport)
    add_executable(xlink_transport_schedule can/main.c)
    target_link_libraries(
        xlink_transport_schedule
        PRIVATE xlink::can xlink::transport
    )
endif()
if(TARGET xlink::messaging)
    add_executable(xlink_messaging_demo rpc/main.c)
    target_link_libraries(xlink_messaging_demo PRIVATE xlink::messaging)
endif()
if(TARGET xlink_demo_can)
    add_executable(xlink_messaging_can_demo rpc/main.c)
    target_compile_definitions(
        xlink_messaging_can_demo
        PRIVATE XLINK_DEMO_CAN=1
    )
    target_link_libraries(xlink_messaging_can_demo PRIVATE xlink_demo_can)

    if(TARGET xlink::network_can)
        add_executable(xlink_routed_rpc routing/main.c)
        target_link_libraries(
            xlink_routed_rpc
            PRIVATE xlink::network_can xlink_demo_can
        )
    endif()
endif()
if(TARGET xlink::gateway)
    add_executable(xlink_gateway_rpc routing/gateway/main.c)
    target_link_libraries(xlink_gateway_rpc PRIVATE xlink::gateway)
endif()
if(
    TARGET xlink::assurance
    AND TARGET xlink::network
    AND TARGET xlink::security_linux
)
    add_executable(xlink_trusted_sample security/main.c)
    target_link_libraries(
        xlink_trusted_sample
        PRIVATE xlink::assurance xlink::network xlink::security_linux
    )
endif()
if(TARGET xlink::codec)
    add_subdirectory(robot)
endif()
if(TARGET xlink::runtime)
    add_subdirectory(runtime)
endif()
if(
    TARGET xlink::fabric_configuration_linux
    AND TARGET xlink::security_linux
    AND TARGET xlink::record_io_linux
)
    add_executable(xlink_fabric_control fabric/control.c)
    target_link_libraries(
        xlink_fabric_control
        PRIVATE
            xlink::fabric_configuration_linux
            xlink::security_linux
            xlink::record_io_linux
    )
endif()
if(
    TARGET xlink::system_runtime
    AND TARGET xlink_demo_can
    AND TARGET xlink::uart
    AND TARGET xlink::udp
)
    add_executable(xlink_system_demo system/main.c system/paths.c)
    target_link_libraries(
        xlink_system_demo
        PRIVATE xlink::system_runtime xlink_demo_can xlink::uart xlink::udp
    )
endif()
