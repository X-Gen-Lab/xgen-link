#!/usr/bin/env python3
"""Run the Micro Leaf on ATtiny85 and export its accepted CAN data-area bytes."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
spec = importlib.util.spec_from_file_location("kernel_measure", HERE.parents[1] / "kernel/measure.py")
kernel = importlib.util.module_from_spec(spec)
spec.loader.exec_module(kernel)
m1 = kernel.m1

EXPECTED = bytes.fromhex("04 03 02 01 85 ff 2d 00")
FLAGS = "-Os -DNDEBUG -fno-lto -mcall-prologues"


def build(directory, target):
    command = ["cmake", "-S", HERE, "-B", directory, "-G", "Ninja",
               "-DCMAKE_BUILD_TYPE=MinSizeRel"]
    if target:
        command += [f"-DCMAKE_TOOLCHAIN_FILE={ROOT}/cmake/toolchains/attiny85.cmake",
                    "-DCMAKE_C_FLAGS_MINSIZEREL=" + FLAGS]
    m1.execute(command)
    targets = ["xlink_ref_leaf"] if target else ["xlink_ref_leaf", "leaf_contract"]
    m1.execute(["cmake", "--build", directory, "--target", *targets])


def run(scratch, output):
    host = scratch / "host"
    build(host, False)
    m1.execute([host / "leaf_contract"])
    m1.execute([host / "leaf/xlink_ref_leaf", scratch / "native.bin"])
    native = (scratch / "native.bin").read_bytes()
    m1.require(native == EXPECTED, "native leaf failed the fixed Compact vector")

    target = scratch / "avr"
    build(target, True)
    image = target / "leaf/leaf.elf"
    symbols = m1.symbols("avr-nm", image)
    linked = sorted(name for name in symbols if name.startswith("xlink_"))
    m1.require(linked == ["xlink_transport_barrier_ready", "xlink_transport_compact_publish"]
               and not kernel.HEAP.intersection(symbols), "unselected general-purpose services in the Tiny ELF")
    ledger = kernel.image_sections("avr-", image, 8192, 0x800060, symbols)

    observer = scratch / "observe"
    capture = scratch / "capture"
    m1.execute(["cc", "-std=c11", "-O2", m1.FIRMWARE / "avr_stack.c", "-lsimavr", "-o", observer])
    m1.execute(["cc", "-std=c11", "-O2", HERE.parent / "avr_capture.c", "-lsimavr", "-o", capture])
    ledger.update(m1.trace_avr(observer, image, False))
    wire = scratch / "leaf.bin"
    log = m1.execute([capture, image, "attiny85", "s_mailbox", str(len(EXPECTED)), wire])
    cycles = re.search(r"mailbox bytes=8 main-to-exit cycles=(\d+)", log)
    m1.require(cycles and int(cycles[1]) == ledger["cycles_main_to_exit"] and wire.read_bytes() == native,
               "AVR sender did not reach the same successful exit and publish the exact Compact sample")
    budget = kernel.LEAF_BUDGET
    remaining = 512 - ledger["static_span"] - ledger["stack_bytes"]
    m1.require(ledger["static_span"] <= budget["communication"] and ledger["stack_bytes"] <= budget["stack"]
               and remaining >= budget["application"] + budget["margin"], "ATtiny85 reference budget exceeded")
    report = {
        "mcu": "attiny85", "toolchain": kernel.tool_versions("avr", "avr-"), "optimization": FLAGS,
        "elf_sha256": hashlib.sha256(image.read_bytes()).hexdigest(), "linked_api": linked,
        "can_id": "0x08000123", "data_hex": wire.read_bytes().hex(), "sram_capacity": 512,
        **ledger, "model_budget": budget, "remaining_sram": remaining,
        "after_application_reserve": remaining - budget["application"],
    }
    output.mkdir(parents=True, exist_ok=True)
    for source in (image, image.with_suffix(".map"), wire):
        shutil.copyfile(source, output / source.name)
    (output / "leaf.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"ATtiny85 reference: flash={ledger['flash_span']} static={ledger['static_span']} "
          f"observed_stack={ledger['stack_bytes']} remaining={remaining} bytes, CAN={report['data_hex']}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True, help="directory for leaf.bin, ELF, map and ledger")
    args = parser.parse_args()
    try:
        with tempfile.TemporaryDirectory(prefix="xlink-reference-leaf-") as temporary:
            run(Path(temporary), args.output.resolve())
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"{error.cmd[0]} returned {error.returncode}: {error.stderr or error.stdout}")
