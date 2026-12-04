# M7 · Heterogeneous robot reference deployment

A leaf with 512 B of SRAM publishes a velocity sample. The controller applies the command and reports its resulting setpoint to Linux. The Linux host also writes a configuration value to another MCU and recovers the result when the first reply is lost. Both paths use the production SDK. Capturing the bytes at each handoff shows where a value, identity or route changes. [Four deployment requirements](001-requirements.md) · [中文](../m7-deployment.md)

![A leaf publishes a Compact velocity sample to the controller. The controller reports its own Canonical status through the Linux relay. The host exchanges an RPC request and response with the configuration MCU through the same relay.](../figures/m7-deployment.svg)

## Run on Linux

Use a C11 compiler, CMake 3.21 or newer and Python 3.10 or newer. From the repository root, build the examples and save the records in a separate output directory.

```sh
cmake -S . -B build/m7 -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/m7 --parallel 4
python3 examples/robot/run.py --build build/m7 --output build/m7-native
```

The default run prints these two lines, followed by the path to its `trace.json`.

```text
Linux adopted sequence 16909060: -100 mm/s, 45 mrad/s
Commissioning request, retry and matched response completed over loopback-udp
```

Use a new or empty output directory. Native mode builds each role as a host program. With `--emulated`, the three MCU roles run on simavr or QEMU and exchange the actual bytes from their driver mailboxes through files. Both modes use the Linux router, UDP sockets and RPC client. Each raw file contains a CAN data field or a complete Canonical record. [Deployment runner](../../../examples/robot/run.py) · [Node and endpoint table](../../../examples/robot/topology.h)

| Output | What to compare |
| --- | --- |
| `leaf.bin`, `status.bin`, `routed-status.bin` | The eight-byte input, the new status originated by the controller after adoption, and the host’s copy after one hop. |
| `request.bin`, `retry.bin` and their `routed-*.bin` counterparts | The retries preserve the original request identity. Compare each request’s end-to-end bytes separately from its hop envelope. |
| `reply.bin`, `routed-reply.bin`, `trace.json` | The server’s actual reply, the host’s copy, the operation results and the digests of the records exchanged in this run. |

## From eight bytes to the controller status

| Handoff | Value and ownership |
| --- | --- |
| Leaf to trusted link | Extended CAN ID `0x08000123` carries `04 03 02 01 85 ff 2d 00`. The fields are sequence `0x01020304`, linear velocity −123 mm/s and angular velocity +45 mrad/s. The static binding supplies the endpoints, schema and generations. |
| Controller adoption callback | The controller checks T2 source age at use. The reference application clamps linear velocity to ±100 mm/s and keeps angular velocity at +45 mrad/s. Its adopted four-byte value is `9c ff 2d 00`. |
| Controller to Linux | The controller originates a 51 B Canonical SAMPLE from node `0x0102`, endpoint `0x41`, to `0x0201/0x51`, generations 9 → 11. The relay reduces the hop limit from 2 to 1. The host can match the sequence and status to this adoption. |

The Compact binding supplies T2 evidence for this untimestamped sample. The age calculation starts with the trusted upper bound from sampling to the receive anchor and adds time spent waiting in the local queue. The upper age bound must be strictly below 5,000 µs at adoption. In the reference model, 300 µs of source processing, 200 µs of frame supply and 480 µs of channel service give an upper age of 980 µs at first reception. Delivery adds 400 µs and the adopting task adds 1,000 µs, for a bound of 2,380 µs. A separate trial withdraws the path after queueing and the controller refuses adoption. [Leaf publisher](../../../examples/robot/leaf/leaf.c) · [Controller adoption](../../../examples/robot/controller/controller.c) · [T2 evidence](013-time-model.md)

## Configure a remote endpoint and recover the reply

The configuration transaction runs in domain 1. Linux issues the request at `0x0201/0x51`, generation 11. The configuration MCU receives it at `0x0103/0x61`, generation 13. The response reverses the two endpoints. The 71 B request and 74 B response each carry a two-byte application value and each pass through one static route. The endpoints check identity and correlate the result with the transaction. [Linux client](../../../examples/robot/config/client.c) · [MCU server](../../../examples/robot/config/server.c) · [Reliable RPC](m4-delivery.md)

