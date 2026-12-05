# M5 · Multi-hop routing, multicast and cross-domain RPC

Node N1 sends a configuration RPC on Classic CAN. Two routers offer the complete Canonical A envelope to successive CAN FD hops. The request reaching the service still names N1's original transaction. To reach a service in a different logical domain, the caller addresses an authorized gateway endpoint in its own domain. The gateway starts a new downstream transaction and retains the association between both legs. [Routing contract](004-addressing.md) · [C API](../../zh/api.md#api-network) · [中文](../m5-network.md)

![A same-domain RPC crosses Classic CAN and two CAN FD links. The allowance goes from 2 to 0 across two routers. A gateway connects two separate RPCs across domains.](../figures/m5-path.svg)

## Assemble same-domain routes

1. Assign the runtime a domain, its owned nodes and their current generations. Withdrawn nodes remain local addresses. The local endpoint decides admission. Unknown endpoints, obsolete generations and withdrawn nodes cannot fall back to the default route.
2. Bind each incoming CAN record to its interface, adjacent station and link generation. A flow matches the record type, traffic class, endpoint addresses and permitted ingress. Set its complete record limit, maximum queue residence and admitted forward and return paths. An undeclared source or path, or a record from a foreign domain, is refused.
3. Rank available candidates by exact node, narrower range and default route. Within equal specificity, lower cost wins and then lower stable route ID. Expired leases, closed links, the original adjacent station and outputs too small for the record are excluded. Sending to a different neighbour on the same interface requires shared-bus permission.
4. Reserve one COPY slot for each admitted concurrent record. On backpressure retain the bytes, selected egress and original deadline. When the egress closes, changes generation or expires, the owner settles that attempt against the original path. A later submission or a new attempt allowed by the message semantics can select another admitted path.

One owner installs and reads the static tables. A successful send callback means the next hop admitted a copy. Drivers report completion, endpoints report adoption and the originating RPC receives the business result through their separate contracts. Budget queues, proxy processing and clock uncertainty for the actual deployment and qualify each complete path. [Router API](../../../include/xlink/network/router.h) · [Multi-hop latency budget](010-qos.md) · [M4 completion](m4-delivery.md)

### Router writes only the hop envelope

The Canonical inspector checks the inner and outer CRCs, lengths and ordered extension boundaries. It then extracts the base addresses and identity. A router needs positive allowance to forward. A local destination can accept allowance zero. The router decrements the allowance once and recomputes the outer CRC. The intervening PDU stays byte-identical. An unknown critical extension can cross a same-domain router, and the final endpoint applies its own extension contract. A retry after a lost unicast reply can reach the service's replay history. [Canonical A encoding](007-canonical-encoding.md)

## Bound multicast storage

Canonical A uses `0xA7` for GROUP_SAMPLE and `0xA8` for best-effort GROUP_EVENT. The destination names a group, and the target generation is that group's deployment generation. Groups and unicast addresses occupy independent namespaces. Local group callbacks receive the group ID and the product selects the member's application handler. [Group encoding](007-canonical-encoding.md) · [Group directory contract](004-addressing.md)

A group flow declares permitted upstreams and static branches. Branches can name local members or outgoing links. Admission first reserves COPY slots for all eligible branches and a duplicate-history entry. Only then does it publish the work. The history key includes the source node, source generation, group, kind and message identity. SAMPLE also uses its flow scope. History is retained through the inclusive right endpoint, and deployment sizes it for the maximum old-record residence. A full table refuses new work while preserving previously admitted branches and history. Each branch has its own subsequent handoff and failure result. [Router contract tests](../../../tests/contract/test_router.c)

## Authorize a gateway operation

The upstream sends a REQUEST to the gateway endpoint in its own domain. After matching the installed upstream and downstream endpoints and their delivery bindings, the gateway asks the product to authorize that operation and supply its exclusive upstream deadline on the gateway clock. The two domains use distinct node state and identity allocators. The downstream operation receives a deadline that reserves time to return the upstream result.

```text
downstream deadline = min(now + downstream budget, upstream deadline − upstream reply reserve)
```

Each proxy operation owns one bounded association and result buffer. The gateway copies the downstream result into that association and later publishes it to upstream M4 history. Repeated upstream requests replay that cached result with the original upstream identities. During static assembly each upstream gateway endpoint has a positive rank. If the next target is also a gateway, its rank must strictly decrease. Participating gateways install the complete edge manifest, and configuration rejects loops and inconsistent ranks for one address. [Gateway API and outcomes](../../../include/xlink/network/gateway.h) · [Gateway contract tests](../../../tests/contract/test_gateway.c)

| Outcome code | Gateway result |
| --- | --- |
| `0xF0` / `0xF1` | Downstream timeout / downstream cancellation |
| `0xF2` / `0xF3` | Downstream unreachable / downstream delivery failure |
| `0xF4` / `0xF5` | Downstream result violates the proxy capacity or schema / the upstream reply reserve was reached |

