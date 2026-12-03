# C SDK 接口参考

这里的类型、返回值和缓冲区约束取自 Linux 安装包的公开 C 头文件，构建文档时启用可选 Linux 安全端口。独立工程通过 `find_package(XLink 2 CONFIG REQUIRED COMPONENTS …)` 选择组件。

(api-base)=

## 状态与绑定要求

`xlink/base/status.h` 提供各组件共用的结果类型。`xlink/base/requirements.h` 定义静态映射的信任、认证和源时标要求。组件在其消费入口检查能够兑现的合同。

```{public-header} base/status.h
```

```{public-header} base/requirements.h
```

(api-kernel)=

## 本地运行时

链接 `xlink::kernel`，包含 `<xlink/runtime/kernel.h>`。部署持有节点表、Flow、缓冲和时钟。内核接纳后持有一份副本，执行者控制回调的发生时刻。[本地交付与生命周期](specification/m2-kernel.md)

```{public-header} runtime/kernel.h
```

(api-codec)=

## Canonical 与 Compact 编解码

链接 `xlink::codec`。Canonical A 处理一份完整的逐跳记录及其内外两层 CRC。Compact 按固定布局处理一个八字节样本。两者均可在没有运行时或 CAN 驱动的程序中使用。[表示选择与向量](specification/m1-results.md)

```{public-header} codec/canonical.h
```

```{public-header} codec/compact.h
```

```{public-header} codec/protected.h
```

(api-transport)=

## 单跳 CAN 传输与预算

链接 `xlink::transport`。输入是已经成形的记录或 CAN 帧。该组件负责帧映射、逐通道调度、接收重组和实时准入计算，可单独用于 MCU 端口或主机工具。[发送、重组与最后访问](specification/m3-transport.md)

```{public-header} bindings/can/frame.h
```

```{public-header} transport/tx.h
```

```{public-header} transport/rx.h
```

```{public-header} transport/budget.h
```

(api-endpoint)=

## 本地 Flow 与单跳端点

链接 `xlink::endpoint`。端点组合 kernel、codec 和 transport，验证静态 Flow 并将已接纳记录送入本地槽。固定发布端还可把一帧 Compact 遥测交给同步复制驱动。[端点接入与工作区](porting.md)

```{public-header} runtime/endpoint.h
```

```{public-header} bindings/can/publisher.h
```

(api-messaging)=

## 可靠事件、RPC 与有界 Stream

链接 `xlink::messaging`。一个本地节点的发起、反馈和流使用同一身份分配器。运行时每次推进消耗明确工作预算，发送回调在返回成功前完成复制。历史、流块和本地邮箱由调用方分配。[可靠交付合同](specification/m4-delivery.md)

```{public-header} messaging/port.h
```

```{public-header} messaging/delivery.h
```

```{public-header} messaging/stream.h
```

(api-messaging-can)=

## 可靠消息的 CAN 适配器

链接 `xlink::messaging_can`，将预配置的消息端点接到 Canonical 单跳通道。驱动和传输的队列仍由它们的执行者推进。[端点与传输的完成边界](specification/m4-delivery.md)

```{public-header} messaging/can.h
```

(api-network)=

## 静态路由与组播

链接 `xlink::network`。部署提供 Flow、路由、组和调用方缓冲。路由器固定每条已接纳记录的出口及期限，并先预留组播所需的分支槽和去重项。[路由装配](specification/m5-network.md)

```{public-header} network/router.h
```

(api-network-can)=

## 路由器的 CAN 适配器

链接 `xlink::network_can`，按已安装的通道和代次连接路由器。原始发送接口保留路由器给出的信封。起点适配器给新业务消息配置初始跳数。[逐跳传输](specification/m5-network.md)

```{public-header} network/can.h
```

(api-gateway)=

## 跨域 RPC 网关

链接 `xlink::gateway`。安装完整代理图、明确的业务授权和独立的 M4 绑定。调用方提供关联槽及回复所需缓冲。[代理授权与结算](specification/m5-network.md)

```{public-header} network/gateway.h
```

(api-socketcan)=

## Linux SocketCAN 端口

链接 `xlink::socketcan_transport`，包含 `<xlink/ports/linux/socketcan.h>`。非阻塞读写使用调用方已打开的文件描述符。[端口装配与验证](porting.md)

```{public-header} ports/linux/socketcan.h
```

(api-time)=

## 可信时间与窗口计算

链接 `xlink::time`。调用方提供可信观测和时钟代次，模块计算偏移区间、年龄上界与保守预约。[时间证据](specification/013-time-model.md)

```{public-header} time/clock.h
```

(api-security)=

## 安全关联与重放检查

链接 `xlink::security`。每个方向绑定实际密钥的 nonce 域和活动代次。密码及持久化提供者兑现各自同步调用与最后访问合同。[信任模型](specification/014-security-model.md)

```{public-header} security/session.h
```

(api-management)=

## 授权快照与发现候选

链接 `xlink::management`。已安装的版本接受完整授权查询。发现观测只写入容量有限的独立候选表。[快照发布](specification/m6-assurance.md)

```{public-header} management/snapshot.h
```

(api-assurance)=

## 认证接纳与采用复核

链接 `xlink::assurance`。接收方结合安全关联、时钟观测与当前策略检查应用队列的接纳及采用。[可信样本](specification/m6-assurance.md)

```{public-header} security/assurance.h
```

(api-security-linux)=

## Linux 密码和持久计数

启用 `XLINK_BUILD_SECURITY_LINUX` 并链接 `xlink::security_linux`。端口通过 OpenSSL 3 进行 ChaCha20-Poly1305 运算，向已打开的私有目录提交计数上界。[Linux 恢复](specification/m6-assurance.md)

```{public-header} ports/linux/security.h
```
