# C SDK 接口参考

从 CMake 链接 `xlink::xlink`。应用按需包含公开头文件。下方声明、参数、单位和缓冲区寿命来自 Full 配置的 C11 SDK。安装包的 `xlink/config.h` 给出当前构建实际启用的能力。

| 我要做的事 | 从这里开始 |
| --- | --- |
| 装配节点、分配包槽、接收网络包 | {c:func}`xlink_runtime_requirements`、{c:func}`xlink_runtime_init`、{c:func}`xlink_runtime_ingress` |
| 建立 RPC、处理回复、推进定时器 | {c:func}`xlink_messaging_init`、{c:func}`xlink_request_async`、{c:func}`xlink_executor_step` |
| 独立解析或编码网络包 | {c:func}`xlink_wire_decode`、{c:func}`xlink_wire_encode` |
| 接入驱动、设备服务或拓扑 | [移植端口](porting.md)、[标准服务](services.md)、[有租期的路由](topology.md) |

(api-configuration)=
## 版本、状态与消息描述符

`xlink/xlink.h` 提供 Runtime、Messaging 和 Executor 入口。`xlink/config.h` 由构建生成，能力宏取 0 或 1。`xlink/types.h` 定义状态、消息种类和含借用数据的消息描述符。示例见[第一次运行](quickstart.md)。

```{public-header} xlink.h
```

```{public-header} config.h
```

```{public-header} types.h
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
