#!/usr/bin/env python3
"""Replay two routed RPC records on an ATmega644P and extract its second response."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT / "tools/support/firmware"))
import firmware_ledger as firmware


MCU = "atmega644p"
FLAGS = "-Os -DNDEBUG -fno-lto -mcall-prologues"
BUDGET = json.loads((HERE.parent / "budgets.json").read_text())["config"]
CAPACITY = BUDGET.pop("capacity")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def input_bytes(path):
    with path.open("rb") as source:
        data = source.read(97)
    if not 0 < len(data) <= 96:
        raise SystemExit(f"{path}: expected 1..96 record bytes")
    return data


def build(scratch, inputs):
    header = scratch / "config_input.h"
    with header.open("w") as file:
        for name, data in inputs.items():
            values = ", ".join(f"0x{byte:02x}" for byte in data)
            file.write(f"static const robot_config_wire_t config_{name} = "
                       f"{{.bytes = {{{values}}}, .size = {len(data)}}};\n")
    build = scratch / "build"
    firmware.execute(["cmake", "-S", HERE, "-B", build, "-G", "Ninja",
                f"-DCMAKE_TOOLCHAIN_FILE={HERE}/atmega644p.cmake", f"-DCONFIG_INPUT_DIR={scratch}",
                "-DCMAKE_BUILD_TYPE=MinSizeRel", f"-DCMAKE_C_FLAGS_MINSIZEREL={FLAGS}",
                "-DXLINK_BUILD_TRANSPORT=OFF", "-DXLINK_BUILD_CODEC=ON", "-DXLINK_BUILD_NETWORK=OFF",
                "-DXLINK_BUILD_SECURITY=OFF", "-DXLINK_BUILD_TIME=OFF"])
    firmware.execute(["cmake", "--build", build, "--target", "config_firmware"])
    return build / "config.elf"


def toolchain():
    libraries = {}
    for name in ("libgcc.a", "libc.a", "crtatmega644p.o"):
        path = Path(firmware.execute(["avr-gcc", "-mmcu=" + MCU, "-print-file-name=" + name]))
        libraries[name] = sha(path.read_bytes())
    return {"compiler": firmware.execute(["avr-gcc", "--version"]).splitlines()[0],
            "linker": firmware.execute(["avr-ld", "--version"]).splitlines()[0],
            "library_sha256": libraries, "simulator": "simavr " + firmware.execute(["pkg-config", "--modversion", "simavr"])}


def run(scratch, output, inputs):
    image = build(scratch, inputs)
    names = firmware.symbols("avr-nm", image)
    required = {"xlink_delivery_init", "xlink_delivery_ingress", "xlink_delivery_step",
                "xlink_delivery_resolve", "xlink_delivery_close", "xlink_canonical_encode", "xlink_canonical_decode"}
    linked_api = sorted(name for name in names if name.startswith("xlink_"))
    firmware.require(required <= names.keys() and not firmware.HEAP.intersection(names) and
               not any(name.startswith(("xlink_router_", "xlink_stream_", "xlink_security_", "xlink_kernel_"))
                       for name in linked_api), "commissioning firmware selected the wrong components")
    ledger = firmware.image_sections("avr-", image, 65536, 0x800100, names)
    observer, capture, mailbox = (scratch / name for name in ("observe", "capture", "mailbox.bin"))
    for source, binary in ((firmware.FIRMWARE / "avr_stack.c", observer), (firmware.FIRMWARE / "avr_capture.c", capture)):
        firmware.execute(["cc", "-std=c11", "-O2", source, "-lsimavr", "-o", binary])
    stack_log = firmware.execute([observer, image, MCU])
    trace = re.search(r"stack top=(0x\w+) lowest=(0x\w+) static end=(0x\w+) observed=(\d+) bytes"
                      r"\s+main-to-exit cycles=(\d+)", stack_log)
    firmware.require(trace is not None, "incomplete ATmega644P stack trace")
    top, lowest, static_end, stack, cycles = (int(field, 0) for field in trace.groups())
    symbols = (line.split() for line in firmware.execute(["avr-nm", "-S", "--defined-only", image]).splitlines())
    lengths = [int(fields[1], 16) for fields in symbols if len(fields) == 4 and fields[3] == "robot_config_reply"]
    firmware.require(len(lengths) == 1, "ELF is missing the measured response mailbox")
    span = lengths[0]
    capture_log = firmware.execute([capture, image, MCU, "robot_config_reply", str(span), mailbox])
    captured = re.search(r"mailbox bytes=(\d+) main-to-exit cycles=(\d+)", capture_log)
    firmware.require(captured and int(captured[1]) == span and int(captured[2]) == cycles, "capture did not match observed exit")
    raw = mailbox.read_bytes()
    length = int.from_bytes(raw[-2:], "little")
    firmware.require(len(raw) == span and 0 < length <= span - 2 and span == 98, "invalid target mailbox length")
    reply = raw[:length]

    remaining = CAPACITY - ledger["static_span"] - stack
    firmware.require(top == 0x10ff and static_end == 0x100 + ledger["static_span"] and top - lowest == stack and
               0 < stack <= BUDGET["stack"] and ledger["static_span"] <= BUDGET["communication"] and
               0 < ledger["flash_span"] <= 65536 and remaining >= BUDGET["application"] + BUDGET["margin"],
               "ATmega644P reference budget exceeded")
    report = {"mcu": MCU, "toolchain": toolchain(), "optimization": FLAGS, "elf_sha256": sha(image.read_bytes()),
              "linked_api": linked_api, "input_sha256": {name: sha(data) for name, data in inputs.items()},
              "reply_sha256": sha(reply), "request_bytes": len(inputs["request"]), "retry_bytes": len(inputs["retry"]),
              "reply_bytes": len(reply), "sram_capacity": CAPACITY, "flash_capacity": 65536,
              **ledger, "stack_bytes": stack, "stack_top": top, "lowest_sp": lowest, "cycles_main_to_exit": cycles,
              "model_budget": BUDGET, "remaining_sram": remaining,
              "after_application_reserve": remaining - BUDGET["application"]}
    output.mkdir(parents=True, exist_ok=True)
    for source in (image, image.with_suffix(".map")):
        shutil.copyfile(source, output / source.name)
    (output / "reply.bin").write_bytes(reply)
    (output / "config.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"ATmega644P reference: flash={ledger['flash_span']} static={ledger['static_span']} "
          f"observed_stack={stack} remaining={remaining} bytes, writes=1 replays=1 reply={length}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", required=True, type=Path, help="first routed Canonical request")
    parser.add_argument("--retry", type=Path, help="routed retransmission; defaults to the original capture")
    parser.add_argument("--output", required=True, type=Path, help="directory for reply.bin, config.elf, map and resource ledger")
    args = parser.parse_args()
    try:
        with tempfile.TemporaryDirectory(prefix="xlink-reference-config-") as directory:
            run(Path(directory), args.output.resolve(), {"request": input_bytes(args.input),
                                                        "retry": input_bytes(args.retry or args.input)})
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"{error.cmd[0]} returned {error.returncode}: {error.stderr or error.stdout}")
