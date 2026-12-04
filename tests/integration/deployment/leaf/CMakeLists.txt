cmake_minimum_required(VERSION 3.21)
project(XLinkReferenceLeaf LANGUAGES C)

add_subdirectory("../../../.." xlink EXCLUDE_FROM_ALL)
if(NOT CMAKE_CROSSCOMPILING)
    add_library(xlink_ref_files STATIC "../../../../examples/robot/files.c")
endif()
add_subdirectory("../../../../examples/robot/leaf" leaf)
if(NOT CMAKE_CROSSCOMPILING)
    add_executable(
        leaf_contract
        contract.c
        "../../../../examples/robot/leaf/leaf.c"
    )
    target_include_directories(
        leaf_contract
        PRIVATE "../../../../examples/robot/leaf" "../../../../examples/robot"
    )
    target_link_libraries(leaf_contract PRIVATE xlink::endpoint)
endif()
