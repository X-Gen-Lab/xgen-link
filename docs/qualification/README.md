# 验证与产品验收

用固定的字节向量检查编码，用契约场景检查失败与状态转换，再用目标固件核对资源。产品通过结论须对应同一份部署配置、固件和板级采集证据。

| 要核对的结果 | 实验入口 |
| --- | --- |
| 字节、身份、预算和状态合同 | [规范与独立向量](../specification/README.md) |
| 安装后的组件及跨架构结果 | [构建和验收入口](../../CONTRIBUTING.md) |
| 同一笔配置事务跨 MCU 和 Linux 运行 | [机器人参考部署](../specification/m7-deployment.md) |
| SDK 5 软件及产品证据 | [Fabric 资格验证](sdk5.md) |
| SDK 4 发布与持续运行 | [发布验收](sdk4.md) |
| 截止、物理最后访问、掉电与设备恢复 | [M8 实板验收](hil.md) |

用 Clang、LLD 与 qemu-user 在 RV32 和大端 PPC64 执行生产编解码验证。本命令归档目标 ELF、映射和字节序证据。

```sh
python3 tests/qualification/abi.py all --output build/abi
```

## 里程碑记录

- [M1 编码选择与资源实验](../specification/m1-results.md)
- [M2 本地内核](../specification/m2-kernel.md)
- [M3 单跳调度及准入模型](../specification/m3-transport.md)
- [M4 可靠事件、RPC 与 Stream](../specification/m4-delivery.md)
- [M5 路由、组播与跨域网关](../specification/m5-network.md)
- [M6 时间、受保护通信与恢复](../specification/m6-assurance.md)
- [M7 异构参考部署](../specification/m7-deployment.md)

旧系统、早期实验和发布过的资源账本可按固定提交复现。现行向量是当前构建和 CI 的合同输入。[历史索引](../zh/next.md) · [SDK 2.4.0 归档](https://github.com/X-Gen-Lab/xgen-link/tree/9fa8caab17b277a01b47e37116ea0870d4bc95a9) · [English](en/README.md)
