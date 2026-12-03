# 把一个 CAN 接口接入运行时

先确定接口上有哪些静态 Flow、发送者与接收者、CAN ID 和流量上限，再给每个方向配槽。以下流程适用于一个执行者管理一个接口的 MCU 主循环、RTOS 任务或 Linux 事件循环。为逻辑节点收发链接 `xlink::endpoint`，已经持有编码记录的端口可直接链接 `xlink::transport`。

## 选择表示并分配工作区

已知的四字节速度样本可以选 Compact。部署清单把扩展 CAN ID 与可信发送者、接收端点、代次和 Schema 绑定，帧携带四字节序号和四字节样本。Canonical A 在逐跳记录中携带显式身份和长度，Classic CAN 和 CAN FD 每个分段分别最多承载 4 B 和 60 B 记录。长度超过本通道预算时，提交者收到拒绝并保留输入。[编码选择](specification/m1-results.md) · [单通道预算](specification/m3-transport.md)

为每个通道声明最大记录长度、允许同时活动的记录数、缓冲容量、期限及到达包络。按窗口、旧帧最长驻留和静默时段校验短序号可用范围。可信映射与时效要求在启用通道前验证。资源受限的单流遥测发布者可选用同步复制端口。[静态叶节点与实测占用](specification/m3-transport.md)

## 将事件交给单一执行者

| 何时 | 所有者的动作 |
| --- | --- |
| 驱动报告可写 | 通知 {c:func}`xlink_transport_tx_writable`，用有界步数调用 {c:func}`xlink_transport_tx_step`。驱动返回忙时，同一通道保留原帧进度，等待下一次可写事件。 |
| 硬件报告最后一次读取完成 | 对于异步借用，归还原接口签发的完整票据，调用 {c:func}`xlink_transport_tx_complete`。产品的 IRQ 或 DMA 通知先送到接口所有者。 |
| 收到完整物理帧 | 调用 {c:func}`xlink_transport_rx_feed` 并查看 `consumed`。已消费的末帧可交还驱动。若上层忙，接收槽保留完整记录，执行者在可写时调用 {c:func}`xlink_transport_rx_service`。 |
| 准备休眠或收到定时器事件 | 登记唤醒兴趣，再用 {c:func}`xlink_transport_tx_next` 和 {c:func}`xlink_transport_rx_next` 检查最早唤醒时刻。按原始截止时刻服务，包括停止收帧的通道。 |

接收记录经过端点接纳后，由 {c:func}`xlink_kernel_step` 稍后调用本地处理器。处理器借用数据直到返回，需要跨任务保留时先复制。停止时关闭新提交，排空驱动、IRQ/DMA 和完成回调，两端确认旧帧驻留上界后再换代复用通道。[执行合同](specification/012-execution-model.md) · [停止与重绑](specification/015-lifecycle.md)

FreeRTOS 和 Zephyr 示例各用 OS 队列提交两个事件。唯一执行者从队列取出事件，在两个本地节点之间分别交付一个 SAMPLE，随后排空。示例链接同一 `xlink::kernel`。任务和队列的存储由端口工程提供。[FreeRTOS 多节点示例](https://github.com/X-Gen-Lab/xgen-link/tree/main/examples/multi_node/freertos) · [Zephyr 多节点示例](https://github.com/X-Gen-Lab/xgen-link/tree/main/examples/multi_node/zephyr) · [CI 复验命令](https://github.com/X-Gen-Lab/xgen-link/blob/main/.github/workflows/ci.yml)

## 在 Linux 上复验单跳

Linux 端口 `xlink::socketcan_transport` 借用已配置的 CAN_RAW 描述符，使用原始 transport 收发帧。下方测试另外链接 endpoint，把记录交付给本地节点。应用负责接口配置、事件循环和关闭顺序。普通主机测试使用数据报模拟核对 Linux 帧 ABI。要通过完整 SocketCAN 内核路径收发，可在已启用的 `vcan0` 上运行下列程序。该接口需支持 CAN FD，MTU 为 72 B。

```sh
cmake -S . -B build/check -DXLINK_BUILD_TESTS=ON
cmake --build build/check --target xlink_transport_socketcan
./build/check/tests/xlink_transport_socketcan vcan0
```

两端以 Canonical 交付 256 B 业务数据，Classic CAN 用 76 帧，CAN FD 用 6 帧。4 B Compact 样本用一个 Classic 帧。产品台架还需测量控制器邮箱阻塞、错误重发、IRQ/DMA 排空和控制任务采用时刻，才能签署整机时限。[M3 证据与复现命令](specification/m3-transport.md)

## 从 Rust 接入 Compact

`bindings/rust/` 的 `xlink-codec` crate 使用已安装的 C Codec。`Sample` 提供 u32 序号和四字节载荷。编码写入调用者的八字节数组，解码结果借用原始输入。准备好本机 SDK 后可运行离线合同测试。[Rust 绑定](https://github.com/X-Gen-Lab/xgen-link/tree/main/bindings/rust)

```sh
XLINK_SDK_DIR="$PWD/build/first-sdk" cargo test --locked --offline --manifest-path bindings/rust/Cargo.toml
```
