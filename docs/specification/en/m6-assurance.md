# M6 · Trusted time, security associations and configuration

A source node generates a velocity sample, which reaches the endpoint through a router. The destination verifies the sender, estimates source age with a clock map and applies the current delivery policy. Admission and adoption each check authority and age. The portable modules use caller-owned state and buffers and can be selected separately. [Module boundaries](002-architecture.md) · [Message semantics](005-message-semantics.md) · [中文](../m6-assurance.md)

![Sealing at the source, forwarding by hop, verification and adoption](../figures/m6-assurance.svg)

## Two lifetimes of one record

1. The sending direction binds the actual key's stable namespace, a nonce prefix and a security association. It durably reserves a range before taking one counter and calling the cryptographic provider. A send failure or cancellation still consumes the counter. A reliable retry retains the original message identity and seals with a fresh counter.
2. A D2 record traverses an installed trusted route with the same association, counter, visible header, ciphertext and tag. The router decrements the hop byte and recomputes the outer CRC. The endpoint checks the configured identities, both generations and the protection scope. It updates the replay window after the tag and binding pass verification.
3. The receive owner computes a conservative age interval from the authenticated source stamp and local observation. The policy checks authority and credential lifetime. The application copies or independently owns queued data. At adoption it rechecks the same identity and stamp against the current policy and age limit. Revocation or expiry can block a queued operation. [Encoding](007-canonical-encoding.md) · [Security model](014-security-model.md) · [Time model](013-time-model.md)

| Record | Complete envelope with 4 B SAMPLE | Admission condition |
| --- | ---: | --- |
| Trusted clear Canonical A | 51 B | The product statically admits the link and producer. |
| D1 hop protection | 80 B | The neighbor terminates the association. The hop byte is authenticated. |
| D2 end-to-end protection | 80 B | The endpoint verifies the direction. The router decrements the hop byte within its configured trust boundary. |
| D2 with source time | 94 B | The destination checks the epoch in the bound clock domain and computes conservative age. |

D1 and D2 use ChaCha20-Poly1305 with the nonce `prefix:u32 LE || counter:u64 LE`. The security descriptor and visible Canonical header enter the associated data. D1 adds the hop byte. The payload and inner CRC are encrypted. The tag is 16 B. Routing metadata and the association number remain visible. An M6 route that requires end-to-end protection rejects clear and Compact records. M6 protected routing covers unicast. [Protected encoding](007-canonical-encoding.md) · [Router deployment](m5-network.md)

## From clock evidence to an adoption window

Four timestamps relate source and destination monotonic clocks as an offset interval. A tighter directional bound needs independent delay evidence. Quantization and relative drift come from the deployment, and holdover grows uncertainty at the declared rate. Epoch mismatch, clock regression, holdover expiry or unrepresentable conversions close the affected admission.

| Capability | Evidence computed by M6 |
| --- | --- |
| T1 | Convert a narrow counter delta if the true interval between observations is proved to be below half range. |
| T2 | Add the certified sample-to-anchor bound and the conservative elapsed time after that anchor. |
| T3 | Use a clock map and authenticated source stamp to check age and credential validity. |
| T4 | Compute usable reservation time under declared mapping error and gate and driver jitter. |

The capture `[10000,12800,12820,11020]` µs gives a round-trip offset interval of `[1800,2800]` µs. Independent forward delay `[700,900]` µs and reverse delay `[100,300]` µs narrow it to `[1900,2100]` µs. Destination reading 26,850 µs and source stamp 20,000 µs then give an age of `[4750,4950]` µs, strictly within a 5,000 µs lifetime. The product owns adoption, gate timing and safety actions. [Time algorithms and precision](013-time-model.md) · [Rate and slot admission](010-qos.md)

## Who can change configuration

The data plane reads complete installed plans. The control plane verifies the publisher, version and lease, then checks identity conflicts, addresses, Flows, schemas, paths and capacity. A product callback supplies evidence for the actual routes, cryptographic associations and resource limits. A successful update publishes one snapshot. Validation or durable confirmation failure leaves the last complete snapshot usable through its own lease.

Discovery produces bounded candidate observations. The product verifies nodes independently, grants permission and installs the authorized snapshot. Explicitly configured static Flows retain their own preadmitted policy when the manager is absent. An expired managed lease closes that policy. Products that preserve update ordering across restart supply a trusted recovery bound or monotonic storage. [Control-plane boundaries](002-architecture.md) · [Deployment decisions](../../adr/en/README.md)