1. The Linux client keeps one pending slot live in the same process. The request carries an absolute limit of 1,200, encoded as little-endian u16 `b0 04`. The ATmega644P server reserves one history entry for the result.
2. After applying the configuration, the server drops its first reply. Within the retention period, a different request encounters full history and the first result remains available.
3. A retry carries the same request identity. The server replays its cached answer. Linux completes the original transaction with that answer. The server side-effect count and the client completion count must both be one.

This deployment pretrusts loopback or controlled virtual-bus adjacencies and authorizes the three directions in a static table. M6 provides security associations, independent cryptographic counters and endpoint policy checks for deployments that require verification across an untrusted network. [Security contracts and protected paths](m6-assurance.md)

The RPC uses explicit owner-clock inputs. The client issues the first and retry copies at 0 and 10,000 µs. The server enters M4 at 8,500 and 18,500 µs. The client matches the reply at 27,000 µs, before its 30,000 µs operation deadline. For each copied handoff, the peer executor has a scheduled ingress slot 8,500 µs later. This is a software dispatch time. The bytes must be ready for that slot.

## Switch the device-side link

The same relay handles the configuration request, retry, response and controller status. The host side uses IPv4 loopback UDP. The device-side primary and alternate use distinct ports. With the first request queued, the test injects a primary-down notification, drains and closes the primary UDP sockets. An unknown driver queue bound prevents the first alternate-path admission. The relay opens generation 2 once the complete leg passes its resource and timing checks. The sender still holds the first request and offers it again within its original deadline. This copy reaches the service on the alternate. Later, the first **reply** is lost and the M4 client retries that transaction for its result. The observation points are the software link notification, next-hop outcomes and client completion callback. [Relay implementation](../../../examples/robot/relay)

The default alternate also uses loopback UDP. With `--vcan`, the alternate is Linux Classic CAN. The M3 binding uses four of each frame’s eight data bytes for segment control and up to four for the record. The receiving side reassembles and checks the complete record. The command below runs inside a temporary network namespace and requires Linux with vcan, `iproute2` and `util-linux`. It drops the setup privileges before running the reference roles.

```sh
sudo modprobe vcan
sudo unshare --net sh -ec '
  ip link set lo up
  ip link add xl-m7 type vcan
  ip link set xl-m7 mtu 16 up
  exec setpriv --reuid="$SUDO_UID" --regid="$SUDO_GID" --init-groups sh -ec "
    python3 examples/robot/run.py --build build/m7 --vcan xl-m7 --output build/m7-vcan
    python3 tests/integration/deployment/evidence.py build/m7-vcan --link xl-m7
  "
'
```

The relay budgets the alternate for records up to 96 B. The model assumes one committed unit ahead, no other interfering traffic and 400 µs for processing and scheduling. At 100 µs per UDP record the device segment has a 600 µs bound. At 160 µs per Classic CAN frame a 96 B record takes 24 frames, giving a device-segment bound of 8,080 µs. The model allows another 400 µs for host-side delivery and the cutover handoff.

Each device segment has a 10,000 µs deadline. The combined data-ready bounds of 1,000 µs for UDP and 8,480 µs for CAN each fit the scheduled peer ingress at 8,500 µs. That slot in turn precedes M4’s exclusive per-leg expiry at 9,000 µs. The CAN route has 20 µs of margin before the slot. A known bound of 8,501 µs misses the slot and keeps the alternate closed even though 8,501 is below the lease expiry. An unknown FIFO also keeps the path closed. The virtual bus carries 68 Classic CAN frames in this run, comprising 18 for the request, 18 for its transaction retry, 19 for the response and 13 for the status. On a freshly created interface the verifier compares the Linux TX and RX packet counters with that independent total and saves them in `can-counters.json`. A separate 2 s Linux socket timeout ends a stalled test. [Single-hop budget and assumptions](010-qos.md)

## Observe fault handling

