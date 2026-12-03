cmake_minimum_required(VERSION 3.21)
project(XLinkMeasuredLeaf LANGUAGES C)

# Exercise the same source-consumer target a firmware application links.
add_subdirectory("../../.." xlink EXCLUDE_FROM_ALL)
add_executable(m2_leaf leaf.c)
set(images m2_leaf)
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "armv6-m")
    add_executable(m2_nodes "../../../examples/multi_node/main.c")
    target_compile_options(m2_nodes PRIVATE -ffreestanding)
    list(APPEND images m2_nodes)
endif()
foreach(image IN LISTS images)
    string(REPLACE "_" "-" filename "${image}")
    target_compile_features(${image} PRIVATE c_std_11)
    set_target_properties(
        ${image}
        PROPERTIES C_EXTENSIONS OFF OUTPUT_NAME "${filename}"
    )
    target_link_libraries(${image} PRIVATE xlink::kernel)
    if(CMAKE_CROSSCOMPILING)
        set_target_properties(${image} PROPERTIES SUFFIX ".elf")
        target_link_options(
            ${image}
            PRIVATE "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/${filename}.map"
        )
    endif()
    if(CMAKE_SYSTEM_PROCESSOR STREQUAL "armv6-m")
        target_sources(${image} PRIVATE "../firmware/cortex_m0.c")
        target_link_options(
            ${image}
            PRIVATE "-T${CMAKE_CURRENT_SOURCE_DIR}/../firmware/cortex-m0.ld"
        )
    endif()
endforeach()
