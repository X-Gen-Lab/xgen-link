#!/usr/bin/env python3
"""Verify the pinned actionlint executable, optionally preparing it for CI."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tarfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[2]


def run(install):
    lock = json.loads((ROOT / "dependencies/actionlint.lock.json").read_text())
    cpu = {"x86_64": "amd64", "AMD64": "amd64", "aarch64": "arm64",
           "arm64": "arm64"}.get(platform.machine(), platform.machine())
    asset = lock["assets"][f"{platform.system().lower()}_{cpu}"]
    if install:
        with urllib.request.urlopen(asset["url"], timeout=45) as response:
            archive = response.read(asset["bytes"] + 1)
        if hashlib.sha256(archive).hexdigest() != asset["sha256"]:
            raise SystemExit("actionlint archive checksum mismatch")
        member = asset["executable"]["member"]
        if asset["format"] == "zip":
            with zipfile.ZipFile(io.BytesIO(archive)) as f:
                data = f.read(member)
        else:
            with tarfile.open(fileobj=io.BytesIO(archive)) as f:
                data = f.extractfile(member).read()
        install.parent.mkdir(parents=True, exist_ok=True)
        install.write_bytes(data)
        install.chmod(0o755)
    executable = install or os.environ.get("XLINK_ACTIONLINT") or shutil.which("actionlint")
    if not executable:
        raise SystemExit("Set XLINK_ACTIONLINT or prepare with --install PATH")
    executable = Path(executable).resolve()
    if hashlib.sha256(executable.read_bytes()).hexdigest() != asset["executable"]["sha256"]:
        raise SystemExit("actionlint executable checksum mismatch")
    workflows = sorted((ROOT / ".github/workflows").glob("*.yml"))
    subprocess.run([executable, "-shellcheck=", "-pyflakes=", *workflows], check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--install", type=Path)
    run(parser.parse_args().install)
