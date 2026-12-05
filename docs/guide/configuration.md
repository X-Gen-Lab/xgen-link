# 静态配置与 Schema

在构建机编辑 `deployment.yaml`，为节点、端点、链路和 Flow 提供统一输入。每条 Flow 关联明确的 Schema、路径、期限和资源。板端装入生成的只读表及其对应工作区。

## 生成与验证

在 SDK 根目录准备 Python、PyYAML 6.0.3 和本机 C11 编译器。生成器调用 SDK 的编码、帧长和时限预算函数来计算结果。在交叉编译环境，`--probe` 可传入已构建的主机校验程序。使用新的输出目录保存一次部署的输出。

```sh
python3 -m pip install 'PyYAML==6.0.3'
python3 tools/config/xlink_config.py examples/generated/deployment.yaml --output build/generated
```

| 文件 | 内容 |
| --- | --- |
| `xlink_config.h`、`xlink_config.c` | 静态运行时装配、逻辑身份及调用方工作区定义。 |
| `xlink_schema.h`、`xlink_schema.c` | 定长载荷及逐字段小端编解码。 |
| `manifest.schema.json` | 可由工具校验的清单结构。 |
| `manifest.json` | 节点、端点、Schema、Flow 与已验证路径的版本化描述。 |
| `resource_report.json` | 报文、槽与时间预算的输入、分项和结果。 |
| `studio.json` | 同一份部署中可由 Studio 校验和读取的 CAN 工程视图。 |

生成的 `xlink_config.h` 给每个运行时分配 `XLINK_CONFIG_ROLE_*` 宏。构建 `xlink_config.c` 时选择板端对应的角色，将 `xlink_generated_config` 交给 `xlink_init`。应用提供清单写明的时钟、发包和业务回调。清单中的路径和受保护模式用于装配和验证相应的平台提供者。

规划阶段确认地址、Schema、双向事务、路径载荷和准入边界。不可用的配置返回具体失败项。资源报告给出装配用的已知量，产品固件还应按最终 ELF、并发栈、硬件邮箱与真实负载完成验收。

单独维护固定格式载荷时，可运行 Schema 工具生成 C 编解码，载荷字段按明确顺序和宽度存储。

```sh
python3 tools/schema/xlink_schema.py examples/generated/schemas.yaml --output build/schemas
```

[部署样本](../../examples/generated) · [配置工具](../../tools/config/) · [Schema 工具](../../tools/schema/) · [资源合同](../specification/011-resource-model.md)

## 构建生成的应用

先生成部署文件，再安装带有 Runtime 组件的 SDK。示例读取 SDK 安装和生成的两个角色表。

```sh
cmake -S . -B build/sdk-build -DXLINK_PROFILE=embedded
cmake --build build/sdk-build --parallel 4
cmake --install build/sdk-build --prefix "$PWD/build/sdk"
cmake -S examples/generated -B build/generated-demo -DXLINK_GENERATED_DIR="$PWD/build/generated" -DCMAKE_PREFIX_PATH="$PWD/build/sdk"
cmake --build build/generated-demo --parallel 4
./build/generated-demo/xlink_generated_demo
```

```text
generated runtime: local+remote samples=2; RPC writes=1; completions=1
```

## 交给 XLink Studio

Studio 读取同一部署导出的 format 2 CAN 工程，其中的地址、CAN ID、Schema 和代次来自生成器。Studio 视图提供受支持的 CAN SAMPLE 和单跳 RPC/EVENT。未纳入视图的 Flow 可从 `manifest.json` 的 `studio.omitted_flows` 查看。

```sh
xlink-cli validate --project build/generated/studio.json
xlink-cli inspect --project build/generated/studio.json --interface-id 1 --can-id 0x08000123 --data 0403020185ff2d00
```

在参考工程中，Studio 把该帧识别为 Flow 70002，并解出序号 16909060、线速度 −123 mm/s 和角速度 +45 mrad/s。[XLink Studio](https://github.com/X-Gen-Lab/xlink-studio) · [English](en/configuration.md)
