# SDK 4 发布验收

软件发布审核将 SDK 3 冻结基线、CTest、ABI 交叉执行、编解码模糊测试与机器人接力记录绑定到本次提交和部署清单。报告中每一项保留原产物的摘要。CI 可签署 `software-ready`，产品签署还需要连续长稳记录与实板证据。[CI 入口](../../.github/workflows/ci.yml) · [验收程序](../../tests/qualification/release.py)

| 证据 | 可复查内容 |
| --- | --- |
| 基线 | 三份独立向量、18 份历史资源账本、九份参考二进制记录。 |
| System 与端口 | 四路径 Flow、服务预算、受控退役、非阻塞 Linux、两种 CMSIS MCU 交叉构建，以及 RTOS 仿真。 |
| 运行故障 | 持续后台压力下的控制采用、过期与损坏、回复丢失及唯一副作用、节点重启和旧代次拒绝。 |
| 真实长稳 | 同一程序进程以单调时钟连续运行 259,200 秒，持续记录存活、进度、计数、常驻内存和描述符。正常结束后封存。 |
| 实板 | 两类 STM32、物理 CAN、采样到实际采用、过载、DMA 最后访问、Bus-off、重启、切换、RPC 去重以及掉电。 |

## 准备长稳与实板输入

在稳定主机上从本次提交构建 `xlink_fault_campaign`，保存二进制、部署与完整提交号。在同一主机运行以下命令。程序退出、时钟间隔过大或失败时保留当前日志供排查。短时 `--seconds` 用于冒烟，生成的报告状态为 `smoke`。

```sh
python3 tests/qualification/soak.py run \
    --campaign build/host/tests/xlink_fault_campaign \
    --deployment build/generated-v4/manifest.json \
    --revision "$(git rev-parse HEAD)" --output build/soak
python3 tests/qualification/soak.py verify build/soak
```

板级计划可从 F407 Discovery 与 NUCLEO-G474RE 参考部署生成。参考控制路径的条件上界为 2,318 µs，目标期限为 5,000 µs。板级采集覆盖实际控制负载和恢复时序。[台架步骤](hil.md) · [参考部署](../../tests/hil/reference/deployment.yaml) · [English](en/sdk4.md)
