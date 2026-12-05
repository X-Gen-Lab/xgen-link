add_library(xlink_ref_controller_role STATIC controller.c feedback_bus.c)
target_link_libraries(
    xlink_ref_controller_role
    PUBLIC xlink::endpoint_can xlink::time xlink::transport
)
target_include_directories(
    xlink_ref_controller_role
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
)

if(NOT CMAKE_CROSSCOMPILING)
    add_executable(xlink_ref_controller main.c)
    target_link_libraries(
        xlink_ref_controller
        PRIVATE xlink_ref_controller_role xlink_ref_files
    )
endif()
