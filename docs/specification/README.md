# 协议规范与可执行合同

系统需求、对象、身份、字节表示和状态转移在此定义。部署者以同一份契约复算资源、期限和故障结果。[系统架构](../architecture/README.md) · [架构决策](../adr/README.md) · [English](en/README.md)

[SDK 5 Fabric 规范](distributed-system-fabric.md)涵盖执行域、系统准入、事务与证据。

## 从业务走到可判定的结果

| 想做什么 | 阅读顺序与产出 |
| --- | --- |
| 给 512 B 传感器或同芯片多个节点选能力 | [001 需求](001-requirements.md) → [002 架构](002-architecture.md) → [003 对象](003-object-model.md)。确定设备、执行域、节点、端点、接口、链路、通道和 Flow 的所有者 |
| 让相同业务从本地迁到异构网络 | [004 寻址](004-addressing.md) → [005 语义](005-message-semantics.md) → [006 身份](006-identity.md)。确定路由和反馈，区分新样本、旧事务和迟到回调 |
| 写独立编解码器，复现同一条速度样本 | [007 Canonical](007-canonical-encoding.md) → [008 Compact](008-compact-encoding.md)。逐字段恢复同一个逻辑值，核对字节、CRC、逐跳寿命与被拒绝的能力 |
| 判断 100 Hz 控制目标能否在 5 ms 内采用 | [009 传输](009-transport.md) → [010 QoS](010-qos.md) → [013 时间](013-time-model.md)。从帧仲裁、邮箱和任务调度算到实际采用时刻 |
| 计算 RAM 并安全地撤下一个节点 | [011 资源](011-resource-model.md) → [012 执行](012-execution-model.md) → [015 生命周期](015-lifecycle.md)。为静态区、事务、驱动与并发栈分别记账，核对最后一次访问 |
| 将设备置于另一个信任域 | [014 安全](014-security-model.md) → [004 寻址](004-addressing.md)。明确谁验证身份、谁能调用端点、哪一跳终止保护以及重启后如何恢复 |

## 不变量与审查出口

| 不变量 | 违反合同的观察 | 可复核入口 |
| --- | --- | --- |
| I01 内存安全与归还 | DMA 或回调还能访问，缓冲已经复用 | [011 资源](011-resource-model.md)、[015 生命周期](015-lifecycle.md)，LIFETIME-DMA |
| I02 所有资源有界 | 达到容量后新增工作覆盖必须保留的反馈、历史或重组 | [005 语义](005-message-semantics.md)、[009 传输](009-transport.md)，POOL-RESERVE、RPC-HISTORY |
| I03 失败不破坏状态 | 背压耗掉了未接纳的记录，或部分装配产生可见地址 | [003 对象](003-object-model.md)、[009 传输](009-transport.md)，转发重试与绑定回滚合同 |
| I04 过期控制不生效 | 在截止时刻或之后采用，或用接收时间刷新源年龄 | [010 QoS](010-qos.md)、[013 时间](013-time-model.md)，年龄边界和失锁向量 |
| I05 代次隔离 | 旧请求、旧响应或旧票据改变新实例 | [006 身份](006-identity.md)，SAMPLE-ORDER、RPC-CLIENT、LIFETIME-DMA |
| I06 有界可靠交付 | 早期 ACK 完成高阶段请求，重试重复执行，或已释放的完成再通知 | [005 语义](005-message-semantics.md)，EVENT-ACK、RPC-HISTORY、STREAM-CREDIT |
| I07 可分析的服务机会 | 后台一次提交无界占用驱动，导致已准入通道无法取得带宽 | [009 传输](009-transport.md)、[010 QoS](010-qos.md)，响应时间与未知干扰向量 |
| I08 权限与安全强度 | 新路径、重启或未认证发现扩大权限，密码计数重复分配 | [004 寻址](004-addressing.md)、[014 安全](014-security-model.md)，ROUTE-ADMISSION、SECURITY-LEASE |
| I09 生命周期 | 仍有事务、借用、驱动访问或回调时进入 DRAINED | [012 执行](012-execution-model.md)、[015 生命周期](015-lifecycle.md)，双向完成顺序 |
| I10 可裁剪与隔离 | 单流静态叶节点隐含分配 RPC/路由状态，撤下一节点损伤兄弟节点额度 | [002 架构](002-architecture.md)、[011 资源](011-resource-model.md)，目标 ABI 算例。M2/M3 用最终 ELF 核实 |

## 复现实验输入

在仓库根目录运行以下命令，需要 Python 3.10 或以上版本。它读取固化的输入与独立预期，任何不符都会以非零状态结束。

```sh
python3 tests/vectors/check.py
```

这个[校验入口](../../tests/vectors/check.py)会运行下列三个独立校验器。单独下载时，将四个脚本和三份 JSON 放入同一目录。

| 语料 | 独立比较的结果 |
| --- | --- |
| [编码向量](../../tests/vectors/encoding.json) · [校验器](../../tests/vectors/check_encoding.py) | Canonical 与 Compact 解码、Local 语义等价、RPC 反向关联、不可变 PDU 与逐跳信封、损坏及不支持的输入 |
| [预算向量](../../tests/vectors/budgets.json) · [校验器](../../tests/vectors/check_budgets.py) | 带宽利用率、不可抢占阻塞、干扰与响应时间、T0–T4 适用条件、源年龄、窄时钟回绕、目标 ABI 对齐、SRAM 分账和历史槽容量 |
| [行为轨迹](../../tests/vectors/contracts.json) · [校验器](../../tests/vectors/check_contracts.py) | 先后输入导致的状态、归还次数、反馈阶段、历史/信用、重启隔离及路径拒绝 |

在指定参考负载下，4 B 的速度样本占一帧 Compact CAN。100 Hz、1 Mbit/s、每帧预算 160 bit 对应 1.6% 总线占用。端到端采用预算为 2,380 µs，对 5,000 µs 截止余 2,620 µs。这个结论要求已列出的负载、邮箱、驱动和任务上界成立；单帧表示本身没有源时标或端到端认证。512 B 叶节点的 112 B 通信区和 128 B 栈是目标分配；旧实现已经观测到 174 B 栈。两项结果都保留了失效条件和反例。


验证与里程碑数据按用途查阅。[验证与产品验收](../qualification/README.md)
