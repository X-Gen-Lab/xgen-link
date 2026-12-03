# XLink Next · 从节点到总线

M0 定下逻辑节点、消息语义、资源所有权和实时 Flow 的合同。阅读 100 Hz 控制算例时，可以一路追到 CAN 帧、接收队列、最后使用样本的控制任务，以及 5 ms 有效期内的每项预算。

```{figure} figures/m0-representations.svg
:alt: 通过同一 Flow 提交的消息可以进入本地队列、紧凑 CAN 通道或通用可路由 PDU。

地址、Schema、时间和信任要求决定哪些表示能够承载这条 Flow。
```

M0 规范收录 15 章设计和 16 项架构决策。M1 比较同一业务样本的本地、紧凑 CAN 和可路由表示。M2 给出 512 B SRAM 叶节点的本地投递镜像。M3 把接收端点连到 Classic CAN 和 CAN FD，演示控制流与后台数据在同一总线上怎样竞争。按下方里程碑查看实现、运行命令和测量范围。SDK 的函数签名见[公开接口](api.md)，Wire v1 的跨链路示例见[参考部署](deployment.md)。
