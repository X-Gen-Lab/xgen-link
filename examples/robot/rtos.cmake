option(
    XLINK_DEMO_ROBOT
    "Deliver a Compact sample to the reference controller on the OS owner"
    OFF
)
set(XLINK_BUILD_TRANSPORT ${XLINK_DEMO_ROBOT})
set(XLINK_BUILD_CODEC ${XLINK_DEMO_ROBOT})
set(XLINK_BUILD_TIME ${XLINK_DEMO_ROBOT})
set(XLINK_BUILD_MESSAGING OFF)
set(XLINK_BUILD_NETWORK OFF)
set(XLINK_BUILD_SECURITY OFF)
set(XLINK_BUILD_MANAGEMENT OFF)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../.." xlink EXCLUDE_FROM_ALL)

function(xlink_rtos_owner target)
    target_sources(
        ${target}
        PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/rtos.c"
    )
    target_link_libraries(${target} PRIVATE xlink::kernel)
    if(XLINK_DEMO_ROBOT)
        target_sources(
            ${target}
            PRIVATE
                "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/controller/controller.c"
                "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/controller/feedback_bus.c"
        )
        target_compile_definitions(${target} PRIVATE XLINK_DEMO_ROBOT=1)
        target_link_libraries(
            ${target}
            PRIVATE xlink::endpoint_can xlink::time xlink::transport
        )
    endif()
endfunction()
