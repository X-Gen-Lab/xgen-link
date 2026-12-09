cmake_minimum_required(VERSION 3.21)
project(XLinkGeneratedExample LANGUAGES C)

set(XLINK_GENERATED_DIR "" CACHE PATH "Directory published by xlink-config")
if(NOT EXISTS "${XLINK_GENERATED_DIR}/xlink_config.c")
    message(FATAL_ERROR "Set XLINK_GENERATED_DIR to the generated deployment")
endif()
file(READ "${XLINK_GENERATED_DIR}/manifest.json" manifest)
string(JSON source_format GET "${manifest}" source_format)
if(source_format EQUAL 2)
    if(NOT TARGET xlink::system_runtime)
        find_package(XLink 4 CONFIG REQUIRED COMPONENTS system_runtime)
    endif()
    add_executable(
        xlink_generated_demo
        system.c
        "${XLINK_GENERATED_DIR}/xlink_config.c"
        "${XLINK_GENERATED_DIR}/xlink_schema.c"
    )
    target_include_directories(
        xlink_generated_demo
        PRIVATE "${XLINK_GENERATED_DIR}"
    )
    target_link_libraries(xlink_generated_demo PRIVATE xlink::system_runtime)
    return()
endif()
if(NOT TARGET xlink::runtime)
    find_package(XLink 4 CONFIG REQUIRED COMPONENTS runtime)
endif()

add_library(
    xlink_generated_console
    OBJECT
    "${XLINK_GENERATED_DIR}/xlink_config.c"
)
target_link_libraries(xlink_generated_console PRIVATE xlink::runtime)
target_compile_definitions(
    xlink_generated_console
    PRIVATE
        XLINK_CONFIG_ROLE=XLINK_CONFIG_ROLE_console
        xlink_generated_config=console_config
        xlink_generated_flows=console_flows
        xlink_generated_flow_count=console_flow_count
)
add_executable(
    xlink_generated_demo
    main.c
    "${XLINK_GENERATED_DIR}/xlink_config.c"
    "${XLINK_GENERATED_DIR}/xlink_schema.c"
    $<TARGET_OBJECTS:xlink_generated_console>
)
target_include_directories(
    xlink_generated_demo
    PRIVATE "${XLINK_GENERATED_DIR}"
)
target_link_libraries(xlink_generated_demo PRIVATE xlink::runtime)
