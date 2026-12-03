if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(xlink_kernel_local multi_node/main.c)
target_link_libraries(xlink_kernel_local PRIVATE xlink::kernel)

if(TARGET xlink::transport)
    add_executable(xlink_transport_schedule realtime_control/main.c)
    target_link_libraries(xlink_transport_schedule PRIVATE xlink::transport)
endif()
