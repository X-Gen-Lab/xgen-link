if(TARGET xlink::endpoint AND TARGET xlink::time)
    add_executable(xlink_ref_controller main.c controller.c feedback_bus.c)
    target_link_libraries(
        xlink_ref_controller
        PRIVATE xlink::endpoint xlink::time xlink_ref_files
    )
endif()
