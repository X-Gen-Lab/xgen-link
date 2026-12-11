# Components and build reference

After installation, use `find_package(XLink 5 CONFIG REQUIRED COMPONENTS ...)` to request components. CMake generates the package and build dependencies from the same declarations. Selected capabilities determine which libraries link and which runtime state the application allocates.

## Deployment profiles

Select a profile in a fresh build with `-DXLINK_PROFILE=<profile>`. Each `XLINK_BUILD_*=AUTO` option takes its profile default. Explicit `ON` and `OFF` values win, and configure reports dependency conflicts. The default `custom` profile provides the portable SDK. Linux enables OpenSSL and durable counters with `full` or through a separate option.

| Profile | Use it for | Capabilities |
| --- | --- | --- |
| `micro` | A fixed publisher with a few hundred bytes of SRAM | Codec, CAN frame mapping and Compact publishing. |
| `local` | Nodes sharing one chip | Kernel and caller-owned static storage. |
| `embedded` | Control and reliable delivery on a conventional MCU | Application runtime, messaging, time, CAN, UART, UDP and the corresponding endpoint adapters. |
| `router` | Forwarding between admitted links | Codec, admission budgets, Network, CAN routing adapter, UART and UDP. |
| `full` | A complete gateway or trusted endpoint | All portable components and providers available on the selected system. |

The `router` and `full` profiles enable opaque D2 forwarding through `XLINK_BUILD_PROTECTED_ROUTING`. The receiving security endpoint holds the session keys and verifies replay state.

## Choose components by responsibility

| Components | Responsibility |
| --- | --- |
| `kernel`, `runtime` | Local nodes, flow slots and dispatch. The application entrance assembles Kernel and Messaging. |
| `codec`, `transport` | Canonical and Compact bytes, plus medium-independent deadline analysis. |
| `can_frame`, `can`, `can_publisher` | Frame geometry, CAN queues and segmentation, and a fixed synchronous Compact publisher. |
| `endpoint_can`, `messaging_can`, `network_can` | Adapt CAN records to local flows, reliable endpoints or routing. |
| `uart`, `udp` | Serial stream framing or complete datagram admission. |
| `messaging`, `network`, `gateway` | Bounded events, RPC and streams, trusted static forwarding and multicast, and authorized cross-domain RPC. |
| `time`, `security`, `management`, `assurance` | Time evidence, protected associations, policy snapshots and final-use checks. |
| `socketcan_transport`, `record_io_linux`, `security_linux` | Linux CAN_RAW, serial and UDP descriptor I/O, OpenSSL and durable counters. |

[C headers and ownership contracts](../../zh/api.md) · [Component declarations](../../../CMakeLists.txt) · [中文](../README.md)

## Optional SDK 4 components

| Component | Responsibility |
| --- | --- |
| `system`, `system_runtime` | Bounded execution, phased retirement, application stages and record ports. |
| `fabric` | Cross-domain IPC, shared buffers, Flow lifecycle and distributed configuration. |
| `fabric_configuration_linux` | Durable configuration decision journal. |
| `fabric_evidence` | Bounded causal evidence and Studio exchange. |
| `diagnostics` | Bounded trace, state events, counters and byte export. |
| `executor_linux`, `ipc_linux` | Absolute wakeups, descriptor readiness and shared-memory record channels. |
| `stm32_can`, `stm32_uart` | Mailbox completion and UART DMA last access. |
| `spi`, `rs485` | Fixed full-duplex cells and half-duplex direction control. |

[Owner execution](../../guide/en/system.md) · [Trace exchange](../../../tools/diagnostics/README.md)
