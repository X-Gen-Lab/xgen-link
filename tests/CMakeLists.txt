find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)

add_executable(test_kernel behavior/test_kernel.c)
target_link_libraries(test_kernel PRIVATE xlink::kernel)
add_test(NAME behavior.kernel COMMAND test_kernel)
add_executable(xlink_kernel_vectors integration/kernel_vectors.c)
target_link_libraries(xlink_kernel_vectors PRIVATE xlink::kernel)
add_test(
    NAME integration.kernel-vectors
    COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_kernel_vectors.py" --peer
        "$<TARGET_FILE:xlink_kernel_vectors>"
)
if(TARGET xlink_transport)
    add_executable(test_transport behavior/test_transport.c)
    add_executable(test_transport_rx behavior/test_transport_rx.c)
    add_executable(test_transport_budget behavior/test_transport_budget.c)
    foreach(contract transport transport_rx transport_budget)
        target_link_libraries(test_${contract} PRIVATE xlink::transport)
        add_test(NAME behavior.${contract} COMMAND test_${contract})
    endforeach()
    add_executable(xlink_transport_vectors integration/transport_vectors.c)
    target_link_libraries(xlink_transport_vectors PRIVATE xlink::transport)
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
    target_link_libraries(
        xlink_transport_endpoint_vectors
        PRIVATE xlink::transport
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
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/transport/measure.py"
    )
    if(TARGET xlink_transport_schedule)
        add_test(
            NAME integration.transport-schedule
            COMMAND xlink_transport_schedule
        )
    endif()
    if(TARGET xlink_socketcan_transport)
        add_executable(
            xlink_transport_socketcan
            integration/transport_socketcan.c
        )
        target_link_libraries(
            xlink_transport_socketcan
            PRIVATE xlink::socketcan_transport
        )
        add_test(
            NAME integration.transport-socketcan
            COMMAND xlink_transport_socketcan
        )
    endif()
endif()
if(TARGET xlink_kernel_local)
    add_test(NAME integration.kernel-local COMMAND xlink_kernel_local)
endif()
add_test(
    NAME integration.kernel-resources
    COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/integration/kernel/measure.py"
)
add_test(
    NAME integration.installed-sdk
    COMMAND
        "${CMAKE_COMMAND}" "-DPARENT_BUILD=${PROJECT_BINARY_DIR}"
        "-DSDK_TEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer"
        "-DSOURCE_HEADERS=${PROJECT_SOURCE_DIR}/include/xlink"
        "-DINCLUDE_SUBDIR=${CMAKE_INSTALL_INCLUDEDIR}"
        "-DWITH_WIRE=${XLINK_BUILD_WIRE}"
        "-DWITH_TRANSPORT=${XLINK_BUILD_TRANSPORT}"
        "-DWITH_SOCKETCAN_TRANSPORT=$<TARGET_EXISTS:xlink_socketcan_transport>"
        "-DPROFILE=${XLINK_PROFILE}" "-DC_COMPILER=${CMAKE_C_COMPILER}"
        "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DGENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
        "-DGENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}"
        "-DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/integration/consumer"
        "-DGENERATOR=${CMAKE_GENERATOR}" "-DBUILD_CONFIG=$<CONFIG>"
        "-DC_FLAGS=${CMAKE_C_FLAGS}" "-DCXX_FLAGS=${CMAKE_CXX_FLAGS}"
        "-DLINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}" -P
        "${CMAKE_CURRENT_SOURCE_DIR}/integration/install.cmake"
)
if(NOT XLINK_BUILD_WIRE)
    get_property(cases DIRECTORY PROPERTY TESTS)
    set_tests_properties(${cases} PROPERTIES TIMEOUT 90)
    return()
endif()

function(xlink_behavior name)
    add_executable(test_${name} "behavior/test_${name}.c")
    target_link_libraries(test_${name} PRIVATE xlink::xlink)
    add_test(NAME "behavior.${name}" COMMAND test_${name})
endfunction()

foreach(
    name
    wire
    runtime
    messaging
    control_load
    bindings
    services
    executor
)
    xlink_behavior(${name})
endforeach()
if(XLINK_HAS_FRAGMENTATION)
    xlink_behavior(classic_can_load)
endif()
if(XLINK_HAS_TOPOLOGY)
    xlink_behavior(topology)
endif()
if(XLINK_HAS_POSIX)
    xlink_behavior(posix)
endif()
if(XLINK_HAS_COMPACT_CAN)
    xlink_behavior(compact_can)
endif()
if(XLINK_HAS_SHARED_MEMORY AND UNIX)
    xlink_behavior(shared_memory)
