# M8 实板验收

产品签署所需的台架数据待采集。SDK 的软件、指令级仿真和 Linux 虚拟 CAN 结果可复验，见 [机器人参考部署](../specification/m7-deployment.md)。

## 台架输入

确定板型、固件哈希、外设与链路参数、Flow、额定及最大负载。测量设备与产品使用可追溯的时间基准。为控制、配置和恢复分别给出明确阈值。

SDK 4 参考台架采用 STM32F407 Discovery 与 Nucleo STM32G474RE。两端接入外部 CAN 收发器，以 Classic CAN 模式互通，再通过 UART DMA 采集停机与最后访问。将 AVR 叶节点加入台架时，需要外置 CAN 控制器与收发器。CAN FD 实测需要双方都支持该模式。[板级配置](../../tests/hil/reference/boards.yaml) · [参考场景](../../tests/hil/reference/scenarios.json)

| 验收项 | 保存的证据 |
| --- | --- |
| 控制实际采用 | 同一次采样在源、邮箱、物理总线、端点与采用处的采集，和由此复算的时间上界。 |
| 双链路切换 | 主链失效、过期工作拒绝、备用链重新准入及 RPC 只结算一次的轨迹。 |
| 板级内存 | 发布 ELF、链接映射、应用预留、并发栈与邮箱队列水位。 |
| 最后访问 | IRQ、DMA 或驱动完成，借用缓冲的最后访问和归还顺序。 |
| 掉电恢复 | 依所用产品能力，持久计数或操作记录写入、掉电、复位与恢复后的证据。 |
| CAN Bus-off 和重启 | 物理故障、驱动隔离、邮箱撤回、新代次准入及旧完成拒绝。 |
| 后台饱和 | 连续窗口的总线占用、后台工作拒绝和同一控制样本的采用时刻。 |

优先验证 M7 使用的 5 ms 源龄、备用 CAN 接纳时刻与叶节点栈额度。实际控制器、调度或证据发生变化时，对该 Flow 重新准入。[M7 模型和实证](../specification/m7-deployment.md) · [生命周期](../specification/015-lifecycle.md)

## 校验与归档

采集工具冻结部署编译器生成的场景计划和报告，输出待填写的台架资料。填写实物板身份、选定接线与固件构建数据，在同一时钟基准下捕获原始波形，再提交事件投影。验收工具以 SHA-256 绑定部署、校准、ELF、链接映射和资源记录，并逐项核对编译时约束。开发机自测生成夹具证据。

```sh
python3 tests/hil/qualify.py --self-test
python3 tools/config/xlink_config.py tests/hil/reference/deployment.yaml --output build/bench
python3 tests/hil/acquire.py init --deployment build/bench --revision "$(git rev-parse HEAD)" \
  --scenarios tests/hil/reference/scenarios.json --output lab
python3 tests/hil/acquire.py seal --lab lab --settings lab/settings.json
python3 tests/hil/qualify.py lab/manifest.json --evidence lab --output build/hil-report.json
```

软件长稳验收用 `soak.py` 连续运行 72 小时。进程身份、单调时钟、启动时钟、工作计数、内存和文件描述符写入证据，然后由 `release.py` 复核。较短运行记录为 `smoke`。发布审核分别报告软件、连续运行和实板证据状态。[长稳与发布命令](../../tests/hil/README.md#verify-software-endurance-and-release-evidence)

[采集与清单格式](../../tests/hil/README.md) · [需求与签署边界](../specification/001-requirements.md) · [English](en/hil.md)
