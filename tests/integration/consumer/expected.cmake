# Independent consumer contract. Keep source ownership and export mechanics
# in the producer, and test the observable component and header inventory.
set(expected_components
    kernel
    codec
    transport
    can_frame
    can
    can_publisher
    endpoint_can
    socketcan_transport
    uart
    udp
    record_io_linux
    messaging
    messaging_can
    network
    network_can
    gateway
    time
    security
    management
    assurance
    security_linux
    runtime
    system
    system_runtime
    diagnostics
    fabric
    fabric_evidence
    fabric_configuration_linux
    spi
    rs485
    stm32_can
    stm32_uart
    executor_linux
    ipc_linux
)
set(expected_common_headers base/requirements.h base/status.h)
set(expected_headers_kernel runtime/kernel.h)
set(expected_headers_codec codec/canonical.h codec/compact.h codec/protected.h)
set(expected_headers_transport transport/budget.h transport/record.h)
set(expected_headers_can_frame bindings/can/frame.h)
set(expected_headers_can bindings/can/rx.h bindings/can/tx.h)
set(expected_headers_can_publisher bindings/can/publisher.h)
set(expected_headers_endpoint_can bindings/can/endpoint.h)
set(expected_headers_socketcan_transport ports/linux/socketcan.h)
set(expected_headers_uart bindings/uart/uart.h)
set(expected_headers_udp bindings/udp/udp.h)
set(expected_headers_record_io_linux ports/linux/record_io.h)
set(expected_headers_messaging
    messaging/delivery.h
    messaging/port.h
    messaging/stream.h
)
set(expected_headers_messaging_can bindings/can/messaging.h)
set(expected_headers_network network/router.h network/failover.h)
set(expected_headers_network_can bindings/can/network.h)
set(expected_headers_gateway network/gateway.h)
set(expected_headers_time time/clock.h)
set(expected_headers_security security/session.h)
set(expected_headers_management management/snapshot.h management/reconfigure.h)
set(expected_headers_assurance assurance/admission.h)
set(expected_headers_security_linux ports/linux/security.h)
set(expected_headers_runtime xlink.h)
set(expected_headers_system runtime/system.h)
set(expected_headers_system_runtime runtime/records.h runtime/system_runtime.h)
set(expected_headers_diagnostics diagnostics/trace.h)
set(expected_headers_fabric
    fabric/identity.h
    fabric/ipc.h
    fabric/lifecycle.h
    fabric/configuration.h
    fabric/pool.h
)
set(expected_headers_fabric_evidence fabric/evidence.h)
set(expected_headers_fabric_configuration_linux
    ports/linux/fabric_configuration.h
)
set(expected_headers_spi bindings/spi/spi.h)
set(expected_headers_rs485 bindings/rs485/rs485.h)
set(expected_headers_stm32_can ports/stm32/can.h)
set(expected_headers_stm32_uart ports/stm32/uart_dma.h)
set(expected_headers_executor_linux ports/linux/executor.h)
set(expected_headers_ipc_linux ports/linux/ipc.h)

# Each row names all allowed transitive imports when the component is requested
# by itself. An unlisted import is a public packaging regression.
set(expected_requires_can can_frame)
set(expected_requires_can_publisher can_frame codec)
set(expected_requires_endpoint_can kernel codec can can_frame)
set(expected_requires_socketcan_transport can can_frame)
set(expected_requires_uart transport)
set(expected_requires_udp transport)
set(expected_requires_record_io_linux transport)
set(expected_requires_messaging codec)
set(expected_requires_messaging_can messaging codec can can_frame)
set(expected_requires_network codec)
set(expected_requires_network_can network codec can can_frame)
set(expected_requires_gateway messaging codec)
set(expected_requires_security codec)
set(expected_requires_management time)
set(expected_requires_assurance security codec management time)
set(expected_requires_security_linux security codec)
set(expected_requires_runtime kernel messaging codec)
set(expected_requires_system_runtime
    system
    runtime
    kernel
    messaging
    codec
    transport
)
set(expected_requires_spi transport)
set(expected_requires_rs485 uart transport)
set(expected_requires_stm32_can can can_frame)
set(expected_requires_stm32_uart uart transport)
set(expected_requires_ipc_linux transport)
set(expected_requires_fabric transport)
set(expected_requires_fabric_evidence diagnostics)
set(expected_requires_fabric_configuration_linux fabric transport)
