# XGen Link

XGen Link is a C11 communication runtime for mixed embedded networks. Applications address a node and a 16-bit service port. Nodes on one MCU share interfaces, queues and routes while owning their own sessions and reliable transactions.

**[中文开发手册](https://x-gen-lab.github.io/xgen-link/zh/) · [English developer handbook](https://x-gen-lab.github.io/xgen-link/en/)**

XLink Next defines a shared communication model for local, compact and routed messages. M0 specifies the contracts. M1 compares encodings, transport and transaction behavior, and measures memory on AVR and Cortex-M0. [中文架构规范](docs/specification/README.md) · [English architecture specification](docs/specification/en/README.md) · [M1 研究结果](docs/specification/m1-results.md) · [M1 results](docs/specification/en/m1-results.md)

## Build and run

```sh
cmake --preset host
cmake --build --preset host --target xlink_network
./build/host/examples/xlink_network
```

The host example sends one device query across Classic CAN and a COBS serial link. A second query travels between two nodes on the destination runtime. The expected output is `remote=1 local=1 CAN frames=19 serial packets=2`. The first-run guide explains each count and repeats the experiment with endpoint protection. [Run two RPCs](https://x-gen-lab.github.io/xgen-link/en/quickstart.html)

For firmware select `-DXLINK_PROFILE=tiny`, `standard`, `advanced` or `full` when building the library. The producer controls feature selection. A standalone application can install the resulting SDK and link it by name.

```cmake
find_package(XLink 1 CONFIG REQUIRED COMPONENTS reliable rpc)
target_link_libraries(device PRIVATE xlink::xlink)
```

## Integration and reference

- Run the same two RPCs through Linux SocketCAN and a raw PTY. Drop the primary link in the deterministic deployment to compare single-route recovery with a serial backup. [Reference deployment](https://x-gen-lab.github.io/xgen-link/en/deployment.html#reference-deployment)
- Bring up a UART port, select a profile and establish driver buffer ownership. [MCU porting guide](https://x-gen-lab.github.io/xgen-link/en/porting.html)
- Decode a Wire v1 packet against a tested byte vector and look up C signatures, lifetimes and error returns. [Wire v1](https://x-gen-lab.github.io/xgen-link/en/wire.html) · [C API](https://x-gen-lab.github.io/xgen-link/en/api.html)
- Compare measured resources for a 512-byte telemetry device and a reliable RPC endpoint, or reproduce a signed OTA recovery. [Resource measurements](https://x-gen-lab.github.io/xgen-link/en/qualification.html) · [OTA guide](https://x-gen-lab.github.io/xgen-link/en/ota.html)

The portable library uses caller-owned workspaces. Products supply monotonic time, IRQ/DMA handling, key provisioning and durable storage. Build and validate contributions using the repository's locked tools. [Contributing](CONTRIBUTING.md)
