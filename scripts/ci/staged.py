#!/usr/bin/env python3
"""Build and qualify an immutable snapshot of the complete Git index."""
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile


def run():
    root = Path(__file__).resolve().parents[2]
    tree = subprocess.check_output(["git", "write-tree"], cwd=root, text=True).strip()
    with tempfile.TemporaryDirectory(prefix="xlink-index-") as directory:
        base = Path(directory)
        source, build = base / "source", base / "build"
        archive = base / "source.tar"
        subprocess.run(["git", "archive", tree, "-o", archive], cwd=root, check=True)
        with tarfile.open(archive) as f:
            f.extractall(source, filter="data")
        subprocess.run([sys.executable, source / "scripts/ci/lint_workflows.py"], check=True)
        docs_python = os.environ.get("XLINK_DOCS_PYTHON", sys.executable)
        subprocess.run([docs_python, source / "scripts/ci/docs.py", "--output", base/"site"], check=True)
        subprocess.run(["cmake", "-S", source, "-B", build, "-G", "Ninja",
                        "-DXLINK_BUILD_TESTS=ON", "-DCMAKE_BUILD_TYPE=Debug"], check=True)
        subprocess.run(["cmake", "--build", build, "--parallel", "4"], check=True)
        subprocess.run(["ctest", "--test-dir", build, "--no-tests=error", "--output-on-failure"], check=True)
    current = subprocess.check_output(["git", "write-tree"], cwd=root, text=True).strip()
    if current != tree:
        raise SystemExit("index changed during validation")
    print("Validated index", tree)


if __name__ == "__main__":
    run()
