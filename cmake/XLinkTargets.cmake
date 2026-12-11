xlink_feature(XLINK_BUILD_KERNEL "Build the local kernel" ON local embedded full)
xlink_feature(XLINK_BUILD_TRANSPORT "Build medium-independent time budgets" ON embedded router full)
xlink_feature(XLINK_BUILD_CODEC "Build the independent Canonical and Compact codecs" "${XLINK_BUILD_TRANSPORT}" micro embedded router full)
xlink_feature(XLINK_BUILD_CAN "Build the CAN scheduler and reassembly" "${XLINK_BUILD_TRANSPORT}" embedded router full)
xlink_feature(XLINK_BUILD_UART "Build the UART byte-stream binding" "${XLINK_BUILD_TRANSPORT}" embedded router full)
xlink_feature(XLINK_BUILD_UDP "Build the UDP datagram binding" "${XLINK_BUILD_TRANSPORT}" embedded router full)
xlink_feature(XLINK_BUILD_MESSAGING "Build reliable delivery, RPC and bounded streams" "${XLINK_BUILD_CODEC}" embedded full)
xlink_feature(XLINK_BUILD_NETWORK "Build static routing and group distribution" "${XLINK_BUILD_CODEC}" router full)
xlink_feature(XLINK_BUILD_TIME "Build bounded time and freshness evidence" "${XLINK_BUILD_CODEC}" embedded full)
xlink_feature(XLINK_BUILD_SECURITY "Build protected Canonical sessions" "${XLINK_BUILD_CODEC}" full)
xlink_feature(XLINK_BUILD_MANAGEMENT "Build authenticated control-plane snapshots" "${XLINK_BUILD_TIME}" full)
xlink_feature(
    XLINK_BUILD_PROTECTED_ROUTING
    "Enable opaque D2 forwarding in the router"
    "${XLINK_BUILD_SECURITY}"
    router
    full
)

set(can_frame OFF)
set(publisher_default OFF)
if(XLINK_BUILD_CAN AND XLINK_BUILD_CODEC)
    set(publisher_default ON)
endif()
xlink_feature(XLINK_BUILD_CAN_PUBLISHER "Build the fixed Compact CAN publisher" "${publisher_default}" micro embedded full)
if(XLINK_BUILD_CAN OR XLINK_BUILD_CAN_PUBLISHER)
    set(can_frame ON)
endif()

set(gateway_default OFF)
set(runtime_default OFF)
if(XLINK_BUILD_NETWORK AND XLINK_BUILD_MESSAGING)
    set(gateway_default ON)
endif()
if(XLINK_BUILD_KERNEL AND XLINK_BUILD_MESSAGING)
    set(runtime_default ON)
endif()
xlink_feature(XLINK_BUILD_GATEWAY "Build the authorized RPC gateway" "${gateway_default}" full)
xlink_feature(XLINK_BUILD_RUNTIME "Build the statically composed application API" "${runtime_default}" embedded full)
xlink_feature(XLINK_BUILD_SYSTEM "Build bounded execution and system lifecycle" "${XLINK_BUILD_RUNTIME}" embedded router full)
set(system_runtime_default OFF)
if(XLINK_BUILD_SYSTEM AND XLINK_BUILD_RUNTIME AND XLINK_BUILD_TRANSPORT)
    set(system_runtime_default ON)
endif()
xlink_feature(XLINK_BUILD_SYSTEM_RUNTIME "Build static Runtime stages and record ports" "${system_runtime_default}" embedded full)
xlink_feature(XLINK_BUILD_DIAGNOSTICS "Build bounded metadata-only diagnostics" "${XLINK_BUILD_SYSTEM}" full)
xlink_feature(XLINK_BUILD_FABRIC "Build bounded distributed execution and configuration" OFF full)
set(fabric_evidence_default OFF)
if(XLINK_BUILD_FABRIC AND XLINK_BUILD_DIAGNOSTICS)
    set(fabric_evidence_default ON)
endif()
xlink_feature(XLINK_BUILD_FABRIC_EVIDENCE "Build distributed trace evidence" "${fabric_evidence_default}")
xlink_feature(XLINK_BUILD_SPI "Build fixed-cell SPI record exchanges" "${XLINK_BUILD_TRANSPORT}" full)
xlink_feature(XLINK_BUILD_RS485 "Build guarded half-duplex serial records" "${XLINK_BUILD_UART}" full)
xlink_feature(XLINK_BUILD_STM32_CAN "Build the STM32 CAN provider contract" "${XLINK_BUILD_CAN}" embedded full)
xlink_feature(XLINK_BUILD_STM32_UART "Build the STM32 UART DMA provider contract" "${XLINK_BUILD_UART}" embedded full)

