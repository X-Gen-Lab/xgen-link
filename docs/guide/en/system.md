# System Runtime and bounded execution

Applications use `xlink_publish`, `xlink_event_send`, `xlink_rpc_call` and the Stream API. System assembles the application Runtime, links and ports on one owner executor from static tables. A Flow ID connects application code to the deployment. Qualify the capacity, timing and trust on each selected path.

## Start, execute and stop

| Stage | Owner responsibility |
| --- | --- |
| `init` | Validate stages, tasks, workspace and activation generation. The caller supplies all storage. |
| `start` | Activate ports, links and applications in dependency order. A failed start retires attempted stages in reverse. |
| `poll` | Bound work by service, deadline and credits for CPU, work items, receive records and transmit records. |
| `stop` | Close admission, settle work, confirm last access and release storage at separate boundaries. |

Call `xlink_system_wake` on the owner after transferring readiness from the OS or ISR. The provider checks its own link generation and completion ticket first. `next_us` names the next planned wake on the owner clock. A CPU overrun or regressed clock stops normal service and allows controlled retirement. [API](../../zh/api.md) · [Port decisions](../../adr/en/sdk4.md)

## Deploy one Flow on four paths

```sh
cmake -S . -B build/system -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/system --target xlink_system_demo
./build/system/examples/xlink_system_demo
```

```text
local flow=1001 value=23 virtual_age_us=0
can flow=1001 value=23 virtual_age_us=11
uart flow=1001 value=23 virtual_age_us=4
udp flow=1001 value=23 virtual_age_us=0
```

The example reserves independent control and background slots. It continuously submits background samples and obtains control adoption time from the application callback. Values use the virtual clock. Physical timing depends on the compiled budgets, driver commitments and board capture.

[Deployment compiler](deployment.md) · [Board qualification](../../qualification/en/hil.md) · [中文](../system.md)
