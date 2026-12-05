if(TARGET xlink::kernel)
    add_executable(xlink_kernel_local main.c)
    target_link_libraries(xlink_kernel_local PRIVATE xlink::kernel)
endif()
