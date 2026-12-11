#!/usr/bin/env python3
"""Exercise a durable protected configuration over real loopback UDP."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def main(program):
    with tempfile.TemporaryDirectory(prefix="xlink-fabric-control-") as directory:
        root = Path(directory)
        out, journal = root / "deployment", root / "journal"
        journal.mkdir(mode=0o700)
        subprocess.run([sys.executable, ROOT / "tools/config/xlink_config.py",
                        ROOT / "examples/generated/deployment_fabric.yaml", "--output", out],
                       check=True, timeout=45)
        manifest = json.loads((out / "manifest.json").read_text(encoding="utf-8"))
        result = subprocess.run([program, journal, manifest["system_ir_sha256"]],
                                check=True, text=True, stdout=subprocess.PIPE, timeout=15)
        assert result.stdout.splitlines() == [
            "protected UDP: revision=1 participants=2 single_install=2",
            "configuration: missing reply retried, partial install gated, durable decision recovered",
        ]
        for slot in (0, 2, 3):
            assert (journal / f"owner-{slot}/xlink-configuration.journal").is_file()
        print(result.stdout, end="")


if __name__ == "__main__":
    main(sys.argv[1])
