cmake_minimum_required(VERSION 3.21)
project(XLinkGeneratedExample LANGUAGES C)

set(XLINK_GENERATED_DIR "" CACHE PATH "Directory published by xlink-config")
if(NOT EXISTS "${XLINK_GENERATED_DIR}/xlink_config.c")
    message(FATAL_ERROR "Set XLINK_GENERATED_DIR to the generated deployment")
endif()
file(READ "${XLINK_GENERATED_DIR}/manifest.json" manifest)
string(JSON source_format GET "${manifest}" source_format)
set(XLINK_GENERATED_SCENARIO
    ""
    CACHE STRING
    "Select an alternate format-3 assembly"
)
if(XLINK_GENERATED_SCENARIO)
    if(
        NOT source_format EQUAL 3
        OR NOT XLINK_GENERATED_SCENARIO MATCHES "^[A-Za-z][A-Za-z0-9_]*$"
    )
        message(FATAL_ERROR "Select a named format-3 scenario")
    endif()
    set(XLINK_GENERATED_DIR
        "${XLINK_GENERATED_DIR}/roles/${XLINK_GENERATED_SCENARIO}"
    )
endif()
set(XLINK_GENERATED_MICRO_ROLE
    ""
    CACHE STRING
    "Select the generated Micro leaf role"
)
if(XLINK_GENERATED_MICRO_ROLE)
    if(
        source_format LESS 2
        OR NOT XLINK_GENERATED_MICRO_ROLE MATCHES "^[A-Za-z][A-Za-z0-9_]*$"
    )
        message(
            FATAL_ERROR
            "The Micro role requires a valid format-2 or format-3 role name"
        )
    endif()
    if(NOT TARGET xlink::can_publisher)
        find_package(XLink 5 CONFIG REQUIRED COMPONENTS can_publisher)
    endif()
    add_executable(
        xlink_generated_demo
        micro.c
        "${XLINK_GENERATED_DIR}/xlink_config.c"
    )
    target_include_directories(
        xlink_generated_demo
        PRIVATE "${XLINK_GENERATED_DIR}"
    )
    target_compile_definitions(
        xlink_generated_demo
        PRIVATE
            XLINK_CONFIG_ROLE=XLINK_CONFIG_ROLE_${XLINK_GENERATED_MICRO_ROLE}
    )
    target_link_libraries(xlink_generated_demo PRIVATE xlink::can_publisher)
    return()
endif()
if(source_format GREATER_EQUAL 2)
    if(NOT TARGET xlink::system_runtime)
        find_package(XLink 5 CONFIG REQUIRED COMPONENTS system_runtime)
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
    set(XLINK_GENERATED_SYSTEM_ROLE "" CACHE STRING "System role")
    if(XLINK_GENERATED_SYSTEM_ROLE)
        if(NOT XLINK_GENERATED_SYSTEM_ROLE MATCHES "^[A-Za-z][A-Za-z0-9_]*$")
            message(FATAL_ERROR "Select a valid generated System role name")
        endif()
        target_compile_definitions(
            xlink_generated_demo
            PRIVATE
                XLINK_CONFIG_ROLE=XLINK_CONFIG_ROLE_${XLINK_GENERATED_SYSTEM_ROLE}
        )
    endif()
    target_compile_definitions(
        xlink_generated_demo
        PRIVATE XLINK_DEPLOYMENT_FORMAT=${source_format}
    )
    target_link_libraries(xlink_generated_demo PRIVATE xlink::system_runtime)
    return()
endif()
if(NOT TARGET xlink::runtime)
    find_package(XLink 5 CONFIG REQUIRED COMPONENTS runtime)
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
