# SDK 4 release qualification

The software audit binds the frozen SDK 3 baseline, CTest, cross-ABI execution, codec fuzzing and robot relay records to the tested revision and deployment manifest. Each gate records artifact hashes. CI can attest `software-ready`. Product qualification also needs continuous soak and physical evidence. [CI](../../../.github/workflows/ci.yml) · [Audit](../../../tests/qualification/release.py)

| Evidence | Covered behavior |
| --- | --- |
| Baseline | Three independent vectors, 18 historical resource ledgers and nine binary robot records. |
| System and ports | A Flow over four paths, execution budgets, controlled retirement, nonblocking Linux, two CMSIS targets and RTOS simulation. |
| Faults | Control adoption under background pressure, expiry and corruption, a lost response with one effect, and rejection of a previous generation after restart. |
| Continuous soak | The same process runs for 259,200 seconds on a monotonic clock, recording progress, counters, resident memory and descriptors. A clean exit seals the journal. |
| Physical | Two STM32 families, physical CAN, source-to-adoption latency, overload, DMA final access, bus-off, restart, failover, RPC deduplication and power loss. |

## Prepare soak and board input

Build `xlink_fault_campaign` on a stable host and keep the executable, deployment and full commit. Run the following on the same host. The tool preserves partial evidence on unexpected exit, continuity gaps or failure. Short `--seconds` runs produce `smoke` evidence.

```sh
python3 tests/qualification/soak.py run \
    --campaign build/host/tests/xlink_fault_campaign \
    --deployment build/generated-v4/manifest.json \
    --revision "$(git rev-parse HEAD)" --output build/soak
python3 tests/qualification/soak.py verify build/soak
```

The reference F407 Discovery and NUCLEO-G474RE deployment emits a board acquisition plan. Its control path has a conditional upper bound of 2,318 µs against a 5,000 µs deadline. Board captures cover the actual control load and recovery order. [Lab procedure](hil.md) · [Reference deployment](../../../tests/hil/reference/deployment.yaml) · [中文](../sdk4.md)
