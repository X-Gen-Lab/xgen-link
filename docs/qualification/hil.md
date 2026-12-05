# M8 实板验收

产品签署所需的台架数据待采集。SDK 的软件、指令级仿真和 Linux 虚拟 CAN 结果可复验，见 [机器人参考部署](../specification/m7-deployment.md)。

## 台架输入

确定板型、固件哈希、外设与链路参数、Flow、额定及最大负载。测量设备与产品使用可追溯的时间基准。为控制、配置和恢复分别给出明确阈值。

| 验收项 | 保存的证据 |
| --- | --- |
| 控制实际采用 | 同一次采样在源、邮箱、物理总线、端点与采用处的采集，和由此复算的时间上界。 |
| 双链路切换 | 主链失效、过期工作拒绝、备用链重新准入及 RPC 只结算一次的轨迹。 |
| 板级内存 | 发布 ELF、链接映射、应用预留、并发栈与邮箱队列水位。 |
| 最后访问 | IRQ、DMA 或驱动完成，借用缓冲的最后访问和归还顺序。 |
| 掉电恢复 | 依所用产品能力，持久计数或操作记录写入、掉电、复位与恢复后的证据。 |

优先验证 M7 使用的 5 ms 源龄、备用 CAN 接纳时刻与叶节点栈额度。实际控制器、调度或证据发生变化时，对该 Flow 重新准入。[M7 模型和实证](../specification/m7-deployment.md) · [生命周期](../specification/015-lifecycle.md)

## 校验与归档

验收入口读取一份描述预期部署和测量范围的清单，以及台架导出的证据目录。输出报告的状态随证据变化。输入清单以 SHA-256 绑定校准采集、ELF、链接映射和资源报告。开发机自测覆盖模型输入的接纳与拒绝，报告标记为夹具证据。

```sh
python3 tests/hil/qualify.py --self-test
python3 tests/hil/qualify.py lab/manifest.json --evidence lab --output build/hil-report.json
```

[采集与清单格式](../../tests/hil/README.md) · [需求与签署边界](../specification/001-requirements.md) · [English](en/hil.md)
