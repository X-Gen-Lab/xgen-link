# XLink Next · 架构与协议研究

M0 定下逻辑节点、消息语义、资源所有权和实时 Flow 的合同。阅读 100 Hz 控制算例时，可以一路追到 CAN 帧、接收队列、最后使用样本的控制任务，以及 5 ms 有效期内的每项预算。

```{figure} figures/m0-representations.svg
:alt: 通过同一 Flow 提交的消息可以进入本地队列、紧凑 CAN 通道或通用可路由 PDU。

地址、Schema、时间和信任要求决定哪些表示能够承载这条 Flow。
```

M0 规范记录 15 章设计和 16 项架构决策。M1 研究用相同业务样本比较本地队列、单帧 CAN 和可路由编码，并在 AVR 与 Cortex-M0 上运行资源实验。两份报告的入口见下方。当前 C11 SDK 的使用说明见[已发布接口](api.md)和[参考部署](deployment.md)。
