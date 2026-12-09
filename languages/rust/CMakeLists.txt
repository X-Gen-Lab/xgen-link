cmake_minimum_required(VERSION 3.21)
project(XLinkRustCodec LANGUAGES C)

# The installed prefix must match the Rust target even when CMake cross-compiles.
find_package(
    XLink
    4
    REQUIRED
    CONFIG
    COMPONENTS codec
    PATHS "${XLINK_SDK_DIR}"
    PATH_SUFFIXES lib64/cmake/XLink
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
get_target_property(xlink_type xlink::codec TYPE)
if(NOT xlink_type STREQUAL "STATIC_LIBRARY")
    message(FATAL_ERROR "The Rust binding requires the static XLink SDK")
endif()
math(EXPR c_pointer_bits "${CMAKE_SIZEOF_VOID_P} * 8")
string(TOLOWER "${CMAKE_C_BYTE_ORDER}" c_order)
if(
    NOT c_pointer_bits EQUAL XLINK_RUST_POINTER_BITS
    OR NOT c_order STREQUAL "${XLINK_RUST_ENDIAN}_endian"
)
    message(FATAL_ERROR "The Rust and C targets have different ABIs")
endif()

add_library(xlink_rust_codec STATIC compact_ffi.c)
target_compile_features(xlink_rust_codec PRIVATE c_std_11)
target_link_libraries(xlink_rust_codec PRIVATE xlink::codec)
file(
    GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/archives-$<CONFIG>.txt"
    CONTENT
        "$<TARGET_FILE:xlink_rust_codec>\n$<TARGET_FILE:xlink::codec>\n${XLink_CONFIG}\n$<JOIN:$<TARGET_PROPERTY:xlink::codec,INTERFACE_INCLUDE_DIRECTORIES>,\n>\n"
)
