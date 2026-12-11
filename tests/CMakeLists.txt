find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)

function(xlink_contract name library)
    add_executable("test_${name}" "contract/test_${name}.c")
    target_link_libraries("test_${name}" PRIVATE "xlink::${library}")
    add_test(NAME "contract.${name}" COMMAND "test_${name}")
endfunction()

if(TARGET xlink::kernel)
    xlink_contract(kernel kernel)
endif()
if(TARGET xlink::codec)
    xlink_contract(codec codec)
    xlink_contract(protected_codec codec)
endif()
foreach(
    component
    IN
    ITEMS runtime uart udp system diagnostics spi rs485
)
    if(TARGET xlink::${component})
        xlink_contract(${component} ${component})
    endif()
endforeach()
if(TARGET xlink::system_runtime)
    xlink_contract(runtime_records system_runtime)
endif()
if(TARGET xlink::fabric)
    foreach(component IN ITEMS ipc lifecycle configuration)
        xlink_contract(fabric_${component} fabric)
    endforeach()
    add_executable(xlink_fabric_pool_model model/fabric_pool.c)
    target_link_libraries(xlink_fabric_pool_model PRIVATE xlink::fabric)
    add_test(
        NAME model.fabric-pool
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/model/fabric_pool.py"
            "$<TARGET_FILE:xlink_fabric_pool_model>"
    )
    add_test(
        NAME model.fabric-configuration
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/model/fabric_configuration.py"
    )
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(Threads REQUIRED)
        add_executable(
            xlink_fabric_ipc_threads
            integration/fabric_ipc_threads.c
        )
        target_link_libraries(
            xlink_fabric_ipc_threads
            PRIVATE xlink::fabric Threads::Threads
        )
        add_test(
            NAME integration.fabric-ipc-threads
            COMMAND xlink_fabric_ipc_threads
        )
        set_tests_properties(
            integration.fabric-ipc-threads
            PROPERTIES TIMEOUT 20
        )
    endif()
endif()
if(TARGET xlink::fabric_configuration_linux)
    xlink_contract(fabric_configuration_linux fabric_configuration_linux)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(
            test_fabric_configuration_linux
            PRIVATE XLINK_TEST_WRAP_FSYNC=1
        )
        target_link_options(
            test_fabric_configuration_linux
            PRIVATE "LINKER:--wrap=fsync"
        )
    endif()
endif()
if(TARGET xlink_fabric_control)
    add_test(
        NAME integration.fabric-control
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_fabric_control.py"
            "$<TARGET_FILE:xlink_fabric_control>"
    )
endif()
if(TARGET xlink::fabric)
    add_test(
        NAME integration.fabric-compiler
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/generator/fabric.py"
    )
    add_test(
        NAME qualification.fabric-hil
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/qualification/test_fabric_hil.py"
    )
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(
            NAME qualification.physical-review
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/qualification/test_physical_review.py"
        )
        add_test(
            NAME qualification.resource-ledger
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/qualification/test_resource_ledger.py"
        )
    endif()
endif()
if(TARGET xlink::fabric_evidence)
    xlink_contract(fabric_evidence fabric_evidence)
    add_test(
        NAME integration.fabric-evidence
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_fabric_evidence.py"
            "$<TARGET_FILE:test_fabric_evidence>"
    )
endif()
if(TARGET xlink::management AND TARGET xlink::network)
    xlink_contract(reconfigure management)
    target_link_libraries(test_reconfigure PRIVATE xlink::network)
endif()
if(TARGET xlink::stm32_can AND TARGET xlink::stm32_uart)
    xlink_contract(stm32_port stm32_can)
    target_link_libraries(test_stm32_port PRIVATE xlink::stm32_uart)
endif()
foreach(component IN ITEMS executor ipc)
    if(TARGET xlink::${component}_linux)
        add_executable(
            xlink_linux_${component}_contract
            integration/linux_${component}.c
        )
        target_link_libraries(
            xlink_linux_${component}_contract
            PRIVATE xlink::${component}_linux
        )
        add_test(
            NAME integration.linux-${component}
            COMMAND xlink_linux_${component}_contract
        )
    endif()
endforeach()
if(TARGET xlink_linux_executor_contract AND TARGET xlink::system)
    target_link_libraries(xlink_linux_executor_contract PRIVATE xlink::system)
    target_compile_definitions(
        xlink_linux_executor_contract
        PRIVATE XLINK_TEST_SYSTEM_OWNER=1
    )
endif()
if(TARGET xlink_system_demo)
    add_test(NAME integration.system-paths COMMAND xlink_system_demo)
