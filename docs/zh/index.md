# XGen Link 开发手册

同一块 MCU 上的节点可通过本地槽交换样本。相邻设备可用 Compact 单帧或 Canonical 记录传递数据。跨接口时，路由器把 Canonical 记录送往下一跳，网关可以把获准的 RPC 转为另一逻辑域的一笔请求。

```{figure} figures/delivery.svg
:alt: 同一份四字节速度样本在本地复制到 Flow 槽，或经 Classic CAN 或 CAN FD 的单跳绑定交给相邻节点的内核。
:figclass: network-home

本地投递在下一次步进调用端点。跨设备投递先经过接收方的通道校验，再进入它的本地队列。
```

```{container} entry-paths
- [运行示例](quickstart.md) 查看本地投递、CAN 帧调度和丢失回复后的 RPC 重试。
- [接入 CAN 端口](porting.md) 给 MCU 的复制邮箱或 Linux 的 SocketCAN 套接字接上有界传输。
- [发送可靠事件或 RPC](specification/m4-delivery.md) 查看丢回复时如何重放一个结果，并按持久偏移恢复流。
- [配置多跳路径和网关](specification/m5-network.md) 查看跳数、逐跳背压、组播和跨域访问规则。
- [校验可信样本](specification/m6-assurance.md) 查看认证、源龄、重放防护、授权撤销与 Linux 恢复。
- [运行异构机器人参考部署](specification/m7-deployment.md) 跟踪叶节点、控制器和 Linux 间的实际记录，复验断链切换与配置重试。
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
