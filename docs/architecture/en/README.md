# System architecture

One executor owns each runtime. The runtime assembles the local kernel, reliable delivery and streams through static flows. Local nodes share the executor and retain their own application state, identities and transactions. Each deployment selects the routing, time and security capabilities it needs.

The optional SDK 4 System owns static activation, execution budgets, external readiness and phased retirement. The deployment compiler binds board, executor, links and flows into one evidence set. An optional trace ring records generations and communication evidence. [Execution and retirement](../../guide/en/system.md) · [Deployment compiler](../../guide/en/deployment.md)

![Four XLink responsibility planes and the optional runtime that composes Kernel and Messaging.](../planes.svg)

| Plane | State owner | Contract |
| --- | --- | --- |
| Data | Kernel owns local nodes, generations and delivery slots. Messaging owns transactions, history and credit. Network owns routes, groups and next-hop slots. | Each module advances admitted work under a budget. A cross-domain gateway settles its two transactions independently. |
| Control | Management validates and publishes authorization snapshots. Host tools produce static deployment manifests. | Discovery supplies candidates. The authorized scheduler or product publishes a complete validated configuration. |
| Assurance | Time owns clock mappings. Security owns associations and replay state. Assurance combines admission and final-use checks. | A flow that requires trusted provenance or timing uses a path that provides the corresponding evidence. |
| Platform | CAN, UART and UDP own their medium-specific transfer state. Ports own devices, OS descriptors and completion events. | Each binding preserves its frame, byte-stream or datagram boundary. Record handoff and admission calculations are independent of the medium. |

## Follow ownership along a flow

1. The application supplies the value and flow ID to the executor. The kernel copies local samples. Messaging retains admitted EVENT, RPC and stream work.
2. For a link transfer, Codec writes the record bytes. CAN schedules and reassembles at frame boundaries. UART recovers records from a delimited stream. UDP hands off one record per datagram.
3. Reassembly obtains a record at one hop. The endpoint issues reliable ACK or RESPONSE. The product checks age and authorization where a control sample takes effect.
4. After closing admission, the owner settles accepted work. The platform confirms final IRQ, DMA or driver access before the application reclaims storage.

![System closes admission, drains, fences and releases in reverse dependency order. BUSY retains the current boundary.](../retirement.svg)

[Component dependencies and ownership](../../reference/en/README.md) · [Wire and state contracts](../../specification/en/README.md) · [中文](../README.md)
