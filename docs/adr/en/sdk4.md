# SDK 4 system decisions

## System and component ownership

Device owns physical resources. Runtime owns an execution context. Node owns its logical identity and generation. Endpoint supplies a service. Flow fixes semantics, capacity and time limits. Link supplies verifiable per-hop capabilities. SAMPLE, EVENT, RPC and STREAM bytes follow the Canonical, Compact and Protected contracts. SDK 4 updates the C ABI and deployment manifest, with SDK 3 vectors and relay records pinned for comparison. [Object model](../../specification/en/003-object-model.md) · [Frozen baseline](../../../tests/qualification/sdk3-baseline.json)

System owns task selection, activation generation and retirement progress. Kernel, Messaging, Network, Time and Security own their protocol state. Tasks bind to components or local Flow slots. When service classes share a Delivery instance's pending and history storage, the resource proof accounts for that shared pool. A control sample can reserve its own slot and credits. Micro selects Codec, CAN frame mapping and the fixed publisher. [Components](../../reference/en/README.md) · [Owner execution](../../guide/en/system.md)

## Driver capabilities and last access

Application and link exchange uses bounded record COPY. CAN, serial and datagram providers state their boundaries, maximum commitments, errors and completion stages. CAN COPY confirms that software storage is reusable. A DMA path retains a private slot or borrowed ticket until matching final access. SPI exchange and RS485 direction changes retain their per-medium evidence. The product supplies clocks, buffer placement, interrupt fencing, reset and transceiver control.

System closes admission, drains, fences hardware and releases in order. Failure retains the current retirement boundary and associated storage. The provider identifies physical completion from its ticket. Only the final consumer reports actual use. [Lifecycle](../../specification/en/015-lifecycle.md) · [STM32 ports](../../../examples/platform/stm32/README.md)

## Admission and qualification

Compile board memory and timing claims with the deployment. CPU budget controls when the next item may start. Include target WCET, selection overhead, committed mailboxes and final-use response in the model. Release audit checks the baseline, ABIs, faults and soak and binds physical evidence to the deployed firmware. [Deployment compiler](../../guide/en/deployment.md) · [Qualification](../../qualification/en/README.md) · [中文](../sdk4.md)
