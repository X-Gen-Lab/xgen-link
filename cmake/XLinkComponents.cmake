set(XLINK_PROFILE custom CACHE STRING "XLink component selection")
set(xlink_profiles
    custom
    micro
    local
    embedded
    router
    full
)
set_property(CACHE XLINK_PROFILE PROPERTY STRINGS ${xlink_profiles})
if(NOT XLINK_PROFILE IN_LIST xlink_profiles)
    message(
        FATAL_ERROR
        "XLINK_PROFILE '${XLINK_PROFILE}' must be one of ${xlink_profiles}"
    )
endif()

# Keep automatic choices separate from explicit cache entries. Changing a
# profile in the same build tree then recalculates its defaults.
function(xlink_feature option description fallback)
    set(${option} AUTO CACHE STRING "${description} (AUTO, ON, OFF)")
    set_property(CACHE "${option}" PROPERTY STRINGS AUTO ON OFF)
    string(TOUPPER "${${option}}" choice)
    if(choice STREQUAL "AUTO")
        if(XLINK_PROFILE STREQUAL "custom" OR NOT ARGN)
            set(enabled "${fallback}")
        elseif(XLINK_PROFILE IN_LIST ARGN)
            set(enabled ON)
        else()
            set(enabled OFF)
        endif()
    elseif(choice MATCHES "^(ON|TRUE|YES|Y|1)$")
        set(enabled ON)
    elseif(choice MATCHES "^(OFF|FALSE|NO|N|0)$")
        set(enabled OFF)
    else()
        message(FATAL_ERROR "${option} must be AUTO, ON or OFF")
    endif()
    set(${option} "${enabled}" PARENT_SCOPE)
endfunction()

set(xlink_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/XLink")
set(XLINK_CAPABILITIES)
set(XLINK_PACKAGE_REQUIREMENTS)
install(
    FILES include/xlink/base/status.h include/xlink/base/requirements.h
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/xlink/base"
)

# Each declaration adds one archive and the installed metadata for the same
# target. Dependencies precede their consumers, so a cycle is rejected here.
function(xlink_component name)
    cmake_parse_arguments(
        PARSE_ARGV 1
        spec
        ""
        "WHEN;PACKAGE;VERSION"
        "SOURCES;HEADERS;DEPENDS;PACKAGE_COMPONENTS;EXTERNAL_TARGETS;DEFINITIONS"
    )
    if(
        spec_UNPARSED_ARGUMENTS
        OR spec_KEYWORDS_MISSING_VALUES
        OR NOT spec_SOURCES
    )
        message(FATAL_ERROR "Invalid component declaration for '${name}'")
    endif()
    if(spec_WHEN)
        if(NOT ${spec_WHEN})
            return()
        endif()
    endif()
    set(target "xlink_${name}")
    add_library(${target} STATIC ${spec_SOURCES})
    add_library(xlink::${name} ALIAS ${target})
    target_compile_features(${target} PUBLIC c_std_11)
    set_target_properties(
        ${target}
        PROPERTIES
            EXPORT_NAME "${name}"
            C_STANDARD 11
            C_STANDARD_REQUIRED YES
            C_EXTENSIONS OFF
    )
    target_include_directories(
        ${target}
        PUBLIC
            "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
            "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    )
    foreach(dependency IN LISTS spec_DEPENDS)
        if(NOT dependency IN_LIST XLINK_CAPABILITIES)
            message(
                FATAL_ERROR
                "XLink '${name}' requires '${dependency}' enabled before it. "
                "Check feature selection and component cycles."
            )
        endif()
        target_link_libraries(${target} PUBLIC xlink::${dependency})
    endforeach()
    if(spec_PACKAGE)
        find_package(
            ${spec_PACKAGE}
            ${spec_VERSION}
            REQUIRED
            COMPONENTS ${spec_PACKAGE_COMPONENTS}
        )
        target_link_libraries(${target} PRIVATE ${spec_EXTERNAL_TARGETS})
    endif()
    if(spec_DEFINITIONS)
        target_compile_definitions(${target} PRIVATE ${spec_DEFINITIONS})
    endif()
    foreach(header IN LISTS spec_HEADERS)
        get_filename_component(directory "${header}" DIRECTORY)
        install(
            FILES "include/xlink/${header}"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/xlink/${directory}"
        )
    endforeach()
    install(
        TARGETS ${target}
        EXPORT ${target}Targets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    )
    install(
        EXPORT ${target}Targets
        FILE "XLink-${name}.cmake"
        NAMESPACE xlink::
        DESTINATION "${xlink_package_dir}"
    )

    list(APPEND XLINK_CAPABILITIES "${name}")
    string(
        APPEND XLINK_PACKAGE_REQUIREMENTS
        "set(_xlink_deps_${name} \"${spec_DEPENDS}\")\n"
    )
    if(spec_PACKAGE)
        string(
            APPEND XLINK_PACKAGE_REQUIREMENTS
            "set(_xlink_package_${name} \"${spec_PACKAGE}\")\n"
            "set(_xlink_version_${name} \"${spec_VERSION}\")\n"
            "set(_xlink_parts_${name} \"${spec_PACKAGE_COMPONENTS}\")\n"
            "set(_xlink_external_${name} \"${spec_EXTERNAL_TARGETS}\")\n"
        )
    endif()
    set(XLINK_CAPABILITIES "${XLINK_CAPABILITIES}" PARENT_SCOPE)
    set(XLINK_PACKAGE_REQUIREMENTS "${XLINK_PACKAGE_REQUIREMENTS}" PARENT_SCOPE)
endfunction()