endif()
if(
    TARGET xlink::system_runtime
    AND TARGET xlink::uart
    AND TARGET xlink::udp
    AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
)
    add_executable(xlink_fault_campaign fault/campaign.c)
    target_link_libraries(
        xlink_fault_campaign
        PRIVATE xlink::system_runtime xlink::uart xlink::udp
    )
    add_test(
        NAME qualification.fault-campaign
        COMMAND
            "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/fault/test.py"
            --campaign "$<TARGET_FILE:xlink_fault_campaign>"
    )
    if(TARGET xlink::fabric)
        add_executable(xlink_fabric_campaign fault/campaign.c)
        target_compile_definitions(
            xlink_fabric_campaign
            PRIVATE XLINK_TEST_FABRIC=1
        )
        target_link_libraries(
            xlink_fabric_campaign
            PRIVATE xlink::system_runtime xlink::uart xlink::udp xlink::fabric
        )
        add_test(
            NAME qualification.fabric-fault-campaign
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/fault/test.py" --campaign
                "$<TARGET_FILE:xlink_fabric_campaign>" --workload fabric
        )
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_test(
                NAME qualification.deployed-workload
                COMMAND
                    "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/qualification/test_deployed_workload.py"
                    "${CMAKE_BINARY_DIR}" "$<CONFIG>"
                    "$<TARGET_FILE:xlink_fabric_campaign>"
                    "--cc=${CMAKE_C_COMPILER}" "--c-flags=${CMAKE_C_FLAGS}"
                    "--link-flags=${CMAKE_EXE_LINKER_FLAGS}"
            )
        endif()
    endif()
endif()
if(TARGET test_diagnostics)
    add_test(
        NAME integration.trace-export
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_trace_export.py"
            "$<TARGET_FILE:test_diagnostics>"
    )
endif()
if(TARGET xlink::record_io_linux AND TARGET xlink::uart AND TARGET xlink::udp)
    add_executable(xlink_record_io_contract integration/record_io.c)
    target_link_libraries(
        xlink_record_io_contract
        PRIVATE xlink::uart xlink::udp xlink::record_io_linux
    )
    add_test(NAME integration.record-io COMMAND xlink_record_io_contract)
endif()
if(TARGET xlink_runtime_demo)
    add_test(NAME integration.runtime-example COMMAND xlink_runtime_demo)
endif()
if(TARGET xlink::time)
    xlink_contract(clock time)
endif()
if(TARGET xlink::security)
    xlink_contract(security security)
endif()
if(TARGET xlink::management)
    xlink_contract(snapshot management)
endif()
if(TARGET xlink::assurance)
    add_test(
        NAME integration.assurance-resources
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/assurance/measure.py"
    )
endif()
if(TARGET xlink::security_linux)
    xlink_contract(security_linux security_linux)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(
            test_security_linux
            PRIVATE XLINK_TEST_WRAP_FSYNC=1
        )
        target_link_options(test_security_linux PRIVATE "LINKER:--wrap=fsync")
    endif()
endif()
if(TARGET xlink_ref_leaf_role)
    add_executable(xlink_leaf_contract integration/deployment/leaf/contract.c)
    target_link_libraries(xlink_leaf_contract PRIVATE xlink_ref_leaf_role)
    add_test(NAME deployment.leaf COMMAND xlink_leaf_contract)
endif()
if(TARGET xlink_ref_config)
    add_executable(xlink_ref_config_lease integration/deployment/config/lease.c)
    target_link_libraries(
        xlink_ref_config_lease
        PRIVATE xlink_ref_config_client
    )
    add_test(NAME deployment.config-lease COMMAND xlink_ref_config_lease)
    add_test(
        NAME deployment.config
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/deployment/config/test.py"
            "$<TARGET_FILE:xlink_ref_config>"
    )
endif()
if(TARGET xlink_ref_udp_role)
    add_executable(xlink_relay_udp_contract integration/deployment/relay/udp.c)
    target_link_libraries(xlink_relay_udp_contract PRIVATE xlink_ref_udp_role)
    add_test(NAME deployment.udp COMMAND xlink_relay_udp_contract)
endif()
if(
    TARGET xlink_ref_relay
    AND TARGET xlink_ref_controller
    AND TARGET xlink_ref_config
    AND TARGET xlink_ref_leaf
)
    add_test(
        NAME deployment.robot-contract
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/deployment/test_robot.py"
            --leaf "$<TARGET_FILE:xlink_ref_leaf>" --controller
            "$<TARGET_FILE:xlink_ref_controller>" --relay
            "$<TARGET_FILE:xlink_ref_relay>" --config
            "$<TARGET_FILE:xlink_ref_config>" --monitor
            "$<TARGET_FILE:xlink_ref_monitor>"
    )
    add_test(
        NAME deployment.robot
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/deployment/run_native.py"
            "${PROJECT_BINARY_DIR}" "$<CONFIG>"
    )
