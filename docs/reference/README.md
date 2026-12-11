# 组件与构建参考

安装 SDK 后用 `find_package(XLink 5 CONFIG REQUIRED COMPONENTS ...)` 请求组件。CMake 导出与源码构建使用同一份组件依赖声明。参与链接的库和需要保存的运行时状态由实际启用的能力决定。

## 部署 Profile

在新的构建目录用 `-DXLINK_PROFILE=<profile>` 选择常用组合。组件开关 `XLINK_BUILD_*=AUTO` 使用 Profile 默认值，显式 `ON` 或 `OFF` 优先。依赖冲突在配置阶段给出错误。默认 `custom` 提供完整的可移植 SDK。Linux 的 OpenSSL 与持久计数提供者在 `full` 自动启用，也可单独配置。

| Profile | 选择依据 | 能力 |
| --- | --- | --- |
| `micro` | 固定发布端，数百字节 SRAM | Codec、CAN 帧映射和 Compact 发布。 |
| `local` | 同芯片节点间传值 | Kernel 与调用方持有的静态工作区。 |
| `embedded` | 普通 MCU 控制与可靠交付 | 可选应用 Runtime、消息、时间、CAN、UART、UDP 及相应内核适配。 |
| `router` | 在已准入的链路间转发 | Codec、传输预算、网络、CAN 路由适配、UART、UDP。 |
| `full` | 完整网关与可信端点 | 所有可移植组件，以及目标平台可用的系统提供者。 |

`router` 和 `full` 默认支持不解封 D2 的逐跳转发，使用 `XLINK_BUILD_PROTECTED_ROUTING` 选择。只有最终安全端点持有会话密钥与重放状态。

## 按职责选择组件

| 组件 | 负责的工作 |
| --- | --- |
| `kernel`、`runtime` | 本地节点及 Flow 的存储和派发，以及应用入口对 Kernel、Messaging 的静态装配。 |
| `codec`、`transport` | Canonical 和 Compact 记录字节，以及独立的实时准入算式。 |
| `can_frame`、`can`、`can_publisher` | CAN 帧映射、队列与分段、固定 Compact 同步发布。 |
| `endpoint_can`、`messaging_can`、`network_can` | 将同一 CAN 记录合同接到本地 Flow、可靠消息或路由出口。 |
| `uart`、`udp` | 串行字节流定界或按数据报接纳。 |
| `messaging`、`network`、`gateway` | 有界事件、事务及流，可信静态路由及组播，获准的跨域 RPC 代理。 |
| `time`、`security`、`management`、`assurance` | 时间证据、保护关联、策略快照和最终采用检查。 |
| `socketcan_transport`、`record_io_linux`、`security_linux` | Linux 的 CAN_RAW、串口和 UDP 描述符、OpenSSL 及耐久计数。 |

[C 头文件与所有权合同](../zh/api.md) · [组件唯一声明](../../CMakeLists.txt) · [English](en/README.md)

## SDK 4 的可选组件

| 组件 | 用途 |
| --- | --- |
| `system`、`system_runtime` | 有界调度、受控生命周期，以及应用与记录的装配。 |
| `fabric` | 跨域 IPC、共享缓冲、Flow 与分布式配置。 |
| `fabric_configuration_linux` | 持久配置决策日志。 |
| `fabric_evidence` | 有界因果诊断和 Studio 交换。 |
| `diagnostics` | 定额 Trace、状态事件、计数与可导出字节。 |
| `executor_linux`、`ipc_linux` | Linux 绝对唤醒、文件描述符事件和共享内存记录通道。 |
| `stm32_can`、`stm32_uart` | 邮箱完成和 UART DMA 最后访问合同。 |
| `spi`、`rs485` | 分别提供固定全双工单元与半双工方向控制。 |

[系统执行](../guide/system.md) · [Trace 交换](../../tools/diagnostics/README.md)
