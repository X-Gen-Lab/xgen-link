# SDK 5 候选证据

## 重建 SDK 包

打包程序在 Linux 上使用 C11、C++17、Full Profile 需要的 OpenSSL 3
开发库及锁定的工程工具。以下命令从拥有候选提交的工作树执行。

```sh
python3 -m pip install --require-hashes -r dependencies/python-tools-linux-cp312.txt
revision=$(git rev-parse HEAD)
python3 tests/qualification/fabric_release.py build --revision "$revision" --output build/sdk5-package
python3 tests/qualification/fabric_release.py verify build/sdk5-package --revision "$revision"
```

两次构建使用独立解压的源码、构建及安装目录。打包程序对比文件清单及归档
字节。安装 SDK、格式 3 部署、按场景构建的长稳程序和独立故障夹具在 `xlink-sdk.tar.gz` 中。
源码在 `xlink-source.tar.gz` 中。CTest 报告及日志单独保存，记录实际
耗时和运行目录。重建报告绑定主机、工具与两份归档的摘要。跨运行器复现时，
在第二个隔离环境使用同一组锁定工具并比较归档摘要。

## 连续长稳

在能持续运行的 Linux 主机上，为部署的每个场景使用候选包对应的程序和部署清单。

```sh
mkdir -p build/sdk5-unpacked
tar -xzf build/sdk5-package/xlink-sdk.tar.gz -C build/sdk5-unpacked
for scenario in primary backup; do
  python3 tests/qualification/soak.py run --workload deployed --scenario "$scenario" \
    --campaign "build/sdk5-unpacked/qualification/deployed/$scenario" \
    --deployment build/sdk5-unpacked/deployment/manifest.json \
    --revision "$revision" --output "build/sdk5-soak/$scenario"
done
python3 tests/qualification/fabric_release.py verify build/sdk5-package \
  --soak build/sdk5-soak/primary --soak build/sdk5-soak/backup \
  --require-soak --output build/sdk5-soak-audit.json
```

运行器校验部署目录、运行中进程的 ELF、生成角色代次和实际路径，然后测量单进程的
单调时钟和启动时钟、每条 Flow 的业务计数、CPU、驻留内存及描述符。完整窗口要完成
至少 95% 的生成释放频率。每个场景需要连续 259200 秒。未封存日志和短时 smoke
保留待定状态。固定故障夹具继续提供故障路径证据。

主机参考程序链接安装 SDK 并执行两套生成角色。主备使用各自的路径 ID，经 Unix
数据报传送实际编解码记录，采用、请求副作用和事务回执各自计数。这是主机软件装配
证据。实板链路、IRQ、DMA、目标调度和掉电取证遵循物理台架合同。

产品板级包可以用 `build --workload-source <候选内源码目录>` 提供针对同一目标
部署的 Linux 观察程序。该目录应生成 `xlink_deployed_worker`，以部署清单和场景
作为位置参数，从实际运行角色读取代次和路径。标准输入为 `step` 和 `stop`。
标准输出首行报告 `system_ir_sha256`、`scenario`、以角色名为键的代次
`roles`、以十进制 Flow ID 为键的链路列表 `paths`。每次 `step` 回报同一
组 Flow ID 的累计业务完成数。具体计数应处在应用采用或事务业务完成边界。
未提供适用观察程序的板级包，其部署长稳门禁为 blocked。

## 物理验收

准备产品固件的 ELF 和链接 map、两种支持的 MCU 系列、CAN 收发器、单独
测量的 UART DMA 链路、可控电源和统一的校准采集时钟。参考实板为
STM32F407 Discovery 与 NUCLEO-G474RE。产品的格式 3 部署使用真实板级和
Flow 限值编译。软件参考部署采用 Host 合同，其结果适用于该模型。

