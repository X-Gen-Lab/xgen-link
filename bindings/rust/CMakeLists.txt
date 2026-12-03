cmake_minimum_required(VERSION 3.21)
project(XLinkRustWire LANGUAGES C)

# The installed prefix must match the Rust target even when CMake cross-compiles.
find_package(
    XLink
    1
    REQUIRED
    CONFIG
    COMPONENTS wire
    PATHS "${XLINK_SDK_DIR}"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
get_target_property(xlink_type xlink::xlink TYPE)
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

add_library(xlink_rust_wire STATIC wire_ffi.c)
target_compile_features(xlink_rust_wire PRIVATE c_std_11)
target_link_libraries(xlink_rust_wire PRIVATE xlink::xlink)
file(
    GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/archives-$<CONFIG>.txt"
    CONTENT "$<TARGET_FILE:xlink_rust_wire>\n$<TARGET_FILE:xlink::xlink>\n"
)
