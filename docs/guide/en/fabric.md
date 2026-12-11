# Deploy Distributed System Fabric

The Fabric components extend a static deployment across execution domains.
For Linux development, install the tools in a virtual environment and use the
Fabric preset with the OpenSSL 3 development package available.

```sh
python3 -m pip install -r requirements.txt
python3 examples/fabric/run.py --output build/fabric-reference
```

The reference command compiles and independently verifies a deployment,
installs the SDK, builds both roles against the installed CMake package in
the primary and backup scenarios, exercises configuration recovery over
protected UDP, and runs the native heterogeneous robot reference and short
continuous fault campaign. Logs, assembly digests, role results, CTest XML and
the progress journal are in the output directory. Use `--emulated` for the
AVR and Arm roles with the toolchains described in the qualification guide.
Use `--vcan NAME` with an existing virtual CAN interface to select
the SocketCAN path. [Qualification](../../qualification/en/sdk5.md)

## Compile and inspect

```sh
python3 tools/config/xlink_config.py examples/generated/deployment_fabric.yaml \
    --output build/deployment-v3 --target-cc controller=cc --target-cc console=cc
python3 tools/config/verify_deployment.py build/deployment-v3
```

`system-ir.json` describes the normalized deployment. `manifest.json` names
the assembly identities and artifacts. `deployment.lock` verifies the exact
content of the output tree. Reports identify conditional limits and the
qualification plan names the observations needed on the selected product.
`--target-cc` checks the generated objects against the compiler ABI. The
reference runner also links and runs the selected host role assemblies.

### Describe services, budgets and fault domains

A Service names existing endpoint roles. The compiler resolves references,
fixed-width payload layouts, units and versions. With format 3, schemas may
also declare raw integer ranges and a positive rational scale. The codec
validates the complete input before modifying its output. Compatibility is
directional. A consuming range must cover the producing range and both wire
layouts and units must agree. A Flow still chooses one exact schema version.

A redundant scenario declares both directions of a reliable Flow. Resource
claims name their owner, purpose, capacity and reserve. A control reserve
cannot be counted as background capacity, and a diagnostic buffer has its
own allocation. The compiler rejects a candidate that misses its source-age
or deadline bound under the declared load, including source release jitter.
Read the separate topology and fault-domain reports before treating links as
independent.

## Select and integrate

| Component | Contract |
| --- | --- |
| `xlink::fabric` | Scoped identities, IPC Record Link, bounded shared-buffer leases, Flow lifecycle, configuration plan and coordinator/participant |
| `xlink::fabric_configuration_linux` | Persistent compare-and-store decision journal in a product-owned private directory |
| `xlink::fabric_evidence` | Owner-local metadata, provenance, causal parents, queue pressure and bounded export |

Provision the existing System Runtime independently for each owner. Provide
bounded try-enter/leave synchronization for a portable record channel.
Publish a generation-bound sender and receiver only after initialization.
One receiving owner calls its `rx_step` and dispatches the records. A
coalesced wake requests service. A timeout is exclusive. Before reuse,
close submissions, drain the live queue and prove the last access of both
endpoints and their notifier. Linux process-to-process data transfer can
reuse `xlink::ipc_linux` with the native ABI and shared clock requirements.

Treat product authorization, local storage integrity and network identity
as explicit providers. Provision the configuration journal only for a new
known scope and keep it rollback-resistant. The SDK verifies the coordinator's
plan and the bound participant generation at each barrier. A participant
persists its own phase and verifies the installed deployment before opening
the affected Flow. The Linux example shows how to carry commands and reports
in existing Protected envelopes and how to exercise recovery after a lost
reply and partial installation. Physical access claims belong to the
application's drain and fence providers.

Use the trace acquisition contract to exchange evidence with Studio.
A receiving driver can report what it observed. Only the application can
record actual adoption. Clock mapping failures retain causal relations and
leave cross-device time intervals unknown.
[Trace acquisition format](../../../tools/diagnostics/fabric-trace.md)

## Migrate from SDK 4

Use `find_package(XLink 5 CONFIG REQUIRED COMPONENTS …)` for products rebuilt
against this SDK. Continue to send the existing Canonical, Compact and
Protected encodings. Existing format 1 and 2 deployment source remain
accepted by the host compiler. For format 3, supply the deployment revision,
authority, fault-domain graph, execution-domain identities, shared resource
claims and primary/backup path choices. Bind both forward and feedback
paths to the same accepted scenario. Consumers of the format-2 Studio
projection can continue using the compiler's `studio-can.json`. Use the
new `studio.json` exchange index for SDK 5 evidence.

A Micro deployment can link the same Compact publisher without selecting
Fabric. Products integrating Fabric need to validate time, resource,
persistence and final-access provider contracts on their target.
[Architecture and invariants](../../specification/en/distributed-system-fabric.md)