## Reproduce counter recovery on Linux

Enable `XLINK_BUILD_SECURITY_LINUX` for OpenSSL 3 ChaCha20-Poly1305 and the Linux file counter store. The product supplies an open, trusted private directory and explicitly provisions state for the actual key and prefix. An inter-process lock protects each update. The provider syncs a staging file, atomically replaces the original and syncs the directory. The confirmed bound is independent of the business association number. A restarted sender resumes from that bound and abandons unused counters from its previous lease.

The receive direction starts closed. The product supplies a trusted floor that excludes old ciphertext or activates a new association in an independent key domain. Verify locking, atomic replacement and durable synchronization on the chosen file system. Product recovery excludes retired storage snapshots. The checksum detects structural corruption. Release provider state and key material after its final access. [Linux provider](../../../include/xlink/ports/linux/security.h) · [Rotation and drain](015-lifecycle.md)

```sh
cmake -S . -B build/m6 -DXLINK_BUILD_SECURITY_LINUX=ON -DXLINK_BUILD_EXAMPLES=ON -DXLINK_BUILD_TESTS=ON
cmake --build build/m6
./build/m6/examples/xlink_trusted_sample
ctest --test-dir build/m6 --no-tests=error --output-on-failure
```

```text
sample adopted=1 replay_rejected=1 expired=1 revoked=1 resumed_counter=8
```

The example seals a four-byte SAMPLE into a 94 B D2 envelope. The router decrements the hop count from 1 to 0. The first sample reaches adoption and its replay is refused. A sample with a valid tag reaches the exclusive 5,000 µs age limit and is rejected. A later sample queues successfully, then revocation prevents a second application callback. Counter recovery reopens the persistent file and resumes at 8. The example uses two preprovisioned management snapshots and an in-memory policy watermark. The nonce counter uses real file recovery. [Example source](../../../examples/trusted_sample/main.c)

```cmake
find_package(XLink 2.3 CONFIG REQUIRED COMPONENTS assurance security_linux)
target_link_libraries(device PRIVATE xlink::assurance xlink::security_linux)
```

(m6-resources)=

## Target firmware resources

The policy workload exercises four-timestamp T3 mapping, strict age and credential boundaries and two managed snapshot installations with revocation. The protected-admission workload combines D2 encoding, sessions, management, time and one queued adoption. It reserves 51 B for the clear record, 94 B for the protected envelope, 65 B for opening and 4 B for the application sample. [Policy fixture](../../../tests/integration/assurance/policy.c) · [Protected admission fixture](../../../tests/integration/assurance/protected.c)

| Target and workload | Flash | Static SRAM | Observed stack | Remaining SRAM |
| --- | ---: | ---: | ---: | ---: |
| ATmega328P · time and policy | 13,104 B | 468 B | 327 B | 1,253 B |
| ATmega328P · protected admission | 29,976 B | 967 B | 767 B | 314 B |
| Cortex-M0 · time and policy | 5,728 B | 112 B | 416 B | 15,856 B |
| Cortex-M0 · protected admission | 12,880 B | 534 B | 1,016 B | 14,834 B |
| ATtiny85 · time and policy | Exceeds by 3,456 B | — | — | — |
| ATtiny85 · protected admission | Exceeds by 18,910 B | — | — | — |

Remaining SRAM subtracts static data and the observed stack. Both workloads execute in the MSP430 simulator. The MCU images use fixture providers to exercise the cryptographic, authorization and storage boundaries and a RAM lease for protected admission. The table measures portable modules and buffers. Budget product cryptography, durable storage, application and interrupts separately. OpenSSL and file persistence run in the Linux qualification above. [ATmega328P](../../../tests/integration/assurance/atmega328p.json) · [Cortex-M0](../../../tests/integration/assurance/cortex-m0.json) · [ATtiny85](../../../tests/integration/assurance/attiny85.json)

```sh
python3 tests/integration/assurance/measure.py all --output build/m6-assurance
```

`all` needs the AVR, Arm and MSP430 cross toolchains and simulators. [Measurement entry point](../../../tests/integration/assurance/measure.py)

M7's robot reference deployment uses trusted static bindings and T2 residence evidence. M8 measures clock error and physical delays and tests board-level persistence and the final access by cryptographic drivers and DMA. [M7 deployment](m7-deployment.md) · [Milestones](README.md) · [Public C API](../../zh/api.md#api-assurance)
