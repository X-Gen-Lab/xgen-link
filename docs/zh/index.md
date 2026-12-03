# XGen Link 开发手册

一块 MCU 上的两个节点可以通过本地槽交换样本。接到 CAN 总线的节点可以用同一份业务数据组成一帧 Compact 样本，或将 Canonical 记录逐帧发送给相邻节点。两条路径都由应用选择何时推进。

```{figure} figures/delivery.svg
:alt: 同一份四字节速度样本在本地复制到 Flow 槽，或经 Classic CAN 或 CAN FD 的单跳绑定交给相邻节点的内核。
:figclass: network-home

本地投递在下一次步进调用端点。跨设备投递先经过接收方的通道校验，再进入它的本地队列。
```

```{container} entry-paths
- [运行两个示例](quickstart.md) 查看同芯片投递的四个字节，再观察总线上哪一个控制帧先发。
- [接入 CAN 端口](porting.md) 给 MCU 的复制邮箱或 Linux 的 SocketCAN 套接字接上有界传输。
- [查阅 C API](api.md) 按组件查找头文件、返回值、缓冲区的最后使用时刻。
```

## 手册目录

```{toctree}
:maxdepth: 1
:caption: 开始使用

quickstart
porting
```

```{toctree}
:maxdepth: 1
:caption: 当前 SDK

architecture
api
```

```{toctree}
:maxdepth: 1
:caption: 规范与验证

next
```
