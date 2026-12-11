# 部署 Distributed System Fabric

Fabric 将静态部署扩展到多个执行域。在 Linux 上准备 OpenSSL 3 开发包，
在虚拟环境安装构建工具，然后运行 Fabric 参考流程。

```sh
python3 -m pip install -r requirements.txt
python3 examples/fabric/run.py --output build/fabric-reference
```

命令生成并独立核验部署，安装 SDK，通过已安装 CMake 包构建主备各角色，
运行受保护 UDP 配置恢复、原生异构机器人和短时故障运行。输出包含编译
及运行日志、装配摘要、角色结果、CTest XML 和故障运行记录。
有 AVR 和 Arm 工具链时用 `--emulated` 执行处理器仿真。
Linux 上已有虚拟 CAN 接口时可用 `--vcan NAME` 选择 SocketCAN。
[资格验证](../qualification/sdk5.md)

## 编译与核验

```sh
python3 tools/config/xlink_config.py examples/generated/deployment_fabric.yaml \
    --output build/deployment-v3 --target-cc controller=cc --target-cc console=cc
python3 tools/config/verify_deployment.py build/deployment-v3
```

`system-ir.json` 保存规范化部署，`manifest.json` 标识装配和产物，
`deployment.lock` 核对输出树。报告列出条件上界，资格计划指定产品需要
采集的证据。`--target-cc` 核验生成目标文件的 ABI。参考流程还链接
并运行所选 Host 角色。

### 服务、预算与故障域

Service 用静态端点组织应用接口。编译器解析引用、定宽布局、单位及版本。
格式 3 的字段还可声明原始整数范围和正有理比例。Codec 校验完整输入后才
修改输出。Schema 兼容性有方向，消费端范围须覆盖生产端，且线上布局与
单位相同。每条 Flow 仍绑定一个确切版本。

可靠 Flow 的备选场景须同时声明正向和反馈路径。资源申报指定 Owner、用途、
容量及预留。后台不能占用控制预留，诊断使用独立缓冲。编译器把源端释放抖动
计入时序并拒绝超出源龄或截止要求的场景。链路独立性通过拓扑和故障域报告核验。

## 组件装配

| 组件 | 合同 |
| --- | --- |
| `xlink::fabric` | 分域身份、IPC Record Link、共享缓冲租约、Flow 生命周期与配置事务 |
| `xlink::fabric_configuration_linux` | 产品私有目录中的持久决策日志和比较写入 |
| `xlink::fabric_evidence` | Owner 本地元数据、身份、因果、队列水位和有界导出 |

每个 Owner 使用独立的 System Runtime。可移植记录通道需要有界 try-enter
和 leave。初始化后发布绑定当前代次的收发句柄，消费方 Owner 调用 `rx_step`
派发记录。合并唤醒提示 Owner 检查队列。截止时间排他。回收前关闭新接纳，
排空已接纳的工作，取得两端和通知者的最后访问证明。Linux 进程间数据可
继续使用 `xlink::ipc_linux`，遵守相同本机 ABI 和共享时钟的前提。

产品配置授权、持久存储完整性及网络身份均由明确的 Provider 提供。已确认
的新作用域才可预置持久日志，产品须防止日志回退。协调器和参与方验证
计划、当前代次与事务阶段；参与方只在核验已安装部署后开放受影响 Flow。
Linux 样例用已有 Protected 信封传输命令和回执，演示丢回复、部分安装
及持久决策恢复。驱动或 DMA 的最后访问仍由相应平台 Provider 证明。

Studio 通过版本化的采集合同交换证据。驱动可以记录帧观察或交接完成，
应用记录实际采用。缺少时钟映射时仍保留可核实因果关系，跨设备时间区间
保持未知。[Trace 采集格式](../../tools/diagnostics/fabric-trace.zh.md)

## 从 SDK 4 迁移

安装消费者改用 `find_package(XLink 5 CONFIG REQUIRED COMPONENTS …)` 并重建。
Canonical、Compact 和 Protected 的线上编码继续使用。Host 编译器继续识别
输入格式 1 与 2。迁移到格式 3 时补充部署版本、权限主体、故障域图、
执行域身份、共享资源预留及主备路径。可靠 Flow 的正向与反馈路径使用同一
已准入装配。原格式 2 Studio 视图可读取 `studio-can.json`，SDK 5 交换
索引使用 `studio.json`。

Micro 仍可独立链接 Compact 发布组件。启用 Fabric 的产品须在选定目标
核验时序、资源、持久化和最后访问 Provider 合同。
[架构规范与不变量](../specification/distributed-system-fabric.md)
