# Static configuration and schemas

Use `deployment.yaml` on the build host to describe nodes, endpoints, links and flows. Each flow names its schema, path, timing and resource requirements. The firmware uses the generated read-only tables and the workspace allocated for those tables.

## Generate and check a deployment

From the SDK root, use Python, PyYAML 6.0.3 and a native C11 compiler. The generator calls the SDK for record size, frame geometry and admission budgets. A cross-build environment may provide a prebuilt host executable with `--probe`. Direct each run to a fresh output directory.

```sh
python3 -m pip install 'PyYAML==6.0.3'
python3 tools/config/xlink_config.py examples/generated/deployment.yaml --output build/generated
```

| File | Contents |
| --- | --- |
| `xlink_config.h`, `xlink_config.c` | Static runtime assembly, logical identities and caller-owned workspace definitions. |
| `xlink_schema.h`, `xlink_schema.c` | Fixed-size payloads with explicit little-endian field encoding. |
| `manifest.schema.json` | Machine-readable manifest shape. |
| `manifest.json` | Versioned nodes, endpoints, schemas, flows and validated paths. |
| `resource_report.json` | Inputs and results for record sizes, slots and time budgets. |
| `studio.json` | A CAN project view of the deployment for Studio. |

The generated `xlink_config.h` defines an `XLINK_CONFIG_ROLE_*` macro per runtime. Select the role when compiling `xlink_config.c` and pass `xlink_generated_config` to `xlink_init`. The application binds the named clock, send port and business callbacks. Use the admitted paths and protection modes to configure the corresponding platform providers.

Planning validates addresses, schemas, paired transaction paths, record capacity and admission bounds. An invalid deployment reports the failing item. Resource results describe the static inputs. Product qualification includes the final ELF, concurrent stacks, controller queues and actual load.

To generate payload codecs independently, run the schema tool. Field order and width come from the schema definition.

```sh
python3 tools/schema/xlink_schema.py examples/generated/schemas.yaml --output build/schemas
```

[Deployment example](../../../examples/generated) · [Configuration tool](../../../tools/config/) · [Schema tool](../../../tools/schema/) · [Resource contract](../../specification/en/011-resource-model.md)

## Build the generated application

Generate the deployment, then install an SDK with the runtime component. The example consumes that installation and the two generated role tables.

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

## Import into XLink Studio

The Studio format 2 CAN project uses the same addresses, CAN IDs, schemas and generations. It supplies the supported CAN SAMPLE and single-hop RPC/EVENT paths. The deployment manifest lists other flows in `studio.omitted_flows`.

```sh
xlink-cli validate --project build/generated/studio.json
xlink-cli inspect --project build/generated/studio.json --interface-id 1 --can-id 0x08000123 --data 0403020185ff2d00
```

For the reference project, Studio reports flow 70002, sequence 16909060, −123 mm/s linear velocity and +45 mrad/s angular velocity. [XLink Studio](https://github.com/X-Gen-Lab/xlink-studio) · [中文](../configuration.md)
