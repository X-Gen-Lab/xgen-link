# 节点消息与可靠交付

一个逻辑节点拥有一个 `xlink_messenger_t`。将节点接收回调设置为 `xlink_messaging_receive`，发送回调设置为 `xlink_messaging_emit_runtime` 并传入共享 runtime。发送提交仅在队列接纳后返回成功，业务回调由后续 `xlink_runtime_poll()` 执行。一个 owner 同时驱动 runtime 与各节点的 `xlink_messaging_poll()`，或使用 `xlink_executor_step()`。使用 `xlink_messaging_deadline()` 查询可睡眠的相对毫秒数。回调中的后续消息在外层调用返回后提交。

| 消息 | 发起入口 | 完成依据 |
| --- | --- | --- |
| DATA | `xlink_messaging_send()` | 普通单向发送在本地队列接纳时结束。可靠单播等待远端接纳后生成的 ACK。 |
| REQUEST | `xlink_request_async()` | 等待来自指定节点和服务端口的 RESPONSE。远端缓存处理结果，重试保持原事务身份。 |
| EVENT | `xlink_publish()` | 按静态主题表分发。可向单播、组或广播发布，可靠发布只发往一个单播目标。 |
| STREAM | `xlink_stream_write()` | 按块确认。每块由 4 字节小端起始字节偏移及业务数据组成。接收方用 `xlink_stream_read()` 解出借用视图。 |

请求、ACK 与响应都使用源节点自己的非零 32 位会话和 16 位序号。响应或 ACK 必须含一个类型为 `0x81` 的引用扩展，值依次为原始请求的 4 字节小端会话与 2 字节小端序号。发送端还核对远端、目的节点、服务端口、消息类型与认证策略。序号在一个会话内从零单调分配，65535 可用一次。之后新提交返回 `XLINK_EXHAUSTED`，产品等待已接纳工作结束，使用新的会话重新装配节点及对端。已发起的重传会沿用原序号。

## RPC 与重复执行

```c
xlink_send_options_t options = XLINK_SEND_OPTIONS_INIT;
options.complete = on_response;
options.context = application;
xlink_status_t status = xlink_request_async(
    client, bms_id, get_status_port, NULL, 0U, &options, now_ms, NULL);
```

`XLINK_OK` 表示框架已复制请求并接纳，完成回调最终收到一次结果。有效 RESPONSE 同时完成请求的协议交付。响应丢失时，客户端重发同一个请求。服务端根据源节点、会话、序号定位已接纳记录，核对服务端口、类型与保护标志后，发送原来缓存的响应与响应序号。经认证的重试由安全层使用新的安全计数器封装。普通公开调用、回调和工作区均由单一执行者访问。

服务回调收到借用的请求，以及归服务端协议工作区所有的输出缓冲。写入的有效长度不得超过提供的容量。返回 `XLINK_BUSY` 或 `XLINK_NO_SPACE` 表示本次尚未接纳，业务仍须处于可安全重试的状态。其他错误作为终态响应缓存，线上携带 `0x01` 扩展、长度 1、一个状态值及空载荷。成功响应直接携带业务字节。已接纳工作的回复遇到临时发送背压时，协议保留回复并按定时器再提交。

`pending_count` 限制本节点同时在途的可靠事务。每条各保留最多 `max_payload` 字节。每个接收历史槽各保留最多 `max_reply` 字节供重复请求重放。输送 ACK 的 DATA 同样消耗一条接收历史，使用纯 DATA 时可将 `max_reply` 设为零。接收时先预留反馈记录，再调用业务。历史容量用尽则施加背压。选择 `history_ms` 时计入对端最长事务寿命和允许的最大在途驻留，队列容量按该时间段的可靠业务量配置。

双方部署保证同一对端每次仅有一个在途操作时，启用 `stop_and_wait`。服务端在收到较新操作后即可复用先前结果槽，保留已经退休的序号界限。Tiny 因而可以用一个槽连续处理参数或 OTA 块。允许并发时，处理器在保留窗口内支持乱序，并对早于已退休界限的工作返回 `XLINK_DUPLICATE`。进程或 MCU 的易失存储在复位后清空。跨掉电的非幂等业务由产品保存操作 ID、结果或可核对的设备状态。

## 资源与恢复

- 调用 `xlink_messaging_requirements()` 获取目标 ABI 的工作区大小与对齐。初始化时配置描述符被复制。服务表、订阅表及回调上下文须稳定到销毁，工作区与这些对象使用不同的存储。
- 每个可靠操作首次成功发送时开始计时。普通固定重试间隔为 `retry_ms`。一次排队拒绝会安排至少 1 ms 后再试，此等待受初始绝对事务截止期约束。完成条件为成功回复、达到尝试次数、达到 `timeout_ms`、显式取消或终止错误。毫秒数按模 2³² 回绕，配置与两次服务间隔均须小于 2³¹ ms。
- `xlink_messaging_bind_peer()` 可显式配置已确认的对端会话。首次接纳的可靠或顺序敏感报文也可建立会话。已知对端发送不同会话的报文时，产品先核实启动代次、排空或取消旧事务，再显式换代。可通过 `xlink_messaging_limit_peer()` 安装每个远端的业务载荷和并发上限。对端限制可来自静态部署或经授权的发现信息。
- `xlink_messaging_cancel()` 结束本机等待并返回取消结果，远端已执行的业务由应用核对。停机时先停止新输入、解除 runtime 的节点回调并等待外层调用返回，再销毁 messenger。Advanced 和 Full 可查询 `xlink_messaging_stats()` 获取成功接纳量、重传、超时、重复报文及在途峰值。
- 服务对长操作的响应按业务合同定义。固件写块可以在 Flash 持久化后返回进度。实时遥测通常采用 best-effort DATA 或 EVENT。对最新值规则，静态订阅指定精确来源、端口、消息种类及 `latest_only`，同一会话只接受比最近值更新的序号。业务还可配置 `max_age_ms`，此时双方须使用约定的同步毫秒时间域，发送端设置 `options.timestamp`，在 `0x02` 扩展携带 4 字节小端时间戳。控制输出失效后的停机或降级策略由业务实现。
