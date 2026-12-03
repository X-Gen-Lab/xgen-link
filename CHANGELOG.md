# Changelog

## 2.0.0

XLink Next is the default SDK. Installed CMake components are `kernel`, `codec`, `transport`, `endpoint` and the Linux `socketcan_transport` port. Public headers are grouped by responsibility. Same-chip delivery and single-hop CAN use the M2 and M3 contracts. Canonical A and Compact keep their M1 byte representations.

The Rust binding consumes the Compact C codec. The handbook and first-run examples cover the shipped components. Historical firmware and compatibility tools are available from the previous integrated tree. [Architecture and milestones](docs/specification/en/README.md) · [Previous integrated tree](https://github.com/X-Gen-Lab/xgen-link/tree/60d20e55f128695ca25a5b47bcb42e168e936283)

## 1.0.0

Wire v1 provided the shared runtime, routed RPC, device services and host tooling used for the M0 comparison. [Reference deployment](https://github.com/X-Gen-Lab/xgen-link/tree/4e8576f467bdc73e6e266ad009e8689cc4cbcac7)