| Injected condition | Acceptance result |
| --- | --- |
| The leaf lacks evidence that the previous binding was drained, then the driver reports busy | Admission stays closed until the rebind conditions hold. A busy offer retains the sequence and payload. The mailbox owns an eight-byte copy after success. |
| Background slots fill or one local controller node is removed | The diagnostic node `0x0105` returns busy from its full slot. After it stops, drains and unbinds, sibling `0x0104` still receives the control feedback from its own slot. The modeled CAN mailbox admits the feedback frame `0x04000124` between two background segments. |
| Driver FIFO depth is unknown or a queued sample reaches the age limit | The unknown bound prevents timing admission. An upper source age of exactly 5,000 µs prevents adoption. |
| The relay loses its primary route while a copy is queued | The old generation's work fails on its original path. The alternate is admitted after resource and deadline checks. A retried record re-enters admission. |
| The configuration was applied and the client missed the first reply | The server retains the transaction identity and result. The retry receives the same result after a single application call. |

(m7-resources)=

## Reproduce the firmware measurements

Install AVR GCC, AVR libc, simavr and its development headers, Arm bare-metal GCC, Newlib, QEMU Arm, Ninja and pkg-config. On Linux the following command executes two AVR images and one Cortex-M0 image and checks the result with the Linux client. Each target directory holds the ELF, link map and measurements. [Linux CI environment](../../../.github/workflows/ci.yml)

```sh
python3 examples/robot/run.py --build build/m7 --emulated --output build/m7-cpu
python3 tests/integration/deployment/evidence.py build/m7-cpu
```

| Firmware and available SRAM | Flash | Static SRAM | Observed stack | Remaining SRAM |
| --- | ---: | ---: | ---: | ---: |
| ATtiny85 leaf · 512 B | 1,632 B | 45 B | 119 B | 348 B |
| ATmega644P configuration service · 4,096 B | 17,446 B | 310 B | 657 B | 3,129 B |
| Cortex-M0 controller · 16,384 B | 15,188 B | 0 B | 1,544 B | 14,840 B |

Download the reference JSON for each target to see the compiler, linked extents and stack observations. [ATtiny85 data](../../../tests/integration/deployment/leaf/reference.json) · [ATmega644P data](../../../tests/integration/deployment/config/reference.json) · [Cortex-M0 data](../../../tests/integration/deployment/controller/reference.json)

This reference build used AVR GCC 7.3, Arm GNU 14.3 and `-Os` with LTO disabled. The AVR simulator exports the sender’s bytes from its SRAM mailbox after a successful run. The ATmega644P build embeds the request and retry from this routing run as firmware inputs. The Cortex-M0 firmware reads the leaf’s bytes at runtime through semihosting and writes its own status. The output directory records the tools and stack observations in `leaf/leaf.json`, `config/config.json` and `controller/controller.json`. [Leaf measurement](../../../tests/integration/deployment/leaf/run.py) · [Configuration measurement](../../../tests/integration/deployment/config/run.py) · [Controller measurement](../../../tests/integration/deployment/controller/run.py)

The leaf has 220 B left after its modeled 128 B application reserve, including the 144 B margin. The configuration service has 1,593 B left after its modeled 1,536 B application reserve, including the 512 B margin. The Cortex-M0 owner keeps runtime state and test buffers on its stack, which accounts for the 0 B static row and forms part of the observed stack figure. That target has 8,696 B left after its modeled 6,144 B application reserve, including the 3,072 B margin.

Configure the FreeRTOS POSIX or Zephyr native_sim example with `-DXLINK_DEMO_ROBOT=ON`. A producer task or a timer respectively posts the eight-byte copy to the owner, which executes the same controller. The runs print `FreeRTOS reference controller PASS` and `Zephyr reference controller PASS`. The Cortex-M0 figures above come from the bare-metal image. Add the kernel and task stacks when budgeting an RTOS deployment. [FreeRTOS example](../../../examples/multi_node/freertos) · [Zephyr example](../../../examples/multi_node/zephyr)

The linked image gives the Flash extent and static SRAM. The stack figure is the deepest point observed while running the firmware. Application storage must fit in the SRAM left after static storage and the observed stack. Linux UDP submissions, virtual CAN frame exchanges and simulated CPU execution establish software behavior. The CI artifact `reference-robot` contains the trace, raw bytes, ELFs, maps and budgets for that run. M8 measures product bus load, driver queue depth, nested IRQ and DMA behavior, clock error, physical link-loss detection and actuator response on the bench. [Resource contract](011-resource-model.md) · [Control and safety boundary](014-security-model.md)
