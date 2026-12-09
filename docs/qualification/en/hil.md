# M8 board qualification

Product acceptance awaits physical bench captures. Reproduce SDK, simulated firmware and Linux vcan results with the [robot reference deployment](../../specification/en/m7-deployment.md).

## Bench inputs

Identify the board, firmware digest, peripherals, links, flows and allowed workload. Use a traceable time base for measurements. Establish deadlines and recovery thresholds for the product paths under test.

The SDK 4 reference bench pairs an STM32F407 Discovery and a Nucleo STM32G474RE. Connect CAN transceivers on both boards and run Classic CAN for their shared mode. Instrument UART DMA for shutdown and last-access capture. An AVR leaf on this bench needs an external CAN controller and transceiver. CAN FD measurement uses FD-capable peers. [Board facts](../../../tests/hil/reference/boards.yaml) · [Reference scenarios](../../../tests/hil/reference/scenarios.json)

| Gate | Evidence to retain |
| --- | --- |
| Sample adoption | Source, mailbox, physical link, endpoint and adoption observations for the same sample, with a recomputable time bound. |
| Path failover | Primary fault, expired work rejected, fallback readmitted and one RPC completion. |
| Target memory | Release ELF, link map, application reserve and stack and mailbox peaks under concurrency. |
| Last access | IRQ, DMA or driver completion and ordering of last loan access and release. |
| Power-loss recovery | Where the product supports it, storage writes, power interruption and resumed counters or operation state. |
| CAN bus-off and reboot | Physical fault, driver isolation, mailbox retirement, admission of a new generation and rejection of retired completion. |
| Sustained background pressure | Bus busy time in contiguous windows, refused background work and adoption for the corresponding control samples. |

Start with the 5 ms source-age contract, standby CAN handoff and leaf stack allowance from M7. Driver, scheduler and clock changes require readmission for affected flows. [M7 model and evidence](../../specification/en/m7-deployment.md) · [Lifecycle contract](../../specification/en/015-lifecycle.md)

## Verify and archive

The acquisition tool freezes the compiled deployment and generates lab settings. Fill in the board identities, firmware build and physical setup, then add raw waveforms and project the events onto the calibrated clock. Evidence through SHA-256 binds the compiled plan, toolchain, capture, ELF, map and resource report. The self-test records fixture evidence.

```sh
python3 tests/hil/qualify.py --self-test
python3 tools/config/xlink_config.py tests/hil/reference/deployment.yaml --output build/bench
python3 tests/hil/acquire.py init --deployment build/bench --revision "$(git rev-parse HEAD)" \
  --scenarios tests/hil/reference/scenarios.json --output lab
python3 tests/hil/acquire.py seal --lab lab --settings lab/settings.json
python3 tests/hil/qualify.py lab/manifest.json --evidence lab --output build/hil-report.json
```

The software endurance gate uses 72 hours of continuous `soak.py` progress. It saves process identity, monotonic and boot times, work counters, resident memory and descriptors for `release.py` to verify. Shorter runs produce `smoke` evidence. The audit reports separate software, duration and board qualification results. [Endurance and release commands](../../../tests/hil/README.md#verify-software-endurance-and-release-evidence)

[Capture and manifest format](../../../tests/hil/README.md) · [Qualification requirements](../../specification/en/001-requirements.md) · [中文](../hil.md)
