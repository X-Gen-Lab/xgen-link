# M8 board qualification

Product acceptance awaits physical bench captures. Reproduce SDK, simulated firmware and Linux vcan results with the [robot reference deployment](../../specification/en/m7-deployment.md).

## Bench inputs

Identify the board, firmware digest, peripherals, links, flows and allowed workload. Use a traceable time base for measurements. Establish deadlines and recovery thresholds for the product paths under test.

| Gate | Evidence to retain |
| --- | --- |
| Sample adoption | Source, mailbox, physical link, endpoint and adoption observations for the same sample, with a recomputable time bound. |
| Path failover | Primary fault, expired work rejected, fallback readmitted and one RPC completion. |
| Target memory | Release ELF, link map, application reserve and stack and mailbox peaks under concurrency. |
| Last access | IRQ, DMA or driver completion and ordering of last loan access and release. |
| Power-loss recovery | Where the product supports it, storage writes, power interruption and resumed counters or operation state. |

Start with the 5 ms source-age contract, standby CAN handoff and leaf stack allowance from M7. Driver, scheduler and clock changes require readmission for affected flows. [M7 model and evidence](../../specification/en/m7-deployment.md) · [Lifecycle contract](../../specification/en/015-lifecycle.md)

## Verify and archive

The verifier reads a deployment qualification manifest and the exported bench capture directory. Evidence determines the result. The input inventory binds the board, toolchain, calibrated timestamp capture, ELF, map and resource report through SHA-256. The self-test exercises both accepting and rejecting modeled observations. A successful self-test records fixture evidence.

```sh
python3 tests/hil/qualify.py --self-test
python3 tests/hil/qualify.py lab/manifest.json --evidence lab --output build/hil-report.json
```

[Capture and manifest format](../../../tests/hil/README.md) · [Qualification requirements](../../specification/en/001-requirements.md) · [中文](../hil.md)
