#!/usr/bin/env python3
"""Admit a static XLink deployment and emit C11, resource and Studio artifacts."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/schema"))
from xlink_schema import Invalid, publish, read_document
from model import load
from render import render


class Contract:
    def __init__(self, executable):
        self.executable = executable
        self.rows = {}

    def __call__(self, kind, *args):
        key = kind, *args
        if key not in self.rows:
            try:
                command = [self.executable, kind, *map(str, args)]
                result = subprocess.run(command, check=True, text=True, capture_output=True, timeout=20)
                self.rows[key] = tuple(map(int, result.stdout.split()))
            except (subprocess.SubprocessError, ValueError) as error:
                raise Invalid(f"production {kind} refused its checked input {args}") from error
        return self.rows[key]


def compile_probe(output):
    # The CLI invokes the same source functions as the SDK. A prebuilt host
    # executable can be supplied on systems that generate offline or cross-build.
    files = ("tools/config/probe.c", "src/codec/canonical/record.c", "src/bindings/can/frame.c",
             "src/bindings/uart/uart.c", "src/transport/budget.c")
    cc = shlex.split(os.environ.get("CC", "cc"))
    if not cc:
        raise Invalid("select a native C11 compiler or provide --probe")
    try:
        subprocess.run([*cc, "-std=c11", "-I", ROOT / "include",
                        *[ROOT / filename for filename in files], "-o", output],
                       check=True, capture_output=True, text=True, timeout=45)
    except subprocess.SubprocessError as error:
        details = getattr(error, "stderr", "") or str(error)
        raise Invalid(f"could not build the native contract probe: {details.strip()}") from error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--probe", type=Path, help="prebuilt native xlink_config_probe")
    args = parser.parse_args()
    try:
        source = read_document(args.input)
        with tempfile.TemporaryDirectory(prefix="xlink-config-") as directory:
            exe = args.probe.resolve() if args.probe else Path(directory) / (
                "xlink_config_probe.exe" if os.name == "nt" else "xlink_config_probe")
            if not args.probe:
                compile_probe(exe)
            model = load(source, args.input.resolve().parent, Contract(exe))
            result = render(*model)
            result["manifest.schema.json"] = (Path(__file__).parent / "manifest.schema.json").read_text(
                encoding="utf-8")
            publish(args.output, result)
    except (OSError, ValueError, RecursionError) as error:
        parser.exit(1, f"xlink-config: {error}\n")


if __name__ == "__main__":
    main()