```sh
python3 tests/hil/qualify.py --self-test
python3 tests/qualification/test_fabric_hil.py
python3 tests/qualification/fabric_release.py build --revision "$revision" \
    --deployment-source tests/hil/reference/deployment_fabric.yaml \
    --output build/sdk5-board-package
mkdir -p build/sdk5-board-unpacked
tar -xzf build/sdk5-board-package/xlink-sdk.tar.gz -C build/sdk5-board-unpacked
python3 tests/hil/acquire.py init --deployment build/sdk5-board-unpacked/deployment \
  --revision "$revision" --scenarios tests/hil/reference/scenarios.json \
  --output build/sdk5-lab
```

由生成的样板填写 `settings.json`。保存真实板卡标识、ELF、链接 Map、烧录后读回、
启动观测、构建来源、原始波形、校准、事件投影和资源水位。独立复核者用发布方已授权的
密钥签署同一份清单和采集摘要。 [台架合同](../../tests/hil/README.md)

```sh
python3 tests/hil/acquire.py seal --lab build/sdk5-lab --settings build/sdk5-lab/settings.json
python3 tests/hil/qualify.py build/sdk5-lab/manifest.json --evidence build/sdk5-lab \
  --independent-review review.json --review-signature review.sig --review-public-key trusted-reviewer.pem \
  --output build/sdk5-hil-audit.json
python3 tests/qualification/fabric_release.py verify build/sdk5-board-package --revision "$revision" \
  --soak build/board-soak/primary --soak build/board-soak/uart_standby \
  --hil-manifest build/sdk5-lab/manifest.json --hil-evidence build/sdk5-lab \
  --hil-review review.json --hil-review-signature review.sig --hil-review-public-key trusted-reviewer.pem \
  --require-product --output build/sdk5-product-audit.json
```

普通包核验输出 `package-verified`。严格模式 `--require-product` 同时要求包、原生回归、
每个生成场景的长稳和经过独立签署的物理证据。缺门禁时输出 `product-pending` 并以
状态码 2 退出。只有全部门禁通过才输出 `product-qualified`。

### 骄阳 F407 有限验证

2026 年 12 月 12 日用骄阳单板核对了 SWD 识别、CH340 枚举和 SRAM1
镜像构建。SWD 识别 Cortex‑M4，设备报告 1 MiB 内部 Flash，镜像的加载段
位于 DMA 可访问的 SRAM1。全片 Flash 读回时调试器提示当前探针疑似不受支持，
试验在 SRAM 加载前停止。实体 UART DMA 回显、停机及 Flash 前后对照仍待测。
双板 HIL 和板级长稳仍需各自证据。
[复现入口](../../examples/platform/stm32/README.zh.md) · [有限验证记录](../../tests/hil/evidence/sdk5-jiaoyang-limited.json)

[English](en/sdk5.md)

## 交付范围与证据

SDK 4 基线为 `122d8c5a4cf34b08b94a1e25b4c244529e93dc8f`（PR #19）。
原生基线 61 项、Micro 基线 7 项通过。候选 CMake 包使用 5.0.0，源码与包
的准确提交和摘要由重建报告记录。

