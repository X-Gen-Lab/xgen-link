# C SDK 接口参考

这里的类型、返回值和缓冲区约束取自 Linux 完整安装包的公开 C 头文件。独立工程通过 `find_package(XLink 5 CONFIG REQUIRED COMPONENTS …)` 选择组件。

(api-base)=

## 状态与绑定要求

`xlink/base/status.h` 提供各组件共用的结果类型。`xlink/base/requirements.h` 定义静态映射的信任、认证和源时标要求。组件在其消费入口检查能够兑现的合同。

```{public-header} base/status.h
```

```{public-header} base/requirements.h
```

(api-runtime)=

## 应用运行时

链接 `xlink::runtime`，包含 `<xlink/xlink.h>`。应用分配运行时与生成的配置表，由一个执行者提交 Flow、推进工作并收尾。[应用装配](quickstart.md)

```{public-header} xlink.h
```

```{public-header} runtime/system.h
```

```{public-header} runtime/system_runtime.h
```

```{public-header} runtime/records.h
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

## 记录交接与时限预算

`xlink::transport` 根据有界阻塞和干扰计算响应上界。记录接口给 UART 和 UDP 提供统一的借用视图与接纳返回值。[单跳传输与时间合同](specification/009-transport.md)

```{public-header} transport/budget.h
```

```{public-header} transport/record.h
```

(api-can)=

## CAN 帧、调度和重组

`xlink::can_frame` 提供帧布局、DLC 映射和重绑屏障。`xlink::can` 管理 CAN 通道、帧调度、重组与驱动交接。[逐帧时限与最后访问](specification/m3-transport.md)

```{public-header} bindings/can/frame.h
```

```{public-header} bindings/can/tx.h
```

```{public-header} bindings/can/rx.h
```

(api-endpoint)=

## 本地 Flow 与单跳端点

链接 `xlink::endpoint_can` 将验证后的 CAN 记录接入本地 Flow。固定 Compact 发布端可独立链接 `xlink::can_publisher`，把一个样本交给同步复制驱动。[端点接入与工作区](porting.md)

```{public-header} bindings/can/endpoint.h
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

```{public-header} bindings/can/messaging.h
```

(api-network)=

## 静态路由与组播

链接 `xlink::network`。部署提供 Flow、路由、组和调用方缓冲。路由器固定每条已接纳记录的出口及期限，并先预留组播所需的分支槽和去重项。[路由装配](specification/m5-network.md)

```{public-header} network/router.h
```

```{public-header} network/failover.h
```

(api-network-can)=

## 路由器的 CAN 适配器

链接 `xlink::network_can`，按已安装的通道和代次连接路由器。原始发送接口保留路由器给出的信封。起点适配器给新业务消息配置初始跳数。[逐跳传输](specification/m5-network.md)

```{public-header} bindings/can/network.h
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

(api-uart)=

## UART 字节流绑定

链接 `xlink::uart`。每次输入报告消费前缀，完整记录在上层可用后提交。配置须为收发暂存及驻留提供上界。[UART 定界与中止](guide/links.md)

```{public-header} bindings/uart/uart.h
```

```{public-header} bindings/rs485/rs485.h
```

```{public-header} bindings/spi/spi.h
```

```{public-header} ports/stm32/uart_dma.h
```

```{public-header} ports/stm32/can.h
```

(api-udp)=

## UDP 数据报绑定

链接 `xlink::udp`。每个数据报是一条记录，上限由调用方配置。接纳忙时用同一份记录重试。[UDP 路径与所有权](guide/links.md)

```{public-header} bindings/udp/udp.h
```

(api-record-io-linux)=

## Linux 记录端口

链接 `xlink::record_io_linux`，使用产品持有的非阻塞串口和 UDP 描述符。[Linux 端口使用](guide/links.md)

```{public-header} ports/linux/record_io.h
```

```{public-header} ports/linux/executor.h
```

```{public-header} ports/linux/ipc.h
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

```{public-header} management/reconfigure.h
```

```{public-header} diagnostics/trace.h
```

(api-assurance)=

## 认证接纳与采用复核

链接 `xlink::assurance`。接收方结合安全关联、时钟观测与当前策略检查应用队列的接纳及采用。[可信样本](specification/m6-assurance.md)

```{public-header} assurance/admission.h
```

(api-security-linux)=

## Linux 密码和持久计数

启用 `XLINK_BUILD_SECURITY_LINUX` 并链接 `xlink::security_linux`。端口通过 OpenSSL 3 进行 ChaCha20-Poly1305 运算，向已打开的私有目录提交计数上界。[Linux 恢复](specification/m6-assurance.md)

```{public-header} ports/linux/security.h
```

## 分布式执行、配置与证据

`xlink::fabric` 提供有界跨域队列、共享缓冲租约、Flow 门禁和配置事务。
Linux 持久配置日志位于 `xlink::fabric_configuration_linux`。
`xlink::fabric_evidence` 负责有界诊断和因果事件。

```{public-header} fabric/identity.h
```

```{public-header} fabric/ipc.h
```

```{public-header} fabric/lifecycle.h
```

```{public-header} fabric/pool.h
```

```{public-header} fabric/configuration.h
```

```{public-header} ports/linux/fabric_configuration.h
```

```{public-header} fabric/evidence.h
```
