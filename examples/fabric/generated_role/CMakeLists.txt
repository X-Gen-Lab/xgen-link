cmake_minimum_required(VERSION 3.21)
project(XLinkGeneratedFabricRole LANGUAGES C)

set(XLINK_GENERATED_DIR "" CACHE PATH "Exact generated format-3 deployment")
if(NOT EXISTS "${XLINK_GENERATED_DIR}/xlink_fabric_plan.h")
    message(FATAL_ERROR "Set XLINK_GENERATED_DIR to a format-3 deployment")
endif()

find_package(
    XLink
    5
    CONFIG
    REQUIRED
    COMPONENTS system_runtime fabric fabric_evidence
)

add_executable(
    xlink_generated_fabric_role
    main.c
    "${XLINK_GENERATED_DIR}/xlink_config.c"
    "${XLINK_GENERATED_DIR}/xlink_schema.c"
)
target_include_directories(
    xlink_generated_fabric_role
    PRIVATE "${XLINK_GENERATED_DIR}"
)
target_compile_definitions(
    xlink_generated_fabric_role
    PRIVATE XLINK_CONFIG_ROLE=XLINK_CONFIG_ROLE_controller
)
target_link_libraries(
    xlink_generated_fabric_role
    PRIVATE xlink::system_runtime xlink::fabric xlink::fabric_evidence
)
