# Contributing to XGen Link

Use a separate build directory for each target ABI, component selection and sanitizer. Use English Conventional Commits. Changes to bytes, resource ownership, scheduling or completion require a failing contract on the previous behavior, a passing test through the consuming interface and updated documentation in both languages.

## Build and test

A production checkout builds with C11 and CMake 3.21 or newer. The test presets also require Ninja, Python 3.10 or newer and a C++17 compiler. The installed consumer tests run both C and C++ applications from a relocated SDK prefix.

```sh
python -m pip install -r requirements.txt
pre-commit install --install-hooks
cmake --preset host
cmake --build --preset host --parallel 4
ctest --preset host --no-tests=error
python scripts/ci/style_gate.py --all
```

The `kernel` preset builds the local runtime. The `codec` preset also builds the independent byte codecs. The `messaging` preset adds reliable delivery and streams to the codec build. The `network` preset exercises the static router and group trees with the codec. The `security-linux` preset also checks the optional OpenSSL and durable counter providers. The `can` preset exercises raw frames with the codec disabled. The `host` and `asan` presets also build the endpoint that connects the runtime, codec and transport. Linux builds include a SocketCAN port. A clean production build with `-DXLINK_BUILD_TRANSPORT=OFF` selects just the kernel. Set `-DXLINK_BUILD_CODEC=ON -DXLINK_BUILD_MESSAGING=OFF -DXLINK_BUILD_NETWORK=OFF -DXLINK_BUILD_TIME=OFF -DXLINK_BUILD_SECURITY=OFF` in that configuration for a package with just the kernel and codec. [Module ownership](docs/specification/en/002-architecture.md) · [Quick start](README.md)

The optional `XLINK_TEST_GTEST` configuration exercises a C++17 codec consumer with GoogleTest 1.16.0. CMake uses an installed matching package or the locked source revision. Clang builds can enable `XLINK_BUILD_FUZZER` alongside tests and codecs to run the M1 corpus through instrumented production decoders. CI records the configure and run commands.

## Reproduce the evidence

```sh
python3 docs/specification/vectors/check.py
python3 research/m1/check.py
python3 research/m1/memory/check.py --targets all --output build/m1-memory
python3 tests/integration/kernel/measure.py all --output build/m2-kernel
python3 tests/integration/transport/measure.py all --output build/m3-transport
python3 tests/integration/messaging/measure.py all --output build/m4-messaging
python3 tests/integration/network/measure.py all --output build/m5-network
python3 tests/integration/assurance/measure.py all --output build/m6-assurance
```

M0 runs fixed conformance vectors. M4 runs linked reliable-delivery and stream fixtures. The M1 host comparisons also use the Python `cryptography` package. Target runs need AVR GCC, Arm GNU, simavr and QEMU. The measurement scripts inspect linked ELF images and observe the executed stack. A source or toolchain change can move the result. Rebuild and rerun the target before updating a ledger. [Tool requirements](docs/specification/en/m1-results.md) · [Runtime measurements](docs/specification/en/m2-kernel.md) · [Transport measurements](docs/specification/en/m3-transport.md)

M7 exchanges records between the three MCU roles and a Linux client and relay. First build all examples and run the native deployment. With the AVR and Arm tools above and the simavr development headers, add `--emulated` to collect ELF images, link maps and observed stacks alongside the exchanged bytes. Use separate output directories.

```sh
cmake -S . -B build/m7 -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/m7 --parallel 4
python3 examples/robot/run.py --build build/m7 --output build/m7-native
python3 examples/robot/run.py --build build/m7 --emulated --output build/m7-cpu
```

CI also runs the MSP430 simulator, Rust against the installed Cortex-M0 codec, and the FreeRTOS and Zephyr owner tasks. The Linux tests exchange records through CAN_RAW descriptors in a vcan network namespace. The M7 guide lists the tools, virtual CAN commands and resource envelopes for reproducing the robot workloads. [M7 deployment](docs/specification/en/m7-deployment.md) · [CI commands](.github/workflows/ci.yml)

## Build the handbook

The Chinese chapters in `docs/zh/` and English gettext catalogues share the handbook navigation. The specifications and architecture decisions have full English manuscripts in their adjacent `en/` directories. Public API documentation comes from the headers of the default installed SDK. Quick start examples and qualification data are checked against the implementation.

On x86-64 Linux, use the locked Python 3.12 documentation environment, Doxygen 1.14.0 and OpenSSL 3 development headers. The documentation build enables the optional Linux security port, runs the trusted SAMPLE example and compares the native robot deployment output with both M7 manuscripts. The Doxygen installer verifies the release archive.

```sh
python -m pip install --require-hashes -r dependencies/docs-python-linux-cp312.txt
python scripts/ci/docs.py --install-doxygen build/ci/doxygen --output build/site
export XLINK_DOXYGEN="$PWD/build/ci/doxygen"
python -m http.server 8000 --directory build/site
```

Open `http://localhost:8000/zh/` or `http://localhost:8000/en/`. For later builds use `python scripts/ci/docs.py --output build/site` with the verified Doxygen on PATH or in `XLINK_DOXYGEN`. GitHub Pages publishes the verified editions.

The commit hook validates the staged tree, including workflows, native contracts and both handbook editions. Set `XLINK_DOCS_PYTHON` to an absolute path when documentation uses a separate interpreter.

```sh
python scripts/ci/lint_workflows.py --install build/ci/actionlint
export XLINK_ACTIONLINT="$PWD/build/ci/actionlint"
```

Use clang-format 14.0.6 and gersemi 0.29.2. Document borrower lifetimes, resource limits, units and failure outcomes at the interface that owns them. [Repository rules](AGENTS.md)
