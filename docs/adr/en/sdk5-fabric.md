# SDK 5 Fabric architecture decision

Status: accepted for implementation. Qualification follows the measured
scope of each release candidate.

- Keep SDK 4 as the authority for wire formats, local scheduling, runtime
  storage, reliable delivery and paths. Extend the checked deployment model
  with graph-level analysis. Binding generations stay scoped to their issuer.
- Keep Fabric opt-in for existing/custom configurations. A Micro build does
  not link cross-domain queues, control services or the analysis tool.
- Use bounded admission and caller-owned storage. Prefer COPY and use
  explicit provider contracts for shared storage and its final access.
- Serialize configuration at a static coordinator with durable decisions.
  Use a closed data-plane gate while an affected revision is in doubt.
- Bind derived artifacts to canonical IR and independently verify the
  package. HIL, emulation and native results have separate provenance.
- Use SDK-owned evidence fixtures and a reference consumer for Studio
  interoperability. Integration into another repository is its own task.

See the [English](../../specification/en/distributed-system-fabric.md) and
[Chinese](../../specification/distributed-system-fabric.md) specifications.
