# 部署编译与证据

严格部署用 format 2 输入。`deployment.yaml` 绑定节点与 Flow，`boards.yaml` 描述 CPU、内存区域与驱动能力，`schemas.yaml` 固定载荷。编译器把它们归一化成一份 Manifest，再生成 System 任务、应用装配和目标 ABI 断言。

```sh
python3 tools/config/xlink_config.py examples/generated/deployment_v4.yaml \
    --target-cc controller=cc --target-cc console=cc --output build/generated-v4
cmake -S . -B build/sdk4 -DXLINK_PROFILE=embedded
cmake --build build/sdk4 --parallel 4
cmake --install build/sdk4 --prefix "$PWD/build/sdk4-install"
cmake -S examples/generated -B build/generated-system \
    -DXLINK_GENERATED_DIR="$PWD/build/generated-v4" \
    -DCMAKE_PREFIX_PATH="$PWD/build/sdk4-install"
cmake --build build/generated-system
./build/generated-system/xlink_generated_demo
```

```text
generated system: adopted=1 work=1 stopped
```

| 生成文件 | 内容 |
| --- | --- |
| `manifest.json` | format 2，静态身份、能力、Flow 与产物关联。 |
| `xlink_config.c/h`、`xlink_schema.c/h` | 各角色的静态表、工作区、定长载荷编解码及目标断言。 |
| `resource_report.json`、`timing_report.json` | 带前提的内存、CPU、队列、链路和端点采用预算。 |
| `topology.json` | Deployment 的连通关系与逐跳路径。 |
| `qualification_plan.json` | 按布局、链路和 Flow 派生的台架验收项，含对应产物摘要。 |
| `studio.json` | 同一份部署的 Studio CAN 视图。 |

参考主机部署的速度样本在声明的时钟误差、排队和驱动条件下得到 1,844 µs 的模型上界。目标编译器的状态与槽位断言用于校验装配所需存储。产品数据须按选定固件和实际负载补齐。

[System Runtime](system.md) · [参考部署](../../examples/generated/deployment_v4.yaml) · [English](en/deployment.md)
