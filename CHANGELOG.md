# Changelog

## 4.0.0

System Runtime adds static activation, service and CPU budgets, isolated application tasks and an explicit shutdown fence. STM32 CAN and UART DMA reference ports, Linux epoll and shared memory, SPI and RS485 extend the selected platform capabilities. Link recovery uses generation-bound admission. Diagnostics exposes bounded metadata and a versioned trace exchange.

Deployment manifests use format 2 with timing, resource, topology and hardware qualification artifacts from one model. The release gate verifies software and records the outstanding product evidence. [System decisions](docs/adr/en/sdk4.md) · [Deployment compiler](docs/guide/en/deployment.md) · [Qualification](docs/qualification/en/sdk4.md)

## 3.0.0

One component registry generates build targets and installed dependency closure. Five build profiles and a static application runtime simplify assembly. CAN frame mapping, scheduling and channel adapters now live with the CAN binding. UART stream framing and UDP datagrams use medium-independent record handoff and have nonblocking Linux providers. Canonical and Compact bytes retain their executable wire contracts.

Host tools generate static C, payload codecs, deployment and resource manifests, and a CAN project for XLink Studio. The handbook follows guide, architecture, specification, reference and qualification topics. Product bench measurement remains pending. [Component reference](docs/reference/en/README.md) · [Configuration guide](docs/guide/en/configuration.md) · [Qualification](docs/qualification/en/README.md)

## 2.4.0

M7 delivers a runnable heterogeneous deployment with a 512 B Compact publisher, a multi-node controller, a 4 KiB configuration server and a Linux host and relay. The application follows a sample through adoption and status reporting, admits a standby route after a primary-link failure, and completes an RPC after losing its first reply. The deployment runner exchanges the actual records with Linux roles or simulated firmware and exports the trace and target measurements. [M7 deployment](docs/specification/en/m7-deployment.md)

## 2.3.0

M6 adds bounded clock mapping, source-age evidence, D1/D2 security envelopes, directional nonce and replay state, and authorization snapshots. D2 permits opaque unicast forwarding with the authenticated body intact. The optional Linux security port uses OpenSSL 3 and a file-backed durable counter. [M6 contracts and evidence](docs/specification/en/m6-assurance.md)

## 2.2.0

M5 adds same-domain static routing with bounded forwarding queues, multicast distribution with duplicate suppression, and authorized RPC proxying across domains. `xlink::network` depends on the codec. `xlink::network_can` connects the router to raw CAN transfer, and `xlink::gateway` runs on the existing Messaging engines. Canonical A adds group SAMPLE and best-effort group EVENT types. [M5 implementation and evidence](docs/specification/en/m5-network.md)

## 2.1.0

M4 adds reliable EVENT delivery, bounded RPC retry and result replay, and stop-and-wait streams with absolute byte credit. `xlink::messaging` supplies the endpoint state machines and local copying mailbox. `xlink::messaging_can` attaches the same endpoints to single-hop CAN. Canonical A gains EVENT, ACK, STREAM and application response outcomes. Rebuild C consumers against the new headers. The public record grows from 57 to 58 bytes on AVR and the M1 wire vectors still compare byte for byte. [M4 guide](docs/specification/en/m4-delivery.md)

## 2.0.0

XLink Next is the default SDK. Installed CMake components are `kernel`, `codec`, `transport`, `endpoint` and the Linux `socketcan_transport` port. Public headers are grouped by responsibility. Same-chip delivery and single-hop CAN use the M2 and M3 contracts. Canonical A and Compact keep their M1 byte representations.

The Rust binding consumes the Compact C codec. The handbook and first-run examples cover the shipped components. Historical firmware and compatibility tools are available from the previous integrated tree. [Architecture and milestones](docs/specification/en/README.md) · [Previous integrated tree](https://github.com/X-Gen-Lab/xgen-link/tree/60d20e55f128695ca25a5b47bcb42e168e936283)

## 1.0.0

Wire v1 provided the shared runtime, routed RPC, device services and host tooling used for the M0 comparison. [Reference deployment](https://github.com/X-Gen-Lab/xgen-link/tree/4e8576f467bdc73e6e266ad009e8689cc4cbcac7)