set(socketcan_default OFF)
set(record_io_default OFF)
set(security_linux_default OFF)
set(executor_linux_default OFF)
set(ipc_linux_default OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(socketcan_default "${XLINK_BUILD_CAN}")
    if(XLINK_BUILD_UART OR XLINK_BUILD_UDP)
        set(record_io_default ON)
    endif()
    if(XLINK_PROFILE STREQUAL "full")
        set(security_linux_default "${XLINK_BUILD_SECURITY}")
    endif()
    set(executor_linux_default "${XLINK_BUILD_SYSTEM}")
    set(ipc_linux_default "${XLINK_BUILD_TRANSPORT}")
endif()
xlink_feature(XLINK_BUILD_SOCKETCAN "Build the Linux SocketCAN port" "${socketcan_default}")
xlink_feature(XLINK_BUILD_RECORD_IO_LINUX "Build the Linux record I/O port" "${record_io_default}")
xlink_feature(XLINK_BUILD_SECURITY_LINUX "Build OpenSSL and durable Linux security providers" "${security_linux_default}")
set(fabric_configuration_linux_default OFF)
if(XLINK_BUILD_SECURITY_LINUX AND XLINK_BUILD_FABRIC)
    set(fabric_configuration_linux_default ON)
endif()
xlink_feature(XLINK_BUILD_FABRIC_CONFIGURATION_LINUX "Build durable Linux configuration decisions" "${fabric_configuration_linux_default}")
xlink_feature(XLINK_BUILD_EXECUTOR_LINUX "Build the Linux epoll, timer and wake provider" "${executor_linux_default}")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    xlink_feature(XLINK_BUILD_IPC_LINUX "Build Linux shared-memory record channels" "${ipc_linux_default}" full)
else()
    xlink_feature(XLINK_BUILD_IPC_LINUX "Build Linux shared-memory record channels" OFF)
endif()
foreach(
    provider
    IN
    ITEMS
        SOCKETCAN
        RECORD_IO_LINUX
        SECURITY_LINUX
        EXECUTOR_LINUX
        IPC_LINUX
        FABRIC_CONFIGURATION_LINUX
)
    if(XLINK_BUILD_${provider} AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "XLINK_BUILD_${provider} requires Linux")
    endif()
endforeach()

set(assurance OFF)
set(endpoint_can OFF)
set(messaging_can OFF)
set(network_can OFF)
if(XLINK_BUILD_SECURITY AND XLINK_BUILD_MANAGEMENT)
    set(assurance ON)
endif()
if(XLINK_BUILD_CAN)
    if(XLINK_BUILD_KERNEL AND XLINK_BUILD_CODEC)
        set(endpoint_can ON)
    endif()
    set(messaging_can "${XLINK_BUILD_MESSAGING}")
    set(network_can "${XLINK_BUILD_NETWORK}")
endif()

xlink_component(kernel
    WHEN XLINK_BUILD_KERNEL
    SOURCES src/runtime/kernel.c src/runtime/partition.c
    HEADERS runtime/kernel.h
)
xlink_component(codec
    WHEN XLINK_BUILD_CODEC
    SOURCES src/codec/canonical/record.c src/codec/compact/sample.c src/codec/protected/record.c
    HEADERS codec/canonical.h codec/compact.h codec/protected.h
)
xlink_component(transport
    WHEN XLINK_BUILD_TRANSPORT
    SOURCES src/transport/budget.c
    HEADERS transport/budget.h transport/record.h
)
xlink_component(can_frame
    WHEN can_frame
    SOURCES src/bindings/can/frame.c
    HEADERS bindings/can/frame.h
)
xlink_component(can
    WHEN XLINK_BUILD_CAN
    SOURCES src/bindings/can/tx.c src/bindings/can/rx.c src/bindings/can/channel.c
    HEADERS bindings/can/tx.h bindings/can/rx.h
    DEPENDS can_frame
)
xlink_component(can_publisher
    WHEN XLINK_BUILD_CAN_PUBLISHER
    SOURCES src/bindings/can/publisher.c
    HEADERS bindings/can/publisher.h
    DEPENDS can_frame codec
)
xlink_component(endpoint_can
    WHEN endpoint_can
    SOURCES src/bindings/can/endpoint.c
    HEADERS bindings/can/endpoint.h
    DEPENDS kernel codec can
)
xlink_component(socketcan_transport
    WHEN XLINK_BUILD_SOCKETCAN
    SOURCES ports/linux/socketcan.c
    HEADERS ports/linux/socketcan.h
    DEPENDS can
)
xlink_component(uart
    WHEN XLINK_BUILD_UART
    SOURCES src/bindings/uart/uart.c
    HEADERS bindings/uart/uart.h
    DEPENDS transport
)
xlink_component(udp
    WHEN XLINK_BUILD_UDP
    SOURCES src/bindings/udp/udp.c
    HEADERS bindings/udp/udp.h
    DEPENDS transport
)
xlink_component(record_io_linux
    WHEN XLINK_BUILD_RECORD_IO_LINUX
    SOURCES ports/linux/record_io.c
    HEADERS ports/linux/record_io.h
    DEPENDS transport
)
xlink_component(messaging
    WHEN XLINK_BUILD_MESSAGING
    SOURCES src/messaging/delivery.c src/messaging/port.c src/messaging/stream.c
    HEADERS messaging/delivery.h messaging/port.h messaging/stream.h
    DEPENDS codec
)
xlink_component(messaging_can
    WHEN messaging_can
    SOURCES src/bindings/can/messaging.c
    HEADERS bindings/can/messaging.h
    DEPENDS messaging can
)
xlink_component(network
    WHEN XLINK_BUILD_NETWORK
    SOURCES src/network/router.c src/network/failover.c
    HEADERS network/router.h network/failover.h
    DEPENDS codec
    DEFINITIONS "XLINK_NETWORK_PROTECTED=$<BOOL:${XLINK_BUILD_PROTECTED_ROUTING}>"
)
xlink_component(network_can
    WHEN network_can
    SOURCES src/bindings/can/network.c
    HEADERS bindings/can/network.h
    DEPENDS network can
)
xlink_component(gateway
    WHEN XLINK_BUILD_GATEWAY
    SOURCES src/network/gateway.c
    HEADERS network/gateway.h
    DEPENDS messaging
)
xlink_component(time
    WHEN XLINK_BUILD_TIME
    SOURCES src/time/clock.c
    HEADERS time/clock.h
)
xlink_component(security
    WHEN XLINK_BUILD_SECURITY
    SOURCES src/security/session.c
    HEADERS security/session.h
    DEPENDS codec
)
xlink_component(management
    WHEN XLINK_BUILD_MANAGEMENT
    SOURCES src/management/snapshot.c src/management/reconfigure.c
    HEADERS management/snapshot.h management/reconfigure.h
    DEPENDS time
)
xlink_component(assurance
    WHEN assurance
    SOURCES src/assurance/admission.c
    HEADERS assurance/admission.h
    DEPENDS security management
)
xlink_component(security_linux
    WHEN XLINK_BUILD_SECURITY_LINUX
    SOURCES ports/linux/aead.c ports/linux/counter_store.c
    HEADERS ports/linux/security.h
    DEPENDS security
    PACKAGE OpenSSL
    VERSION 3.0
    PACKAGE_COMPONENTS Crypto
    EXTERNAL_TARGETS OpenSSL::Crypto
)
xlink_component(runtime
    WHEN XLINK_BUILD_RUNTIME
    SOURCES src/runtime/runtime.c
    HEADERS xlink.h
    DEPENDS kernel messaging
)
xlink_component(system
    WHEN XLINK_BUILD_SYSTEM
    SOURCES src/runtime/system.c src/runtime/executor.c
    HEADERS runtime/system.h
)
xlink_component(system_runtime
    WHEN XLINK_BUILD_SYSTEM_RUNTIME
    SOURCES src/runtime/system_runtime.c src/runtime/records.c
    HEADERS runtime/system_runtime.h runtime/records.h
    DEPENDS system runtime transport
)
xlink_component(diagnostics
    WHEN XLINK_BUILD_DIAGNOSTICS
    SOURCES src/diagnostics/trace.c
    HEADERS diagnostics/trace.h
)
xlink_component(fabric
    WHEN XLINK_BUILD_FABRIC
    SOURCES src/fabric/ipc.c src/fabric/lifecycle.c src/fabric/configuration.c src/fabric/pool.c
    HEADERS fabric/identity.h fabric/ipc.h fabric/lifecycle.h fabric/configuration.h fabric/pool.h
    DEPENDS transport
)
xlink_component(fabric_evidence
    WHEN XLINK_BUILD_FABRIC_EVIDENCE
    SOURCES src/fabric/evidence.c
    HEADERS fabric/evidence.h
    DEPENDS diagnostics
)
xlink_component(fabric_configuration_linux
    WHEN XLINK_BUILD_FABRIC_CONFIGURATION_LINUX
    SOURCES ports/linux/fabric_configuration.c
    HEADERS ports/linux/fabric_configuration.h
    DEPENDS fabric
    PACKAGE OpenSSL
    VERSION 3.0
    PACKAGE_COMPONENTS Crypto
    EXTERNAL_TARGETS OpenSSL::Crypto
)
xlink_component(spi
    WHEN XLINK_BUILD_SPI
    SOURCES src/bindings/spi/spi.c
    HEADERS bindings/spi/spi.h
    DEPENDS transport
)
xlink_component(rs485
    WHEN XLINK_BUILD_RS485
    SOURCES src/bindings/rs485/rs485.c
    HEADERS bindings/rs485/rs485.h
    DEPENDS uart
)
xlink_component(stm32_can
    WHEN XLINK_BUILD_STM32_CAN
    SOURCES ports/stm32/can.c
    HEADERS ports/stm32/can.h
    DEPENDS can
)
xlink_component(stm32_uart
    WHEN XLINK_BUILD_STM32_UART
    SOURCES ports/stm32/uart_dma.c
    HEADERS ports/stm32/uart_dma.h
    DEPENDS uart
)
xlink_component(executor_linux
    WHEN XLINK_BUILD_EXECUTOR_LINUX
    SOURCES ports/linux/executor.c
    HEADERS ports/linux/executor.h
)
xlink_component(ipc_linux
    WHEN XLINK_BUILD_IPC_LINUX
    SOURCES ports/linux/ipc.c
    HEADERS ports/linux/ipc.h
    DEPENDS transport
)
if(NOT XLINK_CAPABILITIES)
    message(FATAL_ERROR "Select at least one XLink component")
endif()
