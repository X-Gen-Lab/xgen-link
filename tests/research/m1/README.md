# XLink Next M1

The [research report](../../../docs/specification/en/m1-results.md) and [中文报告](../../../docs/specification/m1-results.md) record the nine decisions, their costs and the target evidence. The experiments run independently of the released SDK.

```sh
python3 tests/research/m1/check.py
python3 tests/research/m1/memory/check.py --targets all --output build/m1-memory
```

The first command requires a C11 host compiler, Python 3.10+ and `cryptography`. It runs the M0 fixtures, both encoders, local delivery, cross-link routing, timing and ownership trials. The second command relinks and runs 12 simulator images with AVR and Arm tools. [Target prerequisites and measurement boundaries](memory/README.md)

| Experiment | Inputs and program |
| --- | --- |
| Canonical A and Compact with independent C and Python peers | [Codec](codec/README.md) |
| Alternate 12-byte Canonical base header and six literal record pairs | [Layout](layout/README.md) |
| CAN IDs, sequence widths and single-hop segmentation | [Transport](transport/README.md) |
| Transaction windows and payload ownership | [Delivery](delivery/README.md) |
| Record protection, durable counters and clock evidence | [Protection and time](assurance/README.md) |
| Dedicated storage, pools and target codec costs | [Memory](memory/README.md) |
