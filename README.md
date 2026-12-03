# XGen Link

XGen Link provides C11 communication libraries for mixed embedded systems. Its Wire v1 runtime connects network nodes through 16-bit service ports. Nodes on one MCU share interfaces, queues and routes while owning their own sessions and reliable transactions.

**[中文开发手册](https://x-gen-lab.github.io/xgen-link/zh/) · [English developer handbook](https://x-gen-lab.github.io/xgen-link/en/)**

XLink Next provides local and single-hop delivery. Link `xlink::kernel` for heap-free delivery within one execution domain. Link `xlink::transport` for single-hop Classic CAN and CAN FD. The M3 guide follows a control sample through competing frames and calculates whether a separate Compact flow can meet its 5 ms adoption deadline. [M3 单跳传输](docs/specification/m3-transport.md) · [M3 single-hop transport](docs/specification/en/m3-transport.md) · [M2 本地内核](docs/specification/m2-kernel.md) · [M2 local kernel](docs/specification/en/m2-kernel.md) · [Architecture](docs/specification/en/README.md)

## Build and run

```sh
cmake --preset host
cmake --build --preset host --target xlink_network
./build/host/examples/xlink_network
```

The host example sends one device query across Classic CAN and a COBS serial link. A second query travels between two nodes on the destination runtime. The expected output is `remote=1 local=1 CAN frames=19 serial packets=2`. The first-run guide explains each count and repeats the experiment with endpoint protection. [Run two RPCs](https://x-gen-lab.github.io/xgen-link/en/quickstart.html)

For Wire v1 firmware select `-DXLINK_PROFILE=tiny`, `standard`, `advanced` or `full` when building the library. The producer controls feature selection. A standalone application can install the resulting SDK and link it by name.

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
