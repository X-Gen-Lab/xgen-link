cmake_minimum_required(VERSION 3.21)
project(XLinkDeployedFabric LANGUAGES C)

set(XLINK_GENERATED_DIR "" CACHE PATH "Exact format-3 scenario role directory")
if(
    NOT CMAKE_SYSTEM_NAME STREQUAL "Linux"
    OR NOT EXISTS "${XLINK_GENERATED_DIR}/xlink_fabric_plan.h"
)
    message(
        FATAL_ERROR
        "The reference deployed worker needs Linux and a generated Fabric scenario"
    )
endif()
find_package(XLink 5 CONFIG REQUIRED COMPONENTS system_runtime)
add_library(deployed_console OBJECT "${XLINK_GENERATED_DIR}/xlink_config.c")
target_include_directories(deployed_console PRIVATE "${XLINK_GENERATED_DIR}")
target_link_libraries(deployed_console PRIVATE xlink::system_runtime)
target_compile_definitions(
    deployed_console
    PRIVATE
        XLINK_CONFIG_ROLE=XLINK_CONFIG_ROLE_console
        xlink_generated_config=console_config
        xlink_generated_flows=console_flows
        xlink_generated_flow_count=console_flow_count
        xlink_generated_system=console_system
        xlink_generated_workspace=console_workspace
        xlink_generated_application=console_application
        xlink_generated_poll_budget=console_poll_budget
        xlink_generated_record_partitions=console_record_partitions
)
add_executable(
    xlink_deployed_worker
    "../../generated/main.c"
    "${XLINK_GENERATED_DIR}/xlink_config.c"
    "${XLINK_GENERATED_DIR}/xlink_schema.c"
    $<TARGET_OBJECTS:deployed_console>
)
target_include_directories(
    xlink_deployed_worker
    PRIVATE "${XLINK_GENERATED_DIR}"
)
target_compile_definitions(
    xlink_deployed_worker
    PRIVATE
        _POSIX_C_SOURCE=200809L
        XLINK_DEPLOYED_WORKER=1
        XLINK_CONFIG_ROLE=XLINK_CONFIG_ROLE_controller
)
target_link_libraries(xlink_deployed_worker PRIVATE xlink::system_runtime)
set_target_properties(
    deployed_console
    xlink_deployed_worker
    PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS OFF
)
