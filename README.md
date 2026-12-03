# XGen Link

XGen Link 1.0 is a C11 communication runtime for mixed embedded networks. One runtime owns its physical ports and routes. Independently addressed nodes share those ports and retain their own delivery, session and authorization state. A 16-bit service port identifies the same operation on a local node, across a fieldbus, or behind a router.

## Build and run

```sh
cmake --preset host
cmake --build --preset host
ctest --preset host --no-tests=error
./build/host/examples/xlink_network --secure
```

The example calls a device service over segmented classic CAN, a forwarding runtime and a COBS serial link. A second RPC stays on the destination chip. Both endpoints use the same service handler and transaction rules. The example's simulated physical ports expose every frame to the production codecs.

For firmware select `-DXLINK_PROFILE=tiny`, `standard`, `advanced` or `full` when building the library. The producer controls feature selection. A standalone application can install the resulting SDK and link it by name.

```cmake
find_package(XLink 1 CONFIG REQUIRED COMPONENTS reliable rpc)
target_link_libraries(device PRIVATE xlink::xlink)
```

## Software and contracts

| Area | Implementations |
| --- | --- |
| Wire and addressing | 18-byte header, CRC32C, typed TLVs, node/port/session identity, hop-limited unicast, multicast and broadcast |
| Runtime | Per-port bounds, shared packet size classes, node quotas, priority and reserved feedback capacity, cooperative owner-driven scheduling |
| Delivery | Unicast ACK and retry, asynchronous RPC, bounded response replay, peer capability limits, subscriptions, latest-value and stream delivery |
| Network | Static exact/range/default routes, trusted leases, full-profile authenticated link-state control and alternate next hops |
| Bindings | COBS serial/USB CDC, RS-485 turnarounds, Classic CAN/CAN FD segmentation, single-frame Classic CAN control channels, SPI transactions, BLE/LoRa records, TCP framing, UDP and Unix sockets, Linux SocketCAN and coherent shared memory |
| Services | Device identity and discovery, address leases, heartbeats, parameters, fault/log/time services, bounded file access, resumable signed OTA |
| Security | Directional AEAD and replay windows, callback-based authorization, OpenSSL ChaCha20-Poly1305 and Ed25519 image verification |
| Language support and tools | C11 and C++17 SDK, Rust binding to the installed C codec, Python package, static schema codecs, UDP clients and simulated nodes, packet monitor, Wireshark dissector, ROS 2 bridge, Unix/UDP daemon |

The portable library uses caller-owned workspaces. Products supply monotonic time, interrupt/DMA ownership, key provisioning and durable storage. Hardware qualification pertains to the deployed board, driver and image.

[中文架构与使用手册](docs/zh/index.md) · [部署与拓扑](docs/zh/deployment.md) · [Wire 格式](docs/zh/wire.md) · [512 B 设备](docs/zh/tiny-leaf.md) · [验证与资源测量](docs/zh/qualification.md) · [Contributing](CONTRIBUTING.md)
