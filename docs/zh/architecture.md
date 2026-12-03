# 现行 SDK 的模块边界

一个运行时拥有一组逻辑节点、静态 Flow 和交付槽。把编码与运行时分开后，工具可以直接读写标准记录，单芯片设备可以只运行本地内核，网卡或 CAN 控制器的队列与完成事件仍由具体端口管理。

```{figure} figures/components.svg
:alt: endpoint 依赖 kernel、codec、transport。messaging 依赖 codec。messaging_can 依赖 messaging 与 transport。socketcan_transport 依赖 transport。

箭头指向 CMake 自动引入的组件。应用可独立使用本地运行时、编解码器或原始 CAN 传输。需要端到端反馈时选择 Messaging，并按部署接入本地邮箱或 CAN。
```

| 应用要做的事 | 安装组件 | 源码中的职责 |
| --- | --- | --- |
| 两个本地节点交换消息 | `kernel` | `src/runtime/kernel.c`、`partition.c` 保存节点代次、队列和交付游标。 |
| 只编码或解码记录 | `codec` | `src/codec/canonical/` 与 `src/codec/compact/` 按字节处理调用方缓冲。 |
| 在一个 CAN 跳上收发已成形的记录 | `transport` | `src/transport/` 拥有发送进度、接收槽和期限。`src/bindings/can/frame.c` 映射单个物理帧的 DLC、标志与数据。 |
| 在本地 Flow 与 CAN 记录间转换并接纳 | `endpoint` | `src/runtime/endpoint.c` 核对 Flow、代次和接纳条件。`src/bindings/can/publisher.c` 提供可信的固定 Compact 发布路径。 |
| 接纳可靠事件、RPC 和有界流 | `messaging` | `src/messaging/` 持有待定操作、历史或信用，并提供可延后取出的本地复制邮箱。 |
| 用 CAN 承载可靠消息 | `messaging_can` | CAN 适配器用 Canonical A 编码并送进发送槽，重组后校验通道并交给目的端点。 |
| 接入 Linux 的 CAN_RAW 描述符 | `socketcan_transport` | `ports/linux/` 非阻塞地收发帧。调用方拥有文件描述符并在排空后关闭。 |

CMake 目标以 `xlink::` 为前缀，例如 `xlink::codec`。使用 `find_package(XLink 2.1 CONFIG REQUIRED COMPONENTS …)` 选择 SDK 2.1 的组件。Linux 端口随默认 Linux 安装包提供。可在干净构建目录设置 `-DXLINK_BUILD_MESSAGING=OFF` 裁剪可靠交付。[安装包示例](quickstart.md) · [按模块查找公开类型与函数](api.md)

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

M2 交付本地样本，M3 交付有界 CAN 单跳，M4 交付可靠事件、RPC 与停等流。同一端点状态机可用于同芯片和一跳 CAN 场景。M5 提供路由与网关，M8 在台架验证控制时限、硬件完成和中断栈。[可靠投递与资源](specification/m4-delivery.md) · [架构与验收](next.md)
