# 共享内存报文端口

两个进程或处理核要交换完整网络包，可以为每个方向放置一条有界 SPSC 环。A 的发送环就是 B 的接收环，回程另有一条。每个方向只允许一个生产者和一个消费者。两个节点若已在同一 Runtime 内，见[本地投递](runtime.md)。跨进程使用 Unix 或 UDP 也可选[数据报绑定](bindings.md)。

| 装配位置 | 持有的资源 |
| --- | --- |
| 共享映射 | 共享头、原子游标、每槽长度和完整网络包字节 |
| 每个进程或核本地 | `xlink_shm_t` 视图、映射地址、角色、邻居及唤醒手段 |

## 存储和启停

调用 `xlink_shm_requirements(slots, mtu, &bytes, &alignment)` 获取一个方向所需的字节和对齐。容量是精确可用的报文槽数，允许单槽和非二次幂容量。每槽占用四字节长度和完整 MTU 的数据区，另外计入固定共享头。共享区仅包含本机 ABI 的整数、原子游标和报文字节。每个进程用自己的 `xlink_shm_t` 保存映射地址、角色和邻居配置，两边的虚拟地址可以不同。

创建方在独占区域调用 `xlink_shm_format`。格式化完成后，通过进程启动、IPC 握手或板级启动屏障发布该区域，双方再分别以 `XLINK_SHM_PRODUCER` 和 `XLINK_SHM_CONSUMER` 调用 `xlink_shm_attach`。每个方向恰好一个写者和一个读者，所有附加视图由相应 owner 串行持有。停机时先停新的提交，按照产品策略排空或取消队列，等到所有接收回调和读写者退出后再卸载或重新格式化。进程异常退出后由产品协调重启和会话恢复。

## 发布、接纳与背压

生产者的 `xlink_shm_send` 可以直接作为 runtime 的 transmit 回调。它检查邻居、优先级和 MTU，使用 acquire 读取消费者已归还的游标，在空槽复制长度及全部字节，最后用 release 发布新游标。槽满返回 `XLINK_BUSY`，调用者可以稍后重试。队列按 FIFO 交付，出口流量的优先级调度由 runtime 处理。

消费者通过 `xlink_shm_receive` 设置本轮报文数上限。它以 acquire 获取已发布游标，将槽借给接收回调，并在回调结束后以 release 归还槽。回调可以同步调用 `xlink_runtime_ingress`。业务背压返回 `XLINK_BUSY` 时，最旧报文和槽位仍由环持有。硬拒绝释放该槽并向 owner 原样返回错误，`retired` 记录已经释放的槽数。零预算不推进游标。唤醒、事件合并或周期轮询由平台装配，例如 Linux 的 eventfd 或处理核之间的通知中断。

## 平台合同与验证

SDK 组件为 `shared_memory`，公开头为 `<xlink/shared_memory.h>`，构建选项为 `XLINK_HAS_SHARED_MEMORY`。两端使用兼容字节序、原子 ABI，以及可通过不同虚拟地址对同一对象执行始终无锁 32 位原子操作的共享映射。此绑定按缓存一致的普通 RAM 读写。非一致性多核系统需先提供具有这些语义的共享区域。Linux 可用 `MAP_SHARED` 映射同一文件或共享内存对象。产品负责访问权限和对端信任。

原生行为测试以同一文件的两个共享环连接父子进程。子进程换用新的虚拟映射，双方交换 2,048 组有序报文，并从 Runtime 发送、接纳和回复 Wire DATA。用例覆盖单槽、三槽绕回、满环、接收背压、硬拒绝和回调重入。可从 {c:func}`xlink_shm_requirements` 查容量合同，从 {c:func}`xlink_shm_receive` 查接收回调的借用期限。

```sh
ctest --preset host -R '^behavior.shared_memory$' --no-tests=error
```
