# SDK 4 系统级决策

## System 与组件所有权

Device 拥有物理资源。Runtime 拥有执行边界。Node 拥有逻辑身份和代次。Endpoint 提供服务。Flow 固定语义、资源与时效，Link 提供可核验的逐跳能力。SAMPLE、EVENT、RPC 和 STREAM 的线上字节继续由 Canonical、Compact 和 Protected 合同定义。SDK 4 更新 C ABI 及部署 Manifest，基线工具核对 SDK 3 的向量和接力记录。[对象模型](../specification/003-object-model.md) · [冻结基线](../../tests/qualification/sdk3-baseline.json)

System 拥有执行表、激活代次和退役进度。Kernel、Messaging、Network、Time 和 Security 仍拥有各自的协议状态。任务表按组件或本地 Flow 槽绑定。两种服务等级若共用一个 Delivery 实例的 pending 和 history 区，资源证明按实际共享边界计算。控制样本可独占槽和高优先级预算。Micro 只链接 Codec、CAN 帧映射和固定发布器。[组件](../reference/README.md) · [执行说明](../guide/system.md)

## 驱动能力与最后访问

应用和链路之间用有界记录 COPY。CAN 帧、串行字节流和数据报分别声明其边界、同时提交上限、错误和完成证据。CAN 的 COPY 只确认软件存储可重用。DMA 保留私有槽或借用票据直到匹配的最后访问。SPI 交换和 RS485 方向切换分别保留自己的时序证据。产品提供真实时钟、缓冲映射、中断撤回、硬件复位和收发器控制。

System 依序完成关闭准入、排空、硬件隔离和释放。任一失败都保留当前退役位置和对应存储。物理完成通过提供者票据识别，应用采用由最后的使用者报告。[生命周期](../specification/015-lifecycle.md) · [STM32 端口](../../examples/platform/stm32/README.zh.md)

## 准入和验证

板级内存和时间声明随部署一同编译。CPU 预算只能约束下一项工作何时启动。目标 WCET、扫描开销、不可绕过的邮箱和控制采用等待必须进入模型。发布审核验证基线、交叉 ABI、故障及长稳记录，并把实际 HIL 证据绑定到固件和部署摘要。[部署编译](../guide/deployment.md) · [资格验证](../qualification/README.md) · [English](en/sdk4.md)
