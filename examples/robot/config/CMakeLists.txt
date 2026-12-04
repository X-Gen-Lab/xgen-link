add_executable(xlink_ref_config main.c client.c server.c)
target_link_libraries(xlink_ref_config PRIVATE xlink::messaging xlink_ref_files)
