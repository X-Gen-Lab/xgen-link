# XGen Link

XGen Link is a C11 SDK for communication between embedded nodes, with reliable events, request/reply transactions, bounded streams and static multi-hop routing. Nodes on one chip share a runtime and exchange bounded, caller-owned records. On a CAN link, the sender can switch channels at each frame boundary. Applications choose the capabilities and storage they need at build time.

[中文开发手册](https://x-gen-lab.github.io/xgen-link/zh/) · [English handbook](https://x-gen-lab.github.io/xgen-link/en/)

## Run two local nodes

A clean checkout needs CMake 3.21 or newer and a C compiler. Enable the examples, build and run the two-node deployment on a host.

```sh
cmake -S . -B build/first -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/first
./build/first/examples/xlink_kernel_local
```

The source node publishes a velocity sample and immediately reuses its input. A later runtime step delivers the copy to the destination. The example prints the following values.

```text
flow=70001 sequence=16909060 linear=-123 mm/s angular=45 mrad/s
```

Run `./build/first/examples/xlink_transport_schedule` to see a control sample take the next Classic CAN frame while a background record is still in progress. The guide gives the frame sequence and the assumptions behind its timing. [Single-hop transport](docs/specification/en/m3-transport.md)

Run `./build/first/examples/xlink_messaging_demo` to drop the first RPC reply and recover it through a retry. The handler runs once and returns 42. [Reliable delivery](docs/specification/en/m4-delivery.md)

Run `./build/first/examples/xlink_routed_rpc` to follow an RPC from Classic CAN across two routers and two CAN FD hops. Run `./build/first/examples/xlink_gateway_rpc` to follow two linked RPCs across a domain boundary. [Routing and gateways](docs/specification/en/m5-network.md)

On Linux with OpenSSL 3 development headers, enable `-DXLINK_BUILD_SECURITY_LINUX=ON` in a fresh example build and run `xlink_trusted_sample`. It exercises authenticated source time, a protected route and a policy update. [Trusted sample and recovery](docs/specification/en/m6-assurance.md)

## Run the heterogeneous robot deployment

On Linux, use the example build above and Python 3.10 or newer. A 512 B leaf publishes a Compact sample. The controller limits its linear velocity and sends the adopted value through a relay to Linux. A separate configuration RPC returns the applied limit after the first reply is lost.

```sh
python3 examples/robot/run.py --build build/first --output build/m7-native
```

The output directory holds the records exchanged by the roles and a trace of the run. The guide shows how to run the same workload on simulated ATtiny85, Cortex-M0 and ATmega644P CPUs and how to use a Linux virtual CAN interface. [Reference deployment and resource measurements](docs/specification/en/m7-deployment.md)

## Consume the installed SDK

```sh
cmake --install build/first --prefix "$PWD/build/sdk"
```

Point the application's `CMAKE_PREFIX_PATH` at that directory and select its components. A codec consumer can encode a Canonical record or borrow a Compact payload without importing runtime state.

```cmake
find_package(XLink 2 CONFIG REQUIRED COMPONENTS codec)
target_link_libraries(device PRIVATE xlink::codec)
```

| SDK component | Responsibility |
| --- | --- |
| `xlink::kernel` | Local nodes, endpoint dispatch, generation checks and static storage |
| `xlink::codec` | Canonical A and Compact bytes, integrity and borrowed decode views |
| `xlink::transport` | Raw CAN frames, bounded TX/RX and scheduling budgets |
| `xlink::endpoint` | Authorized runtime-to-CAN delivery and the fixed Compact publisher |
| `xlink::socketcan_transport` | Nonblocking Linux CAN_RAW descriptor access |
| `xlink::messaging` | Reliable EVENT and RPC, bounded stop-and-wait streams and a local copy mailbox |
| `xlink::messaging_can` | Canonical encoding and admission for messaging endpoints over CAN |
| `xlink::network` | Trusted static unicast routes, multicast branches and deferred local delivery |
| `xlink::network_can` | Bind complete Canonical envelopes to preadmitted CAN lanes |
| `xlink::gateway` | Terminate one authorized RPC and correlate a new transaction in another domain |
| `xlink::time` | Bounded time evidence, source age and reservation intervals |
| `xlink::security` | Directional AEAD sessions, durable nonce reservation and replay checks |
| `xlink::management` | Transactional policy snapshots and bounded discovery candidates |
| `xlink::assurance` | Authenticated admission and rechecks against current policy and source age |
| `xlink::security_linux` | Optional OpenSSL provider and durable file counter store |

Public headers follow these responsibilities under `include/xlink/`. The architecture chapter maps them to their implementation directories. [Source map](docs/specification/en/002-architecture.md) · [C API](https://x-gen-lab.github.io/xgen-link/en/api.html)

## Deployment and qualification

- Run the same two-node ownership contract on FreeRTOS or Zephyr. The OS posts copied events and one task owns the protocol state. [FreeRTOS](examples/multi_node/freertos/) · [Zephyr](examples/multi_node/zephyr/)
- Use the installed Compact codec from an allocation-free Rust application. [Rust binding](bindings/rust/)
- Compare firmware Flash, static SRAM and observed stack on AVR and Cortex-M0, and distinguish simulator results from product timing. [Local runtime](docs/specification/en/m2-kernel.md) · [CAN qualification](docs/specification/en/m3-transport.md)
- Trace lost acknowledgements, cached replies and stream credit across the M4 delivery paths. [Reliable delivery](docs/specification/en/m4-delivery.md) · [Milestones](docs/specification/en/README.md) · [Build and test](CONTRIBUTING.md)

SDK 2 keeps the M1 record bytes. The previous Wire v1 product, its tools and handbook are available at their last integrated revision. [Historical source](https://github.com/X-Gen-Lab/xgen-link/tree/60d20e55f128695ca25a5b47bcb42e168e936283)
