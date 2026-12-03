# XGen Link 开发手册

一台主机怎样通过 CAN 和串行链路查询另一块板上的节点？同一块 MCU 上的两个节点又怎样交换消息？从这两次设备查询开始，认识 XGen Link 的 C11 运行时、Wire v1 和端到端交付。

```{figure} figures/network.svg
:alt: 节点 1 经 Classic CAN、中继和串行链路查询节点 10。节点 10 另经本地队列查询同一设备上的节点 11。
:figclass: network-home

两次独立 RPC 共用设备信息端口。绿色实线经过物理接口模型，橙色虚线在一个 Runtime 内投递。
```

```{container} entry-paths
- [第一次运行](quickstart.md) 在主机上发起两次 RPC，对照输出数一数链路帧。
- [接入我的设备](porting.md) 选择能力档位，装配端口、工作区和执行者。
- [查询 Wire 与 API](wire.md) 按字节解读报文，查找对应的 C 接口合同。
```

## 手册目录

```{toctree}
:maxdepth: 1
:caption: 开始使用

quickstart
```

```{toctree}
:maxdepth: 1
:caption: 理解架构

architecture
deployment
runtime
topology
next
```

```{toctree}
:maxdepth: 1
:caption: 协议与 API 参考

wire
messaging
security
api
```

```{toctree}
:maxdepth: 1
:caption: 平台与链路接入

porting
bindings
compact-can
shared-memory
os
tiny-leaf
```

```{toctree}
:maxdepth: 1
:caption: 服务与工具

services
ota
ecosystem
rust
```

```{toctree}
:maxdepth: 1
:caption: 资源与验证

qualification
```
