# SDK 5 candidate evidence

## Reproduce the SDK bundle

The candidate packager requires a Linux C11 and C++17 toolchain, the full
profile's OpenSSL 3 development library and the locked compiler tools. Run it
from a checkout containing the exact candidate commit.

```sh
python3 -m pip install --require-hashes -r dependencies/python-tools-linux-cp312.txt
revision=$(git rev-parse HEAD)
python3 tests/qualification/fabric_release.py build --revision "$revision" --output build/sdk5-package
python3 tests/qualification/fabric_release.py verify build/sdk5-package --revision "$revision"
```

The two builds use separate extracted source, build and install roots. The
packager compares the file inventory and the exact bytes of both SDK archives.
The installed SDK, format-3 deployment, scenario-specific endurance executables
and separate fault fixture ship in `xlink-sdk.tar.gz`. Source ships in
`xlink-source.tar.gz`. Build logs
and the CTest report are separate. Their wall time and runner paths vary.
The rebuild report records the actual host, tool scope and archive hashes.
To show reproducibility across runners, repeat on a second isolated runner
using the same locked tools and compare both archive hashes.

## Endurance

Use the exact package executable and deployment for each scenario on a Linux
host that can remain active for 72 hours.

```sh
mkdir -p build/sdk5-unpacked
tar -xzf build/sdk5-package/xlink-sdk.tar.gz -C build/sdk5-unpacked
for scenario in primary backup; do
  python3 tests/qualification/soak.py run --workload deployed --scenario "$scenario" \
    --campaign "build/sdk5-unpacked/qualification/deployed/$scenario" \
    --deployment build/sdk5-unpacked/deployment/manifest.json \
    --revision "$revision" --output "build/sdk5-soak/$scenario"
done
python3 tests/qualification/fabric_release.py verify build/sdk5-package \
  --soak build/sdk5-soak/primary --soak build/sdk5-soak/backup \
  --require-soak --output build/sdk5-soak-audit.json
```

The runner checks the full deployment, the process ELF, generated role
generations and observed paths. The journal records monotonic and boot time,
per-Flow outcomes, CPU, resident memory and open file descriptors. Full
sampling windows require at least 95% of the declared release rate. Each
scenario needs 259200 consecutive seconds. Unsealed journals and smoke
runs leave the duration gate pending. The fixed fault workload provides
separate fault-path evidence.

The reference program links the installed SDK and runs two generated roles.
Unix datagrams carry actual codec records over the selected primary or
backup links. Counters measure application consumption, invocation and
transaction completion. This qualifies the host software assembly.
Physical link, IRQ, DMA, target scheduling and power evidence follow the
bench contract.

Use `build --workload-source <candidate-source-directory>` to supply a
Linux observer for a product deployment. The source must build
`xlink_deployed_worker`, which takes the compiled manifest and scenario
as positional arguments. Its initial JSON line reports `system_ir_sha256`,
`scenario`, role generations in `roles`, and link IDs per decimal Flow ID
in `paths`. On each stdin `step` it emits a JSON map of cumulative
business outcomes keyed by the same Flow IDs. It stops on `stop`.
The observer derives its metadata and progress from the running deployment.
An unimplemented observer leaves that deployment endurance gate blocked.

## Physical board evidence

Use the installed product firmware, release ELF and link maps, a pair of
supported MCU families, CAN transceivers, a separately instrumented UART DMA
link, a controllable power supply and a common calibrated capture clock. The
reference setup uses STM32F407 Discovery and NUCLEO-G474RE. Compile the exact
format-3 product deployment with the measured board and Flow limits. The
software reference deployment supplies host contracts. Its results apply to
that host model.

```sh
python3 tests/hil/qualify.py --self-test
python3 tests/qualification/test_fabric_hil.py
python3 tests/qualification/fabric_release.py build --revision "$revision" \
    --deployment-source tests/hil/reference/deployment_fabric.yaml \
    --output build/sdk5-board-package
mkdir -p build/sdk5-board-unpacked
tar -xzf build/sdk5-board-package/xlink-sdk.tar.gz -C build/sdk5-board-unpacked
python3 tests/hil/acquire.py init --deployment build/sdk5-board-unpacked/deployment \
  --revision "$revision" --scenarios tests/hil/reference/scenarios.json \
  --output build/sdk5-lab
```

Complete `settings.json` from the generated template. Record board identities,
ELF and link map, post-flash readback, observed boot identity, build
provenance, raw waveforms, calibration, event projections and measured
resource watermarks. An independent reviewer signs the acquisition and
capture identity under a release-authorized key. [Bench contract](../../../tests/hil/README.md)

```sh
python3 tests/hil/acquire.py seal --lab build/sdk5-lab --settings build/sdk5-lab/settings.json
python3 tests/hil/qualify.py build/sdk5-lab/manifest.json --evidence build/sdk5-lab \
  --independent-review review.json --review-signature review.sig --review-public-key trusted-reviewer.pem \
  --output build/sdk5-hil-audit.json
python3 tests/qualification/fabric_release.py verify build/sdk5-board-package --revision "$revision" \
  --soak build/board-soak/primary --soak build/board-soak/uart_standby \
  --hil-manifest build/sdk5-lab/manifest.json --hil-evidence build/sdk5-lab \
  --hil-review review.json --hil-review-signature review.sig --hil-review-public-key trusted-reviewer.pem \
  --require-product --output build/sdk5-product-audit.json
```