endif()
if(XLINK_HAS_SECURITY AND XLINK_HAS_OPENSSL)
    xlink_behavior(security)
endif()
if(XLINK_HAS_OPENSSL AND XLINK_HAS_OTA)
    xlink_behavior(image)
endif()
add_executable(xlink_profile_peer integration/profile_peer.c)
target_link_libraries(xlink_profile_peer PRIVATE xlink::xlink)
add_executable(xlink_properties property/codec_properties.c)
target_link_libraries(xlink_properties PRIVATE xlink::xlink)
add_test(NAME property.protocol COMMAND xlink_properties)
option(
    XLINK_BUILD_FUZZER
    "Build Clang libFuzzer harness for Wire and stream decoders"
    OFF
)
if(XLINK_BUILD_FUZZER)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "XLINK_BUILD_FUZZER requires Clang")
    endif()
    # Compile the production decoders into this executable so instrumentation
    # covers their branches and memory accesses without altering the SDK archive.
    add_executable(
        xlink_fuzz
        fuzz/wire_fuzz.c
        "${PROJECT_SOURCE_DIR}/src/codec/wire.c"
        "${PROJECT_SOURCE_DIR}/src/bindings/stream.c"
    )
    target_compile_features(xlink_fuzz PRIVATE c_std_11)
    set_target_properties(
        xlink_fuzz
        PROPERTIES C_STANDARD_REQUIRED YES C_EXTENSIONS OFF
    )
    target_include_directories(
        xlink_fuzz
        PRIVATE "$<TARGET_PROPERTY:xlink,INTERFACE_INCLUDE_DIRECTORIES>"
    )
    target_compile_options(
        xlink_fuzz
        PRIVATE
            -fno-omit-frame-pointer
            -fsanitize=fuzzer-no-link,address,undefined
    )
    target_link_options(xlink_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
endif()
if(TARGET xlink_tiny_endpoint)
    add_test(NAME integration.tiny-endpoint COMMAND xlink_tiny_endpoint)
endif()
if(TARGET xlink_network)
    add_test(NAME integration.heterogeneous-rpc COMMAND xlink_network)
    add_test(
        NAME integration.single-route-recovery
        COMMAND xlink_network --outage
    )
    add_test(
        NAME integration.alternate-route-rpc
        COMMAND xlink_network --failover
    )
endif()
if(TARGET xlink_uart)
    add_test(
        NAME integration.uart-pty
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_uart.py"
            "$<TARGET_FILE:xlink_uart>"
    )
endif()
if(TARGET xlink_network AND XLINK_HAS_SECURITY AND XLINK_HAS_OPENSSL)
    add_test(NAME integration.protected-multihop COMMAND xlink_network --secure)
endif()
if(UNIX AND XLINK_HAS_POSIX AND XLINK_HAS_OPENSSL AND XLINK_HAS_OTA)
    add_executable(xlink_ota_peer integration/ota_peer.c)
    target_link_libraries(xlink_ota_peer PRIVATE xlink::xlink)
    add_test(
        NAME integration.signed-ota-cli
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_ota_cli.py"
            "$<TARGET_FILE:xlink_ota_peer>"
    )
endif()
if(XLINK_HAS_OPENSSL AND XLINK_HAS_SECURITY)
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -c
            "from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305"
        RESULT_VARIABLE missing_crypto
        ERROR_QUIET
    )
    if(NOT missing_crypto)
        add_test(
            NAME integration.python-aead
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_python_security.py"
                --peer "$<TARGET_FILE:xlink_wire_peer>"
        )
    endif()
endif()
if(TARGET xlinkd)
    add_test(
        NAME integration.ipc-udp
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_daemon.py"
            "$<TARGET_FILE:xlinkd>"
    )
endif()
add_test(
    NAME integration.ecosystem
    COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_ecosystem.py" --peer
        "$<TARGET_FILE:xlink_wire_peer>" --cc "${CMAKE_C_COMPILER}"
)
get_property(cases DIRECTORY PROPERTY TESTS)
set_tests_properties(${cases} PROPERTIES TIMEOUT 90)

option(
    XLINK_TEST_GTEST
    "Also exercise deployments through the independent C++ consumer"
    ON
)
if(XLINK_TEST_GTEST)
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
    add_executable(xlink_contracts behavior/test_contracts.cpp)
    target_compile_features(xlink_contracts PRIVATE cxx_std_17)
    target_link_libraries(
        xlink_contracts
        PRIVATE GTest::gtest_main xlink::xlink
    )
    include(GoogleTest)
    gtest_discover_tests(
        xlink_contracts
        TEST_PREFIX "deployment."
        PROPERTIES TIMEOUT 30
    )
endif()
