# XGen Link 开发手册

从同一芯片上的两个节点，到通过 CAN、UART 或 UDP 相连的设备。应用选择需要的组件，静态配置为每条 Flow 声明身份、容量和时限。

```{figure} figures/delivery.svg
:alt: 同一份四字节速度样本在本地复制到 Flow 槽，或经 Classic CAN 或 CAN FD 的单跳绑定交给相邻节点的内核。
:figclass: network-home

本地投递由所有者步进。设备间投递先经过对应链路的接纳检查，再交给目的端点。
```

```{container} entry-paths
- [开始使用](guide/README.md) 构建 SDK，选择 Profile，生成静态配置。
- [理解系统架构](architecture/README.md) 跟踪一条 Flow 及其缓冲区的所有者。
- [核对部署证据](qualification/README.md) 查看跨架构、资源和实板验收结果。
```

## 手册目录

```{toctree}
:maxdepth: 1

guide/README
guide/fabric
architecture/README
specification/README
specification/distributed-system-fabric
reference/README
qualification/README
qualification/sdk5
adr/README
adr/sdk5-fabric
```