endif()
if(TARGET xlink_trusted_sample)
    add_test(NAME integration.trusted-sample COMMAND xlink_trusted_sample)
endif()
if(TARGET xlink::kernel)
    add_executable(xlink_kernel_vectors integration/kernel_vectors.c)
    target_link_libraries(xlink_kernel_vectors PRIVATE xlink::kernel)
    add_test(
        NAME integration.kernel-vectors
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_kernel_vectors.py"
            --peer "$<TARGET_FILE:xlink_kernel_vectors>"
    )
endif()
if(TARGET xlink::can)
    xlink_contract(transport can)
    xlink_contract(transport_rx can)
endif()
if(TARGET xlink::transport)
    xlink_contract(transport_budget transport)
    if(TARGET xlink_transport_schedule)
        add_test(
            NAME integration.transport-schedule
            COMMAND xlink_transport_schedule
        )
    endif()
endif()
if(TARGET xlink::messaging)
    xlink_contract(messaging_ports messaging)
    xlink_contract(delivery messaging)
    xlink_contract(stream messaging)
    add_test(NAME integration.messaging-demo COMMAND xlink_messaging_demo)
    add_test(
        NAME integration.messaging-resources
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/messaging/measure.py"
    )
endif()
if(TARGET xlink::messaging_can)
    add_test(
        NAME integration.messaging-can-classic
        COMMAND xlink_messaging_can_demo
    )
    add_test(
        NAME integration.messaging-can-fd
        COMMAND xlink_messaging_can_demo fd
    )
    add_test(
        NAME integration.messaging-event-can
        COMMAND xlink_messaging_can_demo event
    )
    add_executable(xlink_messaging_stream_can integration/can_stream.c)
    target_link_libraries(xlink_messaging_stream_can PRIVATE xlink_demo_can)
    add_test(
        NAME integration.messaging-stream-can
        COMMAND xlink_messaging_stream_can
    )
endif()
if(TARGET xlink::network)
    xlink_contract(router network)
    if(XLINK_BUILD_PROTECTED_ROUTING)
        xlink_contract(protected_router network)
    endif()
    add_test(
        NAME integration.network-resources
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/network/measure.py"
    )
endif()
if(TARGET xlink::network_can)
    xlink_contract(network_can network_can)
endif()
if(TARGET xlink::gateway)
    xlink_contract(gateway gateway)
    add_test(NAME integration.gateway-rpc COMMAND xlink_gateway_rpc)
endif()
if(TARGET xlink_routed_rpc)
    add_test(NAME integration.routed-rpc COMMAND xlink_routed_rpc)
endif()
if(TARGET xlink::can_publisher)
    xlink_contract(can_publisher can_publisher)
endif()
if(TARGET xlink::endpoint_can)
    add_executable(xlink_transport_vectors integration/transport_vectors.c)
    target_link_libraries(xlink_transport_vectors PRIVATE xlink::endpoint_can)
    target_include_directories(xlink_transport_vectors PRIVATE support)
    add_test(
        NAME integration.transport-vectors
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_transport_vectors.py"
            --peer "$<TARGET_FILE:xlink_transport_vectors>"
    )
    add_executable(
        xlink_transport_endpoint_vectors
        integration/transport_endpoint.c
    )
    target_include_directories(xlink_transport_endpoint_vectors PRIVATE support)
    target_link_libraries(
        xlink_transport_endpoint_vectors
        PRIVATE xlink::endpoint_can
    )
    add_test(
        NAME integration.transport-endpoints
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_transport_endpoint.py"
            --peer "$<TARGET_FILE:xlink_transport_endpoint_vectors>"
    )
    add_test(
        NAME integration.transport-resources
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/transport/measure.py"
    )
endif()
if(TARGET xlink::socketcan_transport AND TARGET xlink::endpoint_can)
    add_executable(xlink_transport_socketcan integration/transport_socketcan.c)
    target_include_directories(xlink_transport_socketcan PRIVATE support)
    target_link_libraries(
        xlink_transport_socketcan
        PRIVATE
            xlink::socketcan_transport
            xlink::endpoint_can
            xlink_demo_raw_can
    )
    add_test(
        NAME integration.transport-socketcan
        COMMAND xlink_transport_socketcan
    )
endif()
if(TARGET xlink_kernel_local)
    add_test(NAME integration.kernel-local COMMAND xlink_kernel_local)
endif()
if(TARGET xlink::kernel)
    add_test(
        NAME integration.kernel-resources
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/kernel/measure.py"
    )
