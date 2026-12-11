#!/usr/bin/env python3
"""Exercise the lab-input contract using a production format-3 compilation."""

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests/hil"))
from acquire import init
from plan import FABRIC_PLAN, fabric_switches, load, physical_acquisition
from qualify import read_json


def rejects(action, message):
    try:
        action()
    except ValueError as error:
        assert message in str(error)
    else:
        raise AssertionError(f"accepted an invalid fixture: {message}")


def check():
    with tempfile.TemporaryDirectory(prefix="xlink-fabric-hil-") as scratch:
        directory = Path(scratch)
        deploy = directory / "deployment"
        subprocess.run([sys.executable, ROOT / "tools/config/xlink_config.py",
                        ROOT / "examples/generated/deployment_fabric.yaml",
                        "--target-cc", "controller=cc", "--target-cc", "console=cc",
                        "--output", deploy], check=True, timeout=120)
        config, manifest, files = load(deploy, read_json)
        assert manifest["format"] == 3 and config["name"] == manifest["name"]
        assert config["soak"]["required_seconds"] == 259200
        assert FABRIC_PLAN in files and "deployment.lock" in files
        assert "roles/backup/xlink_fabric_plan.h" in files
        assert fabric_switches(config) == {("config_fd", "config_backup_fd")}
        wrong_architecture = {name: {"compiled_board": device["board"], "elf_machine": 40}
                              for name, device in manifest["devices"].items()}
        rejects(lambda: physical_acquisition(config, manifest, {"deployment": config["name"]},
                                            wrong_architecture, set(config["hil"]["required_kinds"])),
                "ELF machine differs from the compiled target architecture")
        revision = "1" * 40  # Fixture identity only, with no physical manifest.
        session = init(deploy, revision, directory / "lab")
        data = read_json(session)
        assert data["qualification_plan"] == {"file": f"compiled/{FABRIC_PLAN}", "sha256": files[FABRIC_PLAN]}
        settings = read_json(session.parent / "settings.example.json")
        assert {board["id"] for board in settings["boards"]} == set(config["hil"]["devices"])
        copied = session.parent / "compiled"
        assert load(copied, read_json) == (config, manifest, files)

        # Logical plan fingerprints do not substitute for intact generated artifacts.
        role = copied / "roles/backup/xlink_fabric_plan.h"
        role.write_bytes(role.read_bytes() + b"\n")
        rejects(lambda: load(copied, read_json), "Fabric compiled bundle verification failed")
    print("format-3 compiled lab-input contract passed; physical capture remains separate")


if __name__ == "__main__":
    check()
