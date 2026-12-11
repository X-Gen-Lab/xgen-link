# XGen Link

XGen Link is a C11 communication SDK for embedded nodes. It gives local samples, reliable events, RPC, bounded streams and static multi-hop routes explicit resource and lifetime contracts. A deployment can use a fixed Compact CAN publisher, the local kernel or an application runtime with selected CAN, UART and UDP links.

[中文手册](https://x-gen-lab.github.io/xgen-link/zh/) · [English handbook](https://x-gen-lab.github.io/xgen-link/en/)

## Distributed System Fabric

The SDK 5 development branch adds optional cross-domain IPC, Flow gates, durable
configuration, admission of a static deployment and its backup, and causal
trace exchange. Build and run the Linux reference with OpenSSL 3 development
headers available.

```sh
python3 -m pip install -r requirements.txt
python3 examples/fabric/run.py --output build/fabric-reference
```

[Fabric reference and migration](docs/guide/en/fabric.md) · [Fabric 使用说明](docs/guide/fabric.md) · [Qualification](docs/qualification/en/sdk5.md)

## Deploy the System Runtime

SDK 4 can assemble already selected application, link and driver states under one executor. The Deployment Compiler checks board capabilities, resource and timing budgets, then emits C and a qualification plan. Linux and MCU ports preserve their own media contracts. [System Runtime](docs/guide/en/system.md) · [Deployment compiler](docs/guide/en/deployment.md) · [Release qualification](docs/qualification/en/sdk4.md)

## Run the application runtime

Use a C11 compiler and CMake 3.21 or newer. From a fresh checkout, enable examples and run a local publish and dispatch.

```sh
cmake -S . -B build/first -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/first --parallel 4
./build/first/examples/runtime/xlink_runtime_demo
```

```text
sample=23 work=1
```

The example uses `<xlink/xlink.h>` with a static deployment and a caller-owned runtime. The receiver runs during a later owner step. The same build provides CAN scheduling, routed RPC, a gateway and the Linux robot reference deployment. [Quick start](docs/zh/quickstart.md) · [Application example](examples/runtime/) · [Reference deployment](docs/specification/en/m7-deployment.md)

## Choose capabilities

Set `XLINK_PROFILE` to `micro`, `local`, `embedded`, `router` or `full` in a fresh build directory. Component options can override profile defaults. The micro profile includes the fixed Compact publisher and its codec and frame definitions. The local profile provides the kernel.

Install a configured build and request the component used by the application.

```sh
cmake --install build/first --prefix "$PWD/build/sdk"
```

```cmake
find_package(XLink 5 CONFIG REQUIRED COMPONENTS runtime)
target_link_libraries(device PRIVATE xlink::runtime)
```

Point the application's `CMAKE_PREFIX_PATH` at the installation. A tool that only reads record bytes can request `codec`. A Linux CAN driver user can request `socketcan_transport`. [Component and profile reference](docs/reference/en/README.md) · [C API](https://x-gen-lab.github.io/xgen-link/en/api.html)

## Generate a deployment

The host tools validate nodes, Flow, links and fixed-width schemas, then emit static C and a versioned manifest. The manifest and resource ledger can accompany the installed firmware. The generated CAN project can be read by XLink Studio. [Configuration and Studio](docs/guide/en/configuration.md)

## Verify a product path

Run the contract suite, target images and heterogeneous deployment, then record timing, storage and fault behavior on the selected hardware. Lab evidence remains pending for M8. [Qualification](docs/qualification/en/README.md) · [Build and test](CONTRIBUTING.md)

Canonical A and Compact wire definitions are published as executable contracts. SDK 2.4.0 and Wire v1 are available at their fixed revisions. [Specification](docs/specification/en/README.md) · [SDK 2.4.0](https://github.com/X-Gen-Lab/xgen-link/tree/9fa8caab17b277a01b47e37116ea0870d4bc95a9) · [Wire v1](https://github.com/X-Gen-Lab/xgen-link/tree/60d20e55f128695ca25a5b47bcb42e168e936283)
