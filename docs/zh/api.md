# C SDK 接口参考

同一执行域内的静态 Flow 使用 `xlink::kernel`。XLink Next 的 CAN 单跳传输使用 `xlink::transport`。Wire v1 网络和设备服务使用 `xlink::xlink`，安装包的 `xlink/config.h` 列出 Wire 能力。下方声明、参数、单位和缓冲区寿命来自公开头文件。

| 我要做的事 | 从这里开始 |
| --- | --- |
| 在同一芯片上的节点间排队投递，或独立停止其中一个节点 | [M2 本地内核](specification/m2-kernel.md) |
| 逐帧调度 Classic CAN 或 CAN FD，检查邮箱交接和实时预算 | [M3 单跳传输](specification/m3-transport.md) |
| 装配节点、分配包槽、接收网络包 | {c:func}`xlink_runtime_requirements`、{c:func}`xlink_runtime_init`、{c:func}`xlink_runtime_ingress` |
| 建立 RPC、处理回复、推进定时器 | {c:func}`xlink_messaging_init`、{c:func}`xlink_request_async`、{c:func}`xlink_executor_step` |
| 独立解析或编码网络包 | {c:func}`xlink_wire_decode`、{c:func}`xlink_wire_encode` |
| 接入驱动、设备服务或拓扑 | [移植端口](porting.md)、[标准服务](services.md)、[有租期的路由](topology.md) |

(api-configuration)=
## 版本、状态与消息描述符

`xlink/status.h` 定义 SDK 共用的状态值。`xlink/xlink.h` 提供 Wire v1 的 Runtime、Messaging 和 Executor 入口。`xlink/config.h` 的能力宏取 0 或 1。`xlink/types.h` 定义 Wire 消息种类和含借用数据的描述符。示例见[第一次运行](quickstart.md)。

```{public-header} status.h
```

```{public-header} xlink.h
```

```{public-header} config.h
```

```{public-header} types.h
```

(api-kernel)=
## M2 本地通信内核

包含 `xlink/kernel.h`，通过 `xlink::kernel` 链接。调用方提供表、状态和载荷存储，单一执行者推进投递。端点回调使用只读视图直至回调返回。[本地内核接入与测量](specification/m2-kernel.md)

```{public-header} kernel.h
```

(api-transport)=
## M3 单跳传输与实时准入

下方依次列出帧表示、发送调度、接收重组、端点、固定遥测发布、准入计算与 Linux SocketCAN 接口。驱动交接后的字节寿命、上层忙时的消费状态以及预算算例见 [M3 传输指南](specification/m3-transport.md)。

```{public-header} transport_frame.h
```

```{public-header} transport_tx.h
```

```{public-header} transport_rx.h
```

```{public-header} transport_endpoint.h
```

```{public-header} transport_leaf.h
```

```{public-header} transport_budget.h
```

```{public-header} transport_socketcan.h
```

(api-network)=
## Runtime 与 Executor

用 `xlink_runtime_requirements()` 取得当前目标 ABI 的字节数和对齐，再初始化工作区。绑定、业务和驱动分别持有的存储及可释放时机见[多节点运行时](runtime.md)。

```{public-header} runtime.h
```

```{public-header} executor.h
```

(api-messaging)=
## 消息与可靠事务

一个 Messenger 持有一个本地节点的在途事务和回复历史。调用者按对端、载荷与回复容量提供工作区。重试和会话耗尽的处理见[可靠交付](messaging.md)。

```{public-header} messaging.h
```

(api-wire)=
## Wire 编解码

解码成功后视图借用输入字节。查看[报文字段和测试向量](wire.md)可将以下调用的结果逐字节与线上表示核对。

```{public-header} wire.h
```

(api-bindings)=
## 链路与操作系统端口

绑定在单跳交接完整网络包。字节流、总线、数据报和共享内存的边界及背压见[链路绑定](bindings.md)。POSIX、SocketCAN、紧凑 CAN 和共享内存的可用性由安装包能力宏决定。

```{public-header} bindings.h
```

```{public-header} compact_can.h
```

```{public-header} posix.h
```

```{public-header} shared_memory.h
```

(api-management)=
## 安全、设备服务与拓扑

端点的密钥与计数状态、服务后端、邻接快照分别有自己的所有者。涉及设备持久化、启动选择和复位的调用，请结合[升级流程](ota.md)核对产品责任。

```{public-header} security.h
```

```{public-header} services.h
```

```{public-header} topology.h
```
