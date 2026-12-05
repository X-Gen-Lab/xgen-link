add_library(xlink_ref_leaf_role STATIC leaf.c)
target_link_libraries(xlink_ref_leaf_role PUBLIC xlink::can_publisher)
target_include_directories(
    xlink_ref_leaf_role
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
)

add_executable(xlink_ref_leaf main.c)
target_link_libraries(xlink_ref_leaf PRIVATE xlink_ref_leaf_role)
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
