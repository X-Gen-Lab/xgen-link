#!/usr/bin/env python3
"""Admit a static XLink deployment and emit C11, resource and Studio artifacts."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/schema"))
from xlink_schema import Invalid, publish, read_document
from fabric import IR_DIGEST_BYTES, load_fabric
from fabric_output import render_fabric
from model import load
from render import json_text, render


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
             "src/bindings/uart/uart.c", "src/bindings/spi/spi.c", "src/transport/budget.c")
    cc = shlex.split(os.environ.get("CC", "cc"))
    if not cc:
        raise Invalid("select a native C11 compiler or provide --probe")
    try:
        subprocess.run([*cc, "-std=c11", "-DXLINK_PROBE_SPI=1", "-I", ROOT / "include",
                        *[ROOT / filename for filename in files], "-o", output],
                       check=True, capture_output=True, text=True, timeout=45)
    except subprocess.SubprocessError as error:
        details = getattr(error, "stderr", "") or str(error)
        raise Invalid(f"could not build the native contract probe: {details.strip()}") from error


def check_targets(entries, files, model, target_dir, source_dir, flash=None):
    if not entries:
        return
    if model["source_format"] != 2:
        raise Invalid("target compiler checks require deployment input format 2")
    for filename in ("xlink_config.c", "xlink_config.h", "xlink_schema.c", "xlink_schema.h"):
        (target_dir / filename).write_text(files[filename], encoding="utf-8")
    checked = {}
    layouts = {}
    for entry in entries:
        role, separator, command = entry.partition("=")
        if not separator or role in checked or role not in model["runtimes"]:
            raise Invalid(f"invalid or repeated target compiler role {role!r}")
        cc = shlex.split(command)
        if not cc:
            raise Invalid(f"missing target compiler for {role}")
        checked[role] = {}
        if flash is not None:
            owner = model["runtimes"][role]
            device = owner["device"]
            board = model["boards"][model["devices"][device]["board"]]
            limit = min(board["flash_bytes"], flash.get(device, board["flash_bytes"]))
            mandatory = ("xlink_generated_publisher" if board["profile"] == "micro"
                         else "xlink_generated_system")
            (target_dir / "flash-minimum.c").write_text(
                '#include "xlink_config.h"\n'
                f'_Static_assert(sizeof({mandatory}) + {IR_DIGEST_BYTES}U <= {limit}UL, '
                '"Flash cannot hold the required role root and deployment identity");\n',
                encoding="utf-8")
            layouts[role] = {"capacity_bytes": limit, "linked_image": "pending"}
        for filename in ("xlink_config.c", "xlink_schema.c"):
            obj = target_dir / (role + "-" + filename + ".o")
            minimum = ["-include", target_dir / "flash-minimum.c"] if flash is not None and filename == "xlink_config.c" else []
            args = [*cc, "-std=c11", "-pedantic-errors", "-I", ROOT / "include", "-I", source_dir,
                    *minimum,
                    f"-DXLINK_CONFIG_ROLE=XLINK_CONFIG_ROLE_{role}", "-c", target_dir / filename, "-o", obj]
            try:
                subprocess.run(args, check=True, text=True, capture_output=True, timeout=45)
            except subprocess.SubprocessError as error:
                reason = getattr(error, "stderr", "") or str(error)
                raise Invalid(f"target compiler refused role {role}: {reason.strip()}") from error
            checked[role][filename] = sha256(obj.read_bytes()).hexdigest()
    report = {"format": 1, "deployment": model["name"],
              "evidence": "compiled_abi_assertions", "objects_sha256": checked}
    if flash is not None:
        report["flash"] = layouts
    files["abi_report.json"] = json_text(report)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--probe", type=Path, help="prebuilt native xlink_config_probe")
    parser.add_argument("--target-cc", metavar="ROLE=COMMAND", action="append", default=[],
                        help="compile the generated role and check its target ABI before publication")
    args = parser.parse_args()
    try:
        source = read_document(args.input)
        with tempfile.TemporaryDirectory(prefix="xlink-config-") as directory:
            exe = args.probe.resolve() if args.probe else Path(directory) / (
                "xlink_config_probe.exe" if os.name == "nt" else "xlink_config_probe")
            if not args.probe:
                compile_probe(exe)
            source_dir = args.input.resolve().parent
            probe = Contract(exe)
            if isinstance(source, dict) and source.get("format") == 3:
                models, scenarios, fabric = load_fabric(source, source_dir, probe)

                def check_candidate(key, files, model, flash):
                    target = Path(directory) / "roles" / key
                    target.mkdir(parents=True)
                    check_targets(args.target_cc, files, model, target, source_dir, flash)

                result = render_fabric(models, scenarios, fabric, check_candidate)
            else:
                model = load(source, source_dir, probe)
                result = render(model)
                check_targets(args.target_cc, result, model, Path(directory), source_dir)
                result["manifest.schema.json"] = Path(__file__).with_name("manifest.schema.json").read_text(
                    encoding="utf-8")
            publish(args.output, result)
    except (OSError, ValueError, RecursionError) as error:
        parser.exit(1, f"xlink-config: {error}\n")


if __name__ == "__main__":
    main()
