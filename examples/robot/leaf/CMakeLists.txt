add_executable(xlink_ref_leaf main.c leaf.c)
target_link_libraries(xlink_ref_leaf PRIVATE xlink::endpoint)
if(CMAKE_CROSSCOMPILING)
    target_compile_options(xlink_ref_leaf PRIVATE -ffreestanding)
    set_target_properties(
        xlink_ref_leaf
        PROPERTIES OUTPUT_NAME leaf SUFFIX ".elf"
    )
    target_link_options(
        xlink_ref_leaf
        PRIVATE "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/leaf.map"
    )
else()
    target_link_libraries(xlink_ref_leaf PRIVATE xlink_ref_files)
endif()
