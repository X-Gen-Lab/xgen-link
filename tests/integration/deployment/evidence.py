"""Reconcile the end-to-end wire captures with target ELFs and Linux link counters."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tests/vectors"))
from check_encoding import checked_record


def check(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def verify(directory, link=None):
    trace = json.loads((directory / "trace.json").read_text())
    wires = {"leaf.bin", "status.bin", "routed-status.bin", "request.bin", "routed-request.bin",
             "retry.bin", "routed-retry.bin", "reply.bin", "routed-reply.bin"}
    check(trace["execution"] in ("simavr+qemu+linux", "native-linux"), "unknown execution mode")
    check(set(trace["records"]) == wires == {p.name for p in directory.glob("*.bin")},
          "incomplete or unexpected wire captures")
    # Keep the native application exchange comparable to the checked-in target run.
    for filename, evidence in trace["records"].items():
        path = directory / filename
        check(path.stat().st_size == evidence["bytes"] and digest(path) == evidence["sha256"],
              f"{filename}: capture differs from trace")
    check(trace["linux_status"] == {"sequence": 16909060, "linear_mm_s": -100, "angular_mrad_s": 45}
          and trace["client"] == ["config client retries=1 completions=1 limit=1200"]
          and trace["relay"][-1:] == ["relay_records=4 drained=1"], "incomplete endpoint or relay outcome")
    for name in ("status", "request", "retry", "reply"):
        origin = checked_record((directory / f"{name}.bin").read_bytes())
        destination = checked_record((directory / f"routed-{name}.bin").read_bytes())
        check(origin[0] == 2 and destination[0] == 1 and origin[1:] == destination[1:],
              f"{name}: forwarding changed identity, payload or hop budget")
    for role, binary, machine in (("leaf", "leaf.bin", 83), ("controller", "status.bin", 40),
                                  ("config", "reply.bin", 83)):
        reference = json.loads((HERE.parents[1] / "resources" / "robot" / f"{role}.json").read_text())
        actual = directory / binary
        if role == "leaf":
            check(reference["data_hex"] == actual.read_bytes().hex(), "leaf publication changed")
        elif role == "controller":
            check(reference["input_sha256"] == digest(directory / "leaf.bin") and
                  reference["status_sha256"] == digest(actual), "controller record chain changed")
        else:
            for name in ("request", "retry"):
                check(reference["input_sha256"][name] == digest(directory / f"routed-{name}.bin"),
                      f"{name}: firmware and routed input differ")
            check(reference["reply_sha256"] == digest(actual), "configuration response changed")

        if trace["execution"] == "simavr+qemu+linux":
            image_dir = directory / role
            report = json.loads((image_dir / f"{role}.json").read_text())
            elf = image_dir / f"{role}.elf"
            header = elf.read_bytes()[:20]
            check(header[:6] == b"\x7fELF\x01\x01" and int.from_bytes(header[18:20], "little") == machine,
                  f"{role}: wrong target architecture")
            check(report["elf_sha256"] == digest(elf) and (image_dir / f"{role}.map").stat().st_size
                  and digest(image_dir / binary) == digest(actual), f"{role}: firmware artifacts disagree")
            if report["toolchain"] == reference["toolchain"]:
                different = [key for key in reference.keys() | report.keys() if reference.get(key) != report.get(key)]
                check(not different, f"{role}: same-toolchain result changed in {different}")
    if link:
        # This CI link is created empty and belongs exclusively to this run. Kernel
        # statistics count actual CAN frames independently of the relay's counters.
        check(trace["device_link"] == f"vcan:{link}", "link does not match the deployment")
        interface, = json.loads(subprocess.check_output(["ip", "-j", "-s", "link", "show", "dev", link]))
        stats = interface.get("stats64", interface.get("stats"))
        names = ("request.bin", "retry.bin", "reply.bin", "status.bin")
        lengths = [trace["records"][name]["bytes"] for name in names]
        frames = sum((length + 3) // 4 for length in lengths)
        for direction in ("tx", "rx"):
            counters = stats[direction]
            check(counters["packets"] == frames and counters["dropped"] == 0 and counters["errors"] == 0,
                  f"{link}: {direction} counters {counters}, expected {frames} frames")
        evidence = {"interface": link, "expected_frames": frames, "tx": stats["tx"], "rx": stats["rx"]}
        (directory / "can-counters.json").write_text(json.dumps(evidence, indent=2) + "\n")
        print(f"Linux accounted for {frames} transmitted and {frames} received Classic CAN frames")
    print(f"Verified the {trace['execution']} exchange against all three firmware ledgers")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--link", help="dedicated, initially empty vcan used for this run")
    args = parser.parse_args()
    verify(args.directory, args.link)