endif()
add_test(
    NAME integration.installed-sdk
    COMMAND
        "${CMAKE_COMMAND}" "-DPARENT_BUILD=${PROJECT_BINARY_DIR}"
        "-DSDK_TEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer/$<CONFIG>"
        "-DINCLUDE_SUBDIR=${CMAKE_INSTALL_INCLUDEDIR}"
        "-DLIB_SUBDIR=${CMAKE_INSTALL_LIBDIR}"
        "-DBIN_SUBDIR=${CMAKE_INSTALL_BINDIR}"
        "-DSTATIC_PREFIX=${CMAKE_STATIC_LIBRARY_PREFIX}"
        "-DSTATIC_SUFFIX=${CMAKE_STATIC_LIBRARY_SUFFIX}"
        "-DCOMPONENTS=$<JOIN:${XLINK_CAPABILITIES},,>"
        "-DC_COMPILER=${CMAKE_C_COMPILER}"
        "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DGENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
        "-DGENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}"
        "-DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/integration/consumer"
        "-DGENERATOR=${CMAKE_GENERATOR}" "-DBUILD_CONFIG=$<CONFIG>"
        "-DC_FLAGS=${CMAKE_C_FLAGS}" "-DCXX_FLAGS=${CMAKE_CXX_FLAGS}"
        "-DLINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}" -P
        "${CMAKE_CURRENT_SOURCE_DIR}/integration/install.cmake"
)
option(
    XLINK_TEST_GTEST
    "Run the independent C++17 Canonical codec contract"
    OFF
)
if(XLINK_TEST_GTEST)
    if(NOT TARGET xlink::codec)
        message(FATAL_ERROR "The C++ codec contract requires XLINK_BUILD_CODEC")
    endif()
    enable_language(CXX)
    file(READ "${PROJECT_SOURCE_DIR}/dependencies/googletest.lock.json" lock)
    string(JSON version GET "${lock}" package_version)
    find_package(GTest ${version} EXACT CONFIG QUIET)
    if(NOT GTest_FOUND)
        include(FetchContent)
        string(JSON url GET "${lock}" url)
        string(JSON revision GET "${lock}" revision)
        set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
        set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(
            googletest
            GIT_REPOSITORY "${url}"
            GIT_TAG "${revision}"
        )
        FetchContent_MakeAvailable(googletest)
    endif()
    add_executable(xlink_cpp_contracts contract/test_codec.cpp)
    target_compile_features(xlink_cpp_contracts PRIVATE cxx_std_17)
    set_target_properties(xlink_cpp_contracts PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(
        xlink_cpp_contracts
        PRIVATE GTest::gtest_main xlink::codec
    )
    add_test(NAME contract.cpp-codec COMMAND xlink_cpp_contracts)
endif()

option(
    XLINK_BUILD_FUZZER
    "Instrument the production codecs with Clang libFuzzer"
    OFF
)
if(XLINK_BUILD_FUZZER)
    if(NOT TARGET xlink::codec OR NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(
            FATAL_ERROR
            "The codec fuzzer requires XLINK_BUILD_CODEC and Clang libFuzzer"
        )
    endif()
    # Instrument the actual translation units. Other SDK consumers keep their
    # normal ABI and link flags when building the optional fuzz target.
    get_target_property(codec_sources xlink_codec SOURCES)
    list(TRANSFORM codec_sources PREPEND "${PROJECT_SOURCE_DIR}/")
    add_executable(xlink_fuzz fuzz/codec_fuzz.c ${codec_sources})
    target_include_directories(
        xlink_fuzz
        PRIVATE "${PROJECT_SOURCE_DIR}/include"
    )
    target_compile_features(xlink_fuzz PRIVATE c_std_11)
    set_target_properties(
        xlink_fuzz
        PROPERTIES C_STANDARD_REQUIRED YES C_EXTENSIONS OFF
    )
    target_compile_options(
        xlink_fuzz
        PRIVATE
            -fno-omit-frame-pointer
            -fsanitize=fuzzer-no-link,address,undefined
    )
    target_link_options(xlink_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
endif()
add_test(
    NAME integration.profiles
    COMMAND
        "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DSDK_TEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/profiles/$<CONFIG>"
        "-DGENERATOR=${CMAKE_GENERATOR}"
        "-DGENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
        "-DGENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}"
        "-DBUILD_CONFIG=$<CONFIG>" "-DC_COMPILER=${CMAKE_C_COMPILER}" -P
        "${CMAKE_CURRENT_SOURCE_DIR}/integration/profiles.cmake"
)
add_test(
    NAME qualification.hil-evidence
    COMMAND
        "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/hil/qualify.py"
        --self-test
)
get_property(cases DIRECTORY PROPERTY TESTS)
set_tests_properties(${cases} PROPERTIES TIMEOUT 90)
