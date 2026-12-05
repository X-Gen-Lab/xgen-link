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

The `kernel` preset builds the local kernel. `codec`, `messaging`, `network` and `can` exercise separate dependency closures. `host` and `asan` cover the application runtime and record bindings. `security-linux` adds the Linux cryptography and durable counter providers. A new product build may select one of the five deployment profiles. Use explicit component option overrides only for the capabilities needed by that build. [Components and profiles](docs/reference/en/README.md) · [Quick start](README.md)

The optional `XLINK_TEST_GTEST` configuration exercises a C++17 codec consumer with GoogleTest 1.16.0. CMake uses an installed matching package or the locked source revision. Clang builds can enable `XLINK_BUILD_FUZZER` alongside tests and codecs to run the M1 corpus through instrumented production decoders. CI records the configure and run commands.

## Reproduce the evidence

```sh
python3 tests/vectors/check.py
python3 tests/research/m1/check.py
python3 tests/research/m1/memory/check.py --targets all --output build/m1-memory
python3 tests/resources/kernel/measure.py all --output build/m2-kernel
python3 tests/resources/transport/measure.py all --output build/m3-transport
python3 tests/resources/messaging/measure.py all --output build/m4-messaging
python3 tests/resources/network/measure.py all --output build/m5-network
python3 tests/resources/assurance/measure.py all --output build/m6-assurance
python3 tests/qualification/abi.py all --output build/abi
python3 tests/hil/qualify.py --self-test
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

The ABI verifier executes the production codecs on RV32 and big-endian PPC64 using native Clang, LLD and qemu-user. The HIL verifier accepts explicit manifests and evidence directories. Use its fixture case on a development host. [Board capture format](tests/hil/README.md) · [Qualification](docs/qualification/en/README.md)

## Build the handbook

Chinese navigation and English gettext catalogues share the rendering shell in `docs/zh/`. The guide, architecture, specification, reference, qualification and ADR sections have reviewed English manuscripts in adjacent `en/` directories. Doxygen uses the installed headers of a Linux `full` build. Quick start programs and qualification data are checked against the implementation.

On x86-64 Linux, use the locked Python 3.12 documentation environment, Doxygen 1.14.0 and OpenSSL 3 development headers. The documentation build enables the optional Linux security port, runs the trusted SAMPLE example and compares the native robot deployment output with both M7 manuscripts. The Doxygen installer verifies the release archive.

```sh
python -m pip install --require-hashes -r dependencies/docs-python-linux-cp312.txt
python scripts/ci/docs.py --install-doxygen build/ci/doxygen --output build/site
export XLINK_DOXYGEN="$PWD/build/ci/doxygen"
python -m http.server 3000 --bind 127.0.0.1 --directory build/site
```

Open `http://localhost:3000/zh/` or `http://localhost:3000/en/`. For later builds use `python scripts/ci/docs.py --output build/site` with the verified Doxygen on PATH or in `XLINK_DOXYGEN`. GitHub Pages publishes the verified editions.

The commit hook validates the staged tree, including workflows, native contracts and both handbook editions. Set `XLINK_DOCS_PYTHON` to an absolute path when documentation uses a separate interpreter.

```sh
python scripts/ci/lint_workflows.py --install build/ci/actionlint
export XLINK_ACTIONLINT="$PWD/build/ci/actionlint"
```

Use clang-format 14.0.6 and gersemi 0.29.2. Document borrower lifetimes, resource limits, units and failure outcomes at the interface that owns them. [Repository rules](AGENTS.md)
