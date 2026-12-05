cmake_minimum_required(VERSION 3.21)
project(XLinkReferenceLeaf LANGUAGES C)

set(XLINK_PROFILE micro)
add_subdirectory("../../../.." xlink EXCLUDE_FROM_ALL)
if(NOT CMAKE_CROSSCOMPILING)
    add_library(xlink_ref_files STATIC "../../files.c")
endif()
add_subdirectory("../../leaf" leaf)