Ordinary bundle verification reports `package-verified`. With
`--require-product`, the bundle, native suite, every scenario's endurance
and independently reviewed physical evidence must pass. Pending gates yield
`product-pending` and exit status 2. All gates must pass for
`product-qualified`.

### Limited Jiaoyang F407 verification

The December 12, 2026 bench check identified the Cortex-M4 over SWD,
enumerated the CH340 host port and built the probe image for DMA-accessible
SRAM1. The device reported 1 MiB of internal Flash. The debugger warned of
suspected unsupported probe hardware during Flash readback, and the run
stopped before loading SRAM. Physical UART DMA echo, shutdown and the
before-and-after Flash comparison remain outstanding. Dual-board HIL and
board-deployment endurance require their respective evidence.
[Reproduction](../../../examples/platform/stm32/README.md) · [Limited verification record](../../../tests/hil/evidence/sdk5-jiaoyang-limited.json)

[中文](../sdk5.md)

## Delivery scope and evidence

The SDK 4 baseline is `122d8c5a4cf34b08b94a1e25b4c244529e93dc8f`,
merged by PR #19. The baseline passed 61 native and 7 Micro tests. The candidate
CMake package targets 5.0.0. The rebuild report records the exact candidate
commit and package hashes.

| Work | Implementation and verification | Evidence scope |
| --- | --- | --- |
| M1–M2 Objects, System IR and format 3 | [Specification](../../specification/en/distributed-system-fabric.md) · [Compiler contract](../../../tests/integration/generator/fabric.py) | Primary, backup and Micro assemblies, schema compatibility, ABI compilation and reproducible artifacts |
| M3 Execution domains and shared storage | [IPC API](../../../include/xlink/fabric/ipc.h) · [Pool model](../../../tests/model/fabric_pool.py) | FIFO, latest value, generation, final access and 8,000 threaded COPY operations |
| M4–M5 Admission and recovery | [Verifier](../../../tools/config/verify_deployment.py) · [Lifecycle contract](../../../tests/contract/test_fabric_lifecycle.c) | Resource, feedback and conditional timing limits, common failures, preserved expiry and fenced generations |
| M6 Durable configuration | [Configuration contract](../../../tests/contract/test_fabric_configuration.c) · [Protected UDP reference](../../../examples/fabric/control.c) | Real local UDP and file journals, lost replies, partial installation, restart and revocation contracts |
| M7 Trace and Studio | [Acquisition contract](../../../tools/diagnostics/fabric-trace.md) | C export, producer roles, causal ordering, time intervals, overflow and deployment binding |
| M8 Reference system | [Reference runner](../../../examples/fabric/run.py) | Generated host roles, protected control, UART and IPC faults, and native and emulated robot reference |
| M9–M10 Verification and packaging | [Rebuild verifier](../../../tests/qualification/fabric_release.py) | Exact source and installable SDK bundles, deployment checks, and separate continuous and physical gates |

### Resources and timing

Thirteen affected AVR and Cortex-M0 baseline ledgers were rebuilt and rerun
with matching toolchains. Flash, static RAM, observed stack and link closure
matched field by field. The existing Micro Compact publisher keeps its
component closure. The Fabric workload adds IPC, pool and Flow lifecycle
operations. Stack figures are observations in processor simulation.

| Target | Flash | Static RAM | Observed stack |
| --- | ---: | ---: | ---: |
| Cortex-M0 | 6,712 B | 350 B | 416 B |
| ATmega644P | 14,170 B | 672 B | 293 B |

The reference primary and backup plans report 1,900 µs for `display_speed`
against a 5,000 µs deadline and maximum source age, subject to the declared
load, driver, scheduling and clock assumptions. The
[target workload](../../../tests/resources/fabric/measure.py) reproduces
linking, simulation and observed stack use.

### Independent review

- A burst allowance concealed a sustained token replenishment deficit in the
  baseline. The compiler now checks steady-state service against token refill
  and tests the failing case through the production entry point.
- The format 3 compiler admitted a 5,000 µs Flow with 4,000 µs source jitter
  without including that jitter in its upper bound. The corrected report
  accounts for the term, the independent verifier recomputes it and the
  original over-deadline deployment is rejected.
- A participant could cross an authorization expiry while storing a decision.
  The participant now samples its clock again and checks authority before
  activation and successful acknowledgement. A regression checks that
  recovery can complete the same committed plan after authority is renewed.
- Software fault injection and finite state exploration have their own bounds.
  Physical shared memory, DMA, clocks and power-loss behavior require
  product measurements.

### Qualification scope

The 72-hour gate requires a sealed run of the packaged candidate. The
physical gate requires the specified boards, links and measurement equipment.
Studio consumers use the versioned SDK contract. The reference runner
provides composition evidence for its software paths. Cross-board
installation, primary/backup switching and timing in the specified product
depend on system acceptance.

Future adaptive deployment, resilient Fabric and platform ecosystem work
in SDK 6–8 will use evidence from actual SDK 5 deployments.

The board example budgets 2,376 µs on primary CAN and 4,650 µs on standby
UART. Both Cortex-M4 roles compile for each assembly. The links share the
signal reference and boards. The UART model assumes 8N1, at least 4.8 Mbaud
and the admitted RPC traffic. Keep the gate closed during a common failure
or while final access remains uncertain.

A process interrupted while creating a POSIX queue can leave an incomplete
name. Deployments using Linux IPC allocate a fresh name for each boot
incarnation and publish it after initialization. Removal of an old object
requires confirmed deployment ownership. A failed execution clock can leave
storage fenced pending platform last-access evidence.
