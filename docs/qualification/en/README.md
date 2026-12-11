# Evidence and product qualification

Fixed byte vectors check the representation. Contract scenarios check failure and state transitions. Target images account for resources. Product qualification requires a matching deployment, firmware image and board capture.

| Result to check | Reproduction entry |
| --- | --- |
| Bytes, identity, budgets and state contracts | [Specification and independent vectors](../../specification/en/README.md) |
| Installed components and cross-architecture checks | [Build and verification](../../../CONTRIBUTING.md) |
| A configuration transaction across MCU and Linux targets | [Robot reference deployment](../../specification/en/m7-deployment.md) |
| SDK 5 software and product evidence | [Fabric qualification](sdk5.md) |
| SDK 4 release and continuous operation | [Release qualification](sdk4.md) |
| Deadlines, physical last access, power loss and product recovery | [M8 board qualification](hil.md) |

Use Clang, LLD and qemu-user to execute production codec contracts on RV32 and big-endian PPC64. The command retains ELF, map and byte-order evidence.

```sh
python3 tests/qualification/abi.py all --output build/abi
```

## Milestone records

- [M1 encoding choices and resource experiments](../../specification/en/m1-results.md)
- [M2 local kernel](../../specification/en/m2-kernel.md)
- [M3 single-hop scheduling and admission](../../specification/en/m3-transport.md)
- [M4 reliable EVENT, RPC and streams](../../specification/en/m4-delivery.md)
- [M5 routing, multicast and gateway](../../specification/en/m5-network.md)
- [M6 time, protected communication and recovery](../../specification/en/m6-assurance.md)
- [M7 heterogeneous reference deployment](../../specification/en/m7-deployment.md)

Pinned revisions reproduce earlier systems, experiments and published resource ledgers. The current executable vectors serve the build and CI. [History index](../../zh/next.md) · [SDK 2.4.0 archive](https://github.com/X-Gen-Lab/xgen-link/tree/9fa8caab17b277a01b47e37116ea0870d4bc95a9) · [中文](../README.md)
