# Contributing to XGen Link

Use an independent build directory for each target ABI, capability selection and sanitizer. Use English Conventional Commits. Changes to wire bytes, callbacks, memory lifetime or service outcomes need tests through the consuming interface and updated reference text.

```sh
python -m pip install -r requirements.txt
pre-commit install --install-hooks
cmake --preset host
cmake --build --preset host
ctest --preset host --no-tests=error
python scripts/ci/style_gate.py --all
```

The host test configuration locates GoogleTest 1.16.0 or fetches the exact revision in `dependencies/googletest.lock.json`. Set `GTest_DIR` to an installed package for offline builds. Firmware builds need a C11 compiler and CMake. Crypto-enabled native builds use OpenSSL. Optional Python AEAD interoperability requires the `cryptography` package.

Maintain Chinese Markdown sources in `docs/zh` and the corresponding English gettext catalogues in `docs/locale/en/LC_MESSAGES`. Install the documentation dependencies from the repository lock for CPython 3.12/Linux. Use `python scripts/ci/docs.py` to verify translation coverage and build both languages. The staged gate checks the actual index, including deletions, compiles it independently and runs the complete native test inventory.

```sh
python -m pip install --require-hashes -r dependencies/docs-python-linux-cp312.txt
python scripts/ci/lint_workflows.py --install build/ci/actionlint
export XLINK_ACTIONLINT="$PWD/build/ci/actionlint"
python scripts/ci/docs.py
```

An existing locked actionlint on PATH or an absolute `XLINK_ACTIONLINT` path works offline. Set `XLINK_DOCS_PYTHON` to a separately provisioned documentation interpreter when using isolated environments.

After configuring the host preset, run Doxygen 1.14.0 with `doxygen Doxyfile` to generate the public API for that configuration. To document another build on its own, set `XLINK_DOC_CONFIG_DIR` to its absolute `generated` directory.

C and C++ use four spaces, attached braces, type-side pointer stars and backslash Doxygen tags. Use clang-format 14.0.6 for C/C++ and gersemi 0.29.2 for CMake. Keep buffer ownership, budgets, failure propagation and completion points explicit. Validate Quick Start commands and installed consumers before changing public contracts.
