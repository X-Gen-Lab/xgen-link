set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
add_library(xlink_ref_files STATIC files.c)
target_compile_features(xlink_ref_files PUBLIC c_std_11)
set_target_properties(xlink_ref_files PROPERTIES C_EXTENSIONS OFF)

if(TARGET xlink::endpoint)
    add_subdirectory(leaf)
    if(TARGET xlink::time)
        add_subdirectory(controller)
    endif()
endif()
if(TARGET xlink::messaging)
    add_subdirectory(config)
endif()
if(TARGET xlink::network_can AND TARGET xlink::socketcan_transport)
    add_subdirectory(relay)
endif()

if(TARGET xlink::codec)
    add_executable(xlink_ref_monitor monitor.c)
    target_link_libraries(
        xlink_ref_monitor
        PRIVATE xlink_ref_files xlink::codec xlink::kernel
    )
endif()
