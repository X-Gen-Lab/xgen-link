# Compile a deployment and its evidence plan

Use format 2 input for a checked deployment. The deployment binds nodes and flows. The board catalogue supplies CPU, memory regions and driver capabilities. The schema fixes application bytes. The compiler normalizes these inputs into one manifest, then emits System tasks, application assembly and target ABI assertions.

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

| Output | Contents |
| --- | --- |
| `manifest.json` | Format 2 static identity, capabilities, flows and associated artifacts. |
| `xlink_config.c/h`, `xlink_schema.c/h` | Role-specific tables, workspace, fixed-size codecs and ABI assertions. |
| `resource_report.json`, `timing_report.json` | Conditional memory, CPU, queue, link and final-use budgets. |
| `topology.json` | Deployment connectivity and per-hop paths. |
| `qualification_plan.json` | Board acquisition requirements derived from the layout, paths, flows and hashes. |
| `studio.json` | The CAN project view of the same deployment. |

The reference host speed sample has a 1,844 µs modeled upper bound under the declared clock, queue and driver conditions. Compiler assertions check that the selected ABI can hold the declared state and slots. Product acceptance binds evidence to the selected firmware and load.

[System Runtime](system.md) · [Reference deployment](../../../examples/generated/deployment_v4.yaml) · [中文](../deployment.md)

## Mixed resource tiers

One format-2 manifest can generate different assemblies for an ATtiny85 and a Linux owner. The leaf uses the Micro Profile's fixed Compact publisher. The receiver uses System Runtime. Select `XLINK_GENERATED_MICRO_ROLE=leaf` when building the leaf. The compiler checks one Classic CAN transmit lane, mailbox COPY, CPU budget and target ABI. The target test feeds an eight-byte sample produced by simavr into the generated Linux receiver. [Mixed deployment](../../../examples/generated/deployment_mixed.yaml) · [Compiler verification](../../../tests/integration/generator/test.py)
