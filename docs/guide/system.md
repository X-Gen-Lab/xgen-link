# System Runtime 与确定性执行

应用继续使用 `xlink_publish`、`xlink_event_send`、`xlink_rpc_call` 和 Stream API。System 把应用 Runtime、链路和端口按静态表装配到同一个执行者。在产品代码中，Flow ID 是业务与部署的连接点。不同路径要分别通过容量、时序与信任准入。

## 启动、执行与停止

| 阶段 | 执行者做什么 |
| --- | --- |
| `init` | 核对阶段、任务、存储及激活代次。调用方持有所有工作区。 |
| `start` | 依赖优先启动端口、链路和应用。失败时逆序退役所有已尝试的阶段。 |
| `poll` | 按期限与服务级别推进有界工作。CPU 成本、工作项、收记录和发记录分别计费。 |
| `stop` | 依次关闭准入、排空、确认最后访问和归还资源。每一阶段得到明确结果后再推进。 |

执行者可以用 `xlink_system_wake` 接收已从 ISR 或 OS 上报移交的就绪提示。驱动先校验自身连接代次和完成票据。`next_us` 是同一单调时钟上的下一次计划唤醒。接收到 CPU 或时钟故障后，停止正常工作，进入受控退役。[接口](../zh/api.md) · [端口合同](../adr/sdk4.md)

## 同一条 Flow 的四种路径

```sh
cmake -S . -B build/system -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/system --target xlink_system_demo
./build/system/examples/xlink_system_demo
```

```text
local flow=1001 value=23 virtual_age_us=0
can flow=1001 value=23 virtual_age_us=11
uart flow=1001 value=23 virtual_age_us=4
udp flow=1001 value=23 virtual_age_us=0
```

示例用独立的控制和后台槽，持续提交后台样本，并从实际应用回调读取控制采用时间。数值来自示例的虚拟时钟。物理时延取决于编译得到的预算、驱动承诺及板级测量。

[部署编译](deployment.md) · [实板验收](../qualification/hil.md) · [English](en/system.md)