| 工作项 | 实现和验证入口 | 证据范围 |
| --- | --- | --- |
| M1–M2 对象、System IR 与格式 3 | [架构规范](../specification/distributed-system-fabric.md) · [生成器合同](../../tests/integration/generator/fabric.py) | 主备及 Micro 场景、数值范围和 Schema 兼容验证、ABI 编译、可重复输出和锁校验 |
| M3 多执行域与共享缓冲 | [IPC API](../../include/xlink/fabric/ipc.h) · [共享池模型](../../tests/model/fabric_pool.py) | 单 Owner FIFO／Latest、代次、最后访问、8,000 条真实线程 COPY、锁外回调 |
| M4–M5 准入、主备、故障隔离 | [准入验证器](../../tools/config/verify_deployment.py) · [生命周期合同](../../tests/contract/test_fabric_lifecycle.c) | 资源、反馈、共同故障及条件时序，原期限与旧代次拒绝，板级最后访问由 Provider 证明 |
| M6 配置和持久恢复 | [配置合同](../../tests/contract/test_fabric_configuration.c) · [受保护 UDP 参考](../../examples/fabric/control.c) | 真实文件日志和本机 UDP；断线、回复丢失、部分安装、重启及撤权合同 |
| M7 Trace 与 Studio | [交换合同与参考消费者](../../tools/diagnostics/fabric-trace.zh.md) | 真实 C 导出、生产者权限、因果关系、时钟区间、溢出和编译部署摘要核对 |
| M8 参考系统 | [一键验证入口](../../examples/fabric/run.py) | 生成角色本机运行、保护控制事务、UART／IPC 故障工作负载、原生和 MCU 仿真机器人 |
| M9–M10 质量和包 | [重建与资格入口](../../tests/qualification/fabric_release.py) | 安装 SDK、源归档和格式 3 装配可核验，绑定最终提交的连续与物理资格门禁另有证据 |

### 资源与时序

以相同工具链重新链接并执行 13 份受构建输入影响的 AVR 与 Cortex-M0
参考账本。记录的 Flash、静态 RAM、观察栈和链接闭包逐项一致。Micro
的既有 Compact 发布组件保持相同依赖。新增 Fabric 夹具的工作负载包括
IPC、共享池和 Flow 生命周期，表中栈为软件仿真观测值。

| 目标 | Flash | 静态 RAM | 观测栈 |
| --- | ---: | ---: | ---: |
| Cortex-M0 | 6,712 B | 350 B | 416 B |
| ATmega644P | 14,170 B | 672 B | 293 B |

在参考主备装配声明的负载、驱动、调度与时钟条件下，`display_speed`
的预算为 1,900 µs，截止和最大源龄为 5,000 µs。目标实测时序需对同一
部署取证。使用[目标夹具](../../tests/resources/fabric/measure.py)复现
链接、仿真和栈观察。

### 独立审查

- 固定基线的令牌突发窗口曾掩盖长期供给不足。修复按实际令牌补充率
  检查稳态服务，保留基线失败输入和通过修复后编译入口的回归。
- 格式 3 曾漏算源端释放抖动。旧行为在 4,000 µs 源抖动时仍接受 5,000 µs
  期限。修复后时序报告绑定该项并在原入口拒绝，独立验证器也重算。
- 参与者的持久写入可能跨越权限窗口。修复在时钟重采样后重新验证权限，
  针对已持久提交且权限到期的情况测试保持关闭及同计划恢复。
- 故障注入、双成员有限状态模型和共享池有限状态重放记录各自的适用范围。
  物理共享内存、DMA、时钟同步与板级掉电证据由产品验收补齐。

### 资格边界

72 小时门禁需候选包的实际连续运行封存。物理门禁需指定板卡、链路和
测量设备。外部 Studio 由部署方使用 SDK 版本化交换合同接入。旗舰参考的
各可执行路径提供组合软件证据，完整异构产品在现场的跨板安装、主备切换、
实时时效与功能安全仍需系统验收。

后续 SDK 6 的自适应部署、SDK 7 的弹性 Fabric 与 SDK 8 的平台生态需要
以 SDK 5 实际部署和故障数据为依据。

板级样例的 CAN 主路和 UART 备路分别得到 2,376 µs 和 4,650 µs 的
条件上界。主备各两个 Cortex-M4 角色通过 ABI 编译。两路共享信号参考与
板端，UART 上界以最低 4.8 Mbaud、8N1 的声明和核算的 RPC 流量为前提。
最后访问未知或共同故障发生时，入口保持关闭。

Linux IPC 的进程在创建 POSIX 队列时中断，可能留下未完成初始化的名字。
复用该端口的部署为每次启动代次分配独立名字，在初始化完成后公布。
回收残留对象需要已确认的部署所有权。执行时钟故障时，待退役存储保留到
平台提供最后访问证明。
