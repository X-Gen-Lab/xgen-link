# M2 · 本地通信内核

XLink Next 的首个生产组件是可独立链接的 C11 库 `xlink::kernel`。在同一 Runtime 内，节点通过静态 Flow 寻址，提交者把载荷复制到该 Flow 专用的槽，单一执行者在后续步进中调用目标端点。运行时的节点状态、槽和载荷存储均由调用方提供。同芯片本地路径产生零个物理帧。[English](en/m2-kernel.md) · [公开 C 接口](../zh/api.md#api-kernel) · [M1 的三种表示](m1-results.md)

![提交者的四个速度字节交给 Flow 专用槽。单一执行者随后步进，把槽中的只读视图借给目标端点，回调返回后槽可以再用。](figures/m2-local.svg)

## 运行与接入

在仓库根目录构建本地内核和主机示例。纯库构建需要 CMake 3.21 或以上和 C11 编译器。运行下列验收测试还需 Python 3.10 或以上，以及验证安装包所用的 C++17 编译器。[可运行的本地部署](../../examples/multi_node/main.c)

```sh
cmake -S . -B build/kernel -DXLINK_BUILD_TRANSPORT=OFF -DXLINK_BUILD_EXAMPLES=ON -DXLINK_BUILD_TESTS=ON
cmake --build build/kernel
./build/kernel/examples/xlink_kernel_local
ctest --test-dir build/kernel --output-on-failure --no-tests=error
cmake --install build/kernel --prefix "$PWD/build/kernel-sdk"
```

示例中，节点 `0x0101` 把 4 B 速度样本提交给节点 `0x0102` 后立即清零源数组。执行者在本地时刻 1,200 µs 交付样本，此时距离 5,000 µs 截止时刻还有 3,800 µs。终端输出来自接收回调保存的值。

```text
flow=70001 sequence=16909060 linear=-123 mm/s angular=45 mrad/s
```

独立应用将安装前缀传给 `CMAKE_PREFIX_PATH`，在源码中包含 `<xlink/runtime/kernel.h>`，再链接本地内核。只申请 `kernel` 组件时，链接依赖止于本地投递。[安装包配置](../../cmake/XLinkConfig.cmake.in)

```cmake
find_package(XLink 2 CONFIG REQUIRED COMPONENTS kernel)
target_link_libraries(app PRIVATE xlink::kernel)
```

## 静态装配与交付

| 谁持有 | 需要提供的资源 | 保留到何时 |
| --- | --- | --- |
| 部署 | 单一非零地址域、节点 ID、每条 Flow 的 ID、源和目标节点及端点、操作种类、流量类别、Schema、精确字节数、处理器与上下文 | 配置和静态表直到 `xlink_kernel_deinit` 成功 |
| 运行时 | 零初始化的 `xlink_kernel_t`、该实例专有的节点状态、与 Flow 同序的槽及互不重叠的可写缓冲 | 各实例独立。每个 RPC 槽另配一份 `xlink_kernel_rpc_t`。每条定时 Flow 另配一个 u64 截止时刻 |
| 提交者 | 源和目标的当前代次，以及符合 Flow 的身份和载荷。零长度 Schema 可以提交空指针 | `xlink_kernel_submit` 成功返回时即可复用输入。SAMPLE 可替换该 Flow 尚未投递的旧样本 |
| 接收端 | 回调参数中已绑定的 Flow 与只读消息视图 | 保留至回调返回。跨任务使用时，先复制所需字节、身份和时限，在最终采用前再次检查时间 |

`xlink_kernel_init` 先检查整份清单及各槽容量，全部通过后节点进入 UNBOUND。部署方统一分配 Flow ID，每个内核检查本表内 ID 唯一。提交按该 ID 寻址。同一对端点和同一操作可以配置多条 Flow，各有自己的 Schema、流量类别、额度和序号游标。[静态对象模型](003-object-model.md) · [头文件](../../include/xlink/runtime/kernel.h)

产品用 `xlink_kernel_bind` 为各节点发布可信、非零且严格增加的代次。单个 Runtime 可直接初始化。发布多个 Runtime 时，部署方串行调用 `xlink_kernel_check_partition`，传入已有和拟加入的全部清单。同一地址域的节点 ID 重复时返回 `XLINK_DUPLICATE`，原实例继续工作。检查覆盖清单内预留的全部本地节点，包括 UNBOUND 节点。M3 清单末尾可显式声明远端引用，这些引用不取得本地地址所有权。[逻辑寻址](004-addressing.md) · [M3 对端接入](m3-transport.md)

节点在原 Runtime 独立换代时可以保留清单。跨 Runtime 迁移地址时，先排空旧节点并撤回旧所有者的提交权限。已初始化实例的节点名单在销毁前固定。重装受影响的清单时，保留所有兄弟节点的地址归属，随后用完整的新部署再次检查。

**SAMPLE。** 提交 u32 序号。相同序号返回 `XLINK_DUPLICATE`，旧值或恰跨半区返回 `XLINK_DENIED`，超出该 Flow 的最大前进量返回 `XLINK_EXHAUSTED` 并需要可信重绑。部署须用最大发布速率、最长观察间隔和旧样本驻留证明窗口有效。时效合同以本地单调微秒表达，调用方从源采样时间算出绝对截止。定时 Flow 在接纳时和端点回调前比较时钟，达到截止时刻即过期。无定时能力的 Flow 可省去截止存储和时钟读取。[序号合同](006-identity.md) · [时间合同](013-time-model.md)

**REQUEST 与成功 RESPONSE。** 消息保留消息 ID、请求方代次和事务 ID。REQUEST 的请求方代次与源一致，RESPONSE 中该代次与目标一致，成功结果为零。RPC 槽已有待交付记录，或回调正持有该槽时，进一步提交收到 `XLINK_BUSY`。同一个业务可以使用独立的请求 Flow 和回复 Flow。服务执行、响应关联与结算属于事务所有者。[消息语义](005-message-semantics.md)

主机主循环、FreeRTOS 任务和 Zephyr 线程可以各自持有同一种本地内核。两个 RTOS 示例各从自己的队列读取两个事件，由内核所属任务依次向对端发送 1 B 样本，每次步进一项，校验双向交付后停机。队列和唤醒归对应 OS。产品的中断和驱动完成由部署另行验证。[FreeRTOS 示例](../../examples/multi_node/freertos) · [Zephyr 示例](../../examples/multi_node/zephyr) · [共同的运行时所有者](../../examples/multi_node/owner.c)

## 步进与停机

一次 `xlink_kernel_step` 最多消耗给定数量的工作项，并写回实际数量。一个工作项可以投递或丢弃一条记录，也可以把一个已排空的节点推进到 DRAINED。执行者轮转检查各槽和节点，端点从静态 Flow 读取 CRITICAL、REALTIME、TRANSACTIONAL 或 BACKGROUND 类别。产品为回调执行时间给出上界，才能把工作项数换算为主循环耗时。[执行合同](012-execution-model.md)

设 F 为 Flow 数、N 为节点数。提交最多比较 F 个 ID，再复制固定长度的载荷。`xlink_kernel_ready` 最多检查 F + N 个位置。预算为 B 的一次步进最多检查 (B + 1) × (F + N) 个位置，零预算免扫描。回调中递归步进返回 `XLINK_BUSY`，工作数为零。在回调中向另一有空间的 Flow 提交工作时，下一端点仍由执行者在当前回调返回后调用。[执行器实现](../../src/runtime/kernel.c)

| 节点阶段 | 运行时可观察到的行为 |
| --- | --- |
| UNBOUND → ACTIVE | 成功绑定后才可提交或接收。失败绑定保留原有状态与其他节点的额度 |
| ACTIVE → QUIESCING | `xlink_kernel_quiesce` 关闭该节点两个方向的新工作。步进取消尚未交付且涉及这次绑定的副本。已在执行的回调持有其视图到返回 |
| QUIESCING → DRAINED | 执行者继续推进，直到该节点的在途本地槽和回调全部释放。其他活动节点的独立 Flow 仍可工作 |
| DRAINED → UNBOUND | 用原代次调用 `xlink_kernel_unbind`。同址再次激活须给出更高的代次。所有节点解绑后方可释放 Runtime |

从回调中请求停止也是合法的。先返回使借用结束，再继续步进，最后解绑。把节点置为 QUIESCING 后立即释放工作区会违反所有权合同。运行时销毁与重新初始化之间，产品隔离旧调用者，并保证新代次的唯一性。[生命周期](015-lifecycle.md) · [生产内核合同测试](../../tests/contract/test_kernel.c)

## 目标资源与验证范围

主机互操作测试把生产内核交付的六份回调视图，与从 M1 固定字节解码的逻辑记录逐字段比较。四条 SAMPLE 的载荷长度分别为 0、4、8、256 B，另两条为 REQUEST 与成功 RESPONSE。再用高位非零的代次和事务标识、最大 u32 样本序号重跑，检查身份宽度。[六组互操作对照](../../tests/integration/test_kernel_vectors.py)

单节点镜像有两个端点和一条免时钟的 SAMPLE。调用方从 8 B 输入单元取出序号和 4 B 速度载荷，复用输入，随后验证投递、拒绝重复、停机和排空。另一个 Cortex-M0 镜像运行上方的双节点定时示例。链接映射统计各镜像的完整 Flash 和静态 SRAM。simavr 与 QEMU 记录对应路径的最低栈指针。[叶节点固件](../../tests/integration/kernel/leaf.c) · [ATtiny85 原始记录](../../tests/integration/kernel/avr.json) · [Cortex-M0 两个镜像的原始记录](../../tests/integration/kernel/arm.json)

下表按当前 SDK 重新链接同一组本地内核工作负载。M2 首次交付时，ATtiny85 镜像为 5,010 B Flash、86 B 静态 SRAM、83 B 观测栈。[M2 发布时的测量](https://github.com/X-Gen-Lab/xgen-link/blob/d23b14620e0add5f94c951b6b53a079e44316471/docs/specification/m2-kernel.md)

| 独立镜像 | Flash（B） | 静态 SRAM（B） | 观测栈（B） | SRAM 扣除静态区与观测栈后（B） |
| --- | ---: | ---: | ---: | ---: |
| M1 Compact 编解码，ATtiny85 | 2,268 | 133 | 145 | 234 |
| M2 单节点，ATtiny85 | 5,230 | 88 | 89 | 335 |
| M2 单节点，Cortex-M0 | 3,760 | 72 | 200 | 16,112 |
| M2 双节点定时，Cortex-M0 | 3,692 | 128 | 204 | 16,052 |

ATtiny85 的 88 B 静态区包括 Flow 27 B、槽 15 B、部署配置 15 B、节点 12 B、输入单元 8 B、Runtime 5 B、复制载荷 4 B、测试回调计数 1 B 和对齐 1 B。M0 为这颗 512 B 器件配给通信区 112 B、栈 128 B，本镜像分别低于分配值 24 B 和 39 B。余下 335 B 覆盖应用 128 B 和余量 144 B 后还有 63 B。[M0 资源分配](011-resource-model.md)

M1 Compact 镜像测量线上编码和解码，其中 126 B 静态区归属于表示和配置。三份 M2 镜像测量本地交付。两个 Arm 示例经过各自的测试路径和链接段裁剪，Flash 差值无法给出增加一个节点的成本。加入物理驱动、中断嵌套或其他应用回调后，部署方应重测整条路径。[M1 比较实验](m1-results.md)

安装 AVR GCC、avr-libc、simavr 开发包、Arm GNU 裸机工具链和 QEMU 的 micro:bit 模型后，在仓库根目录重建。每个镜像保留 ELF 和 map。两份 JSON 记录实际工具链、构建输入和栈观测，Arm 文件中的 `two_node` 对应双节点示例。CI 还用 TI 工具链运行同一单节点固件，覆盖 16 位 MSP430 ABI。[测量入口](../../tests/integration/kernel/measure.py) · [目标 CI 任务](../../.github/workflows/ci.yml)

```sh
python3 tests/integration/kernel/measure.py all --output build/m2-kernel
```

M2 的验收覆盖本地 COPY、静态装配回滚、多实例与多节点隔离、步进预算、代次和回调寿命。M3 负责物理链路的调度、背压和驱动完成。M4 负责端到端重试、去重与可靠事务。M8 在产品台架上测量 IRQ/DMA 排空、真实链路时延和应用余量，当前三行 M2 结果只覆盖模拟器上的本地工作负载。[M0 里程碑](README.md)
