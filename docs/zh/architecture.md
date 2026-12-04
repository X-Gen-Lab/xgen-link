# 现行 SDK 的模块边界

一个运行时拥有一组逻辑节点、静态 Flow 和交付槽。把编码与运行时分开后，工具可以直接读写标准记录，单芯片设备可以只运行本地内核，网卡或 CAN 控制器的队列与完成事件仍由具体端口管理。

```{figure} figures/components.svg
:alt: endpoint 依赖 kernel、codec、transport。messaging 和 network 分别依赖 codec。gateway 依赖 messaging。messaging_can 依赖 messaging 与 transport，network_can 依赖 network 与 transport。socketcan_transport 依赖 transport。

箭头指向 CMake 自动引入的组件。端点使用 Messaging 管理端到端结果，路由器使用 Network 管理下一跳。CAN 适配器将对应状态接到单跳传输。
```

| 应用要做的事 | 安装组件 | 源码中的职责 |
| --- | --- | --- |
| 两个本地节点交换消息 | `kernel` | `src/runtime/kernel.c`、`partition.c` 保存节点代次、队列和交付游标。 |
| 只编码或解码记录 | `codec` | `src/codec/canonical/` 与 `src/codec/compact/` 按字节处理调用方缓冲。 |
| 在一个 CAN 跳上收发已成形的记录 | `transport` | `src/transport/` 拥有发送进度、接收槽和期限。`src/bindings/can/frame.c` 映射单个物理帧的 DLC、标志与数据。 |
| 在本地 Flow 与 CAN 记录间转换并接纳 | `endpoint` | `src/runtime/endpoint.c` 核对 Flow、代次和接纳条件。`src/bindings/can/publisher.c` 提供可信的固定 Compact 发布路径。 |
| 接纳可靠事件、RPC 和有界流 | `messaging` | `src/messaging/` 持有待定操作、历史或信用，并提供可延后取出的本地复制邮箱。 |
| 用 CAN 承载可靠消息 | `messaging_can` | CAN 适配器用 Canonical A 编码并送进发送槽，重组后校验通道并交给目的端点。 |
| 同域转发单播或组播 | `network` | 固定路由和组播表、有限转发槽、跳数和组播去重。 |
| 将路由器接到 CAN | `network_can` | 将受信接口和通道绑定到转发器。每跳分别调度和重组。 |
| 代理已授权的跨域 RPC | `gateway` | 关联两次 Messaging 事务，独立消费两域身份和时限。 |
| 接入 Linux 的 CAN_RAW 描述符 | `socketcan_transport` | `ports/linux/` 非阻塞地收发帧。调用方拥有文件描述符并在排空后关闭。 |
| 把源戳换算为可用的年龄区间 | `time` | 管理时钟映射、漂移界和失锁保持期，计算严格时间边界。 |
| 签封样本并识别重复的安全计数 | `security` | 管理单向关联、持久计数租约及接收重放窗口，调用密码提供者。 |
| 发布已受权的部署变更 | `management` | 验证整个候选快照，按版本和期限发布，独立收集有限的发现观测。 |
| 在采用前校验样本授权和时效 | `assurance` | 组合安全接纳、时钟证据及当前策略的复核。 |
| 运行实际 Linux 密码与计数存储 | `security_linux` | 可选 OpenSSL 3 提供者和 Linux 文件计数器。 |

CMake 目标以 `xlink::` 为前缀。使用 `find_package(XLink 2.4 CONFIG REQUIRED COMPONENTS …)` 选择组件。在干净构建目录关闭 Messaging 可裁剪事务和网关，关闭 Network 可裁剪路由和组播。按部署启用时间、保护和管理。Linux 安全端口默认关闭。[安装包示例](quickstart.md) · [按模块查找公开类型与函数](api.md)

只需要 CAN 收发时，可在新的构建目录显式启用 transport 并关闭 codec。该安装也提供本地 kernel。选择 `COMPONENTS transport` 的消费者只导入原始传输。需要让帧进入本地 Flow 时，用默认配置构建 SDK，再选择 `endpoint`。

```sh
cmake -S . -B build/raw -DXLINK_BUILD_TRANSPORT=ON -DXLINK_BUILD_CODEC=OFF
cmake --build build/raw
cmake --install build/raw --prefix "$PWD/build/raw-sdk"
```

## 跟随一份 CAN 记录

发送方向由应用选择已配置的 Flow。端点核对身份与代次，编码器写出记录，调度器在帧边界按可用上下文选择下一帧。接收方向由绑定交入物理帧，重组器把完整记录交给端点。端点验证编码、映射和时效以后，内核把已接纳的数据复制进目的槽，等待下一次步进。

独立 Codec 可核验字节布局和协议校验和。Flow 授权、代次、当前时刻和队列空间由接收端的运行时接入层核对。将离线解码的记录投入设备前，需要经过相同的接纳路径。[Canonical A 编码](specification/007-canonical-encoding.md) · [运行时与链路端点合同](specification/m3-transport.md)

## 当前交付范围

M2 交付本地样本，M3 交付有界 CAN 单跳，M4 交付可靠事件、RPC 与停等流。M5 交付静态多跳、分发树组播和受权跨域 RPC。M6 交付可信时间、D1/D2 安全关联、授权快照和接收采用复核。M7 用三种 MCU 固件和一个 Linux 中继验收控制状态上报、备用路径准入及丢回复后的远端配置。M8 在台架验证控制时限、硬件完成和中断栈。[运行异构部署](specification/m7-deployment.md) · [架构与验收](next.md)
