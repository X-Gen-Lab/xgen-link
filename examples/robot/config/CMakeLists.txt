add_library(xlink_ref_config_server STATIC server.c)
target_link_libraries(xlink_ref_config_server PUBLIC xlink::messaging)
target_include_directories(
    xlink_ref_config_server
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
)

if(NOT CMAKE_CROSSCOMPILING)
    add_library(xlink_ref_config_client STATIC client.c)
    target_link_libraries(
        xlink_ref_config_client
        PUBLIC xlink::messaging
        PRIVATE xlink_ref_files
    )
    target_include_directories(
        xlink_ref_config_client
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_executable(xlink_ref_config main.c)
    target_link_libraries(
        xlink_ref_config
        PRIVATE xlink_ref_config_client xlink_ref_config_server xlink_ref_files
    )
endif()