The proxy relays application bytes and outcome codes admitted on both legs. Codes `0xF0` through `0xF5` are reserved for proxy outcomes. The product supplies the trusted deployment, cross-domain authorization and common schema. A service requiring continuous end-to-end identity needs a path that preserves that contract. M6 supplies security associations, credential validity checks and leased snapshots. [M6 assurance](m6-assurance.md) · [Trust boundaries](014-security-model.md)

## Build and verify

```sh
cmake -S . -B build/m5 -DXLINK_BUILD_EXAMPLES=ON -DXLINK_BUILD_TESTS=ON
cmake --build build/m5
./build/m5/examples/xlink_routed_rpc
./build/m5/examples/xlink_gateway_rpc
ctest --test-dir build/m5 --no-tests=error --output-on-failure
```

```text
hops=2->1->0 routers=2 calls=1 completions=1 result=42 replay=1
```

```text
domains=1->2 downstream_transactions=1 calls=1 completions=1 result=42
```

The routed example reaches the first router on Classic CAN and the service over two CAN FD links. The first router sees one busy handoff, and the origin loses one complete reply. Two forwards reduce allowance from 2 to 0 while the service runs once. The return path also crosses both routers. The gateway example proxies between two local mailbox links and replays the upstream result after losing its first reply. [Routed example](../../../examples/routing/main.c) · [Cross-domain example](../../../examples/routing/gateway/main.c)

On Linux, a test build can use three independent virtual CAN links for the same workload. Create and bring up `xlink-ci`, `xlink-mid` and `xlink-last`. The first link uses Classic CAN MTU 16, and the other two use CAN FD MTU 72. Pass the interface names to exchange frames across CAN_RAW sockets on each hop. The Linux `vcan` run reproduced the same hop trace and RPC outcome.

```sh
./build/m5/examples/xlink_routed_rpc xlink-ci xlink-mid xlink-last
```

An installed CMake consumer can select the routing core, CAN adapter or RPC gateway. A pure router uses the codec for routable fields. A gateway sends and receives records through product-supplied ports or local mailboxes. [Component dependencies](002-architecture.md)

```cmake
find_package(XLink 3 CONFIG REQUIRED COMPONENTS network_can gateway)
target_link_libraries(device PRIVATE xlink::network_can xlink::gateway)
```

The same owner drives routing and bindings. The CAN adapter takes the complete record reassembled by M3 RX and offers an independent copy to the next M3 TX lane. Before releasing storage, the product closes ingress, handles generation changes and drains all remaining driver accesses. [CAN adapter](../../../include/xlink/bindings/can/network.h) · [Stop and drain](015-lifecycle.md)

(m5-resources)=

## Target image resources

The router workload reserves two 51-byte COPY slots and one multicast history entry. It verifies retry of the same forwarding copy on a busy unicast egress and atomic admission of a local member and a remote branch for a group record. The gateway workload reserves one pending operation, one history entry and one association across two M4 legs. Requests and replies carry two application bytes each. It proves that an upstream retry replays the result of one downstream transaction. [Router workload](../../../tests/resources/network/router.c) · [Gateway workload](../../../tests/resources/network/gateway.c)

| Target and workload | Flash | Static SRAM | Observed stack | Remaining SRAM |
| --- | ---: | ---: | ---: | ---: |
| ATmega328P · router | 15,798 B | 523 B | 245 B | 1,280 B |
| ATmega328P · gateway | 21,498 B | 476 B | 481 B | 1,091 B |
| Cortex-M0 · router | 7,392 B | 304 B | 420 B | 15,660 B |
| Cortex-M0 · gateway | 9,079 B | 376 B | 696 B | 15,312 B |
| ATtiny85 · router | Exceeds by 6,524 B | — | — | — |
| ATtiny85 · gateway | Exceeds by 11,526 B | — | — | — |

These are optimized outputs from the reference toolchains. Remaining SRAM accounts for the static span and observed stack. The router workload combines only Network and Codec. The gateway workload drives bidirectional RPC through logical callbacks. The link maps check that neither workload pulls in a heap allocator, the M2 sampling kernel or the CAN driver. Both workloads also ran on the MSP430 simulator. [ATmega328P](../../../tests/resources/network/atmega328p.json) · [Cortex-M0](../../../tests/resources/network/cortex-m0.json) · [ATtiny85](../../../tests/resources/network/attiny85.json)

```sh
python3 tests/resources/network/measure.py all --output build/m5-network
```

The multi-hop example uses the production CAN scheduler, framing, reassembly and endpoints. The default driver supplies a controllable simulated link. The Linux test configuration can also exercise virtual CAN links in the kernel. Physical link latency, final driver access and the deepest nested interrupt stack enter M8 board qualification. [Measurement entry point and toolchains](../../../tests/resources/network/measure.py) · [Milestones](README.md)
