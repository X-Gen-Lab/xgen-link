#!/usr/bin/env python3
"""Link and execute the bounded Fabric workload on Cortex-M0 and ATmega644P."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "tools/support/firmware"))
from firmware_ledger import (
    FIRMWARE, HEAP, execute, image_sections, require, symbols, trace_arm,
)

TARGETS = {
    "cortex-m0": {
        "prefix": "arm-none-eabi-", "toolchain": "cmake/toolchains/cortex-m0.cmake",
        "sram_origin": 0x20000000, "sram": 16384, "flash": 262144,
        "flags": ("-mcpu=cortex-m0", "-mthumb"), "startup": None,
    },
    "atmega644p": {
        "prefix": "avr-", "toolchain": "examples/robot/firmware/config/atmega644p.cmake",
        "sram_origin": 0x800100, "sram": 4096, "flash": 65536,
        "flags": ("-mmcu=atmega644p",), "startup": "crtatmega644p.o",
    },
}
REQUIRED = {
    "xlink_fabric_ipc_submit", "xlink_fabric_ipc_rx_step",
    "xlink_fabric_ipc_retire", "xlink_fabric_pool_offer",
    "xlink_fabric_pool_reclaim", "xlink_fabric_flow_activate",
    "xlink_fabric_flow_check", "xlink_fabric_flow_step",
}


def target_environment():
    # The native simavr observer can need host headers and libraries exposed
    # outside standard paths. The target must use its own declared sysroot.
    inherited = {"CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "LIBRARY_PATH"}
    return {key: value for key, value in os.environ.items() if key not in inherited}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def inputs(target):
    paths = [
        "CMakeLists.txt", "cmake/XLinkComponents.cmake", "cmake/XLinkTargets.cmake",
        "src/transport/record_internal.h", "include/xlink/base/status.h",
        "include/xlink/transport/record.h", "tools/support/firmware/firmware_ledger.py",
        "tools/support/firmware/observe.py", "tools/support/firmware/cortex_m0.c",
        "tools/support/firmware/cortex-m0.ld", "tools/support/firmware/avr_stack.c",
        target["toolchain"],
    ]
    paths += [path.relative_to(ROOT).as_posix() for path in HERE.iterdir() if path.is_file()]
    paths += [path.relative_to(ROOT).as_posix() for directory in ("src/fabric", "include/xlink/fabric")
              for path in (ROOT / directory).iterdir() if path.is_file()]
    return {path: digest(ROOT / path) for path in sorted(paths)}


def tools(target, mcu):
    prefix = target["prefix"]
    libraries = ("libgcc.a", "libc.a")
    if target["startup"]:
        libraries += (target["startup"],)
    hashes = {}
    for name in libraries:
        path = Path(execute([prefix + "gcc", *target["flags"], "-print-file-name=" + name],
                            env=target_environment()))
        hashes[name] = digest(path)
    simulator = (
        "simavr " + execute(["pkg-config", "--modversion", "simavr"])
        if mcu == "atmega644p" else execute(["qemu-system-arm", "--version"]).splitlines()[0]
    )
    return {"compiler": execute([prefix + "gcc", "--version"]).splitlines()[0],
            "linker": execute([prefix + "ld", "--version"]).splitlines()[0],
            "library_sha256": hashes, "simulator": simulator}


def observe_avr(build, image):
    observer = build / "avr_stack"
    execute(["cc", "-std=c11", "-O2", FIRMWARE / "avr_stack.c", "-lsimavr", "-o", observer])
    lines = execute([observer, image, "atmega644p"])
    stack = re.search(r"stack top=(0x\w+) lowest=(0x\w+) static end=(0x\w+) observed=(\d+)", lines)
    cycles = re.search(r"main-to-exit cycles=(\d+)", lines)
    require(stack and cycles, f"AVR stack observation incomplete: {lines}")
    top, lowest, _, used = (int(value, 0) for value in stack.groups())
    return {"stack_top": top, "lowest_sp": lowest, "stack_bytes": used,
            "cycles_main_to_exit": int(cycles[1])}


def measure(mcu, build, output):
    target = TARGETS[mcu]
    captured = inputs(target)
    output.mkdir(parents=True, exist_ok=True)
    environment = target_environment()
    execute(["cmake", "-S", HERE, "-B", build, "-G", "Ninja",
             "-DXLINK_PROFILE=custom", "-DXLINK_BUILD_FABRIC=ON",
             "-DXLINK_BUILD_TRANSPORT=ON", "-DXLINK_BUILD_KERNEL=OFF",
             "-DXLINK_BUILD_CODEC=OFF", "-DXLINK_BUILD_CAN=OFF", "-DXLINK_BUILD_UART=OFF",
             "-DXLINK_BUILD_UDP=OFF", "-DCMAKE_BUILD_TYPE=MinSizeRel",
             "-DCMAKE_C_FLAGS_MINSIZEREL=-Os -DNDEBUG -fno-lto",
             f"-DCMAKE_TOOLCHAIN_FILE={ROOT / target['toolchain']}"], env=environment)
    execute(["cmake", "--build", build, "--target", "fabric_workload"], env=environment)
    image = output / "fabric_workload.elf"
    link_map = output / "fabric_workload.map"
    shutil.copyfile(build / image.name, image)
    shutil.copyfile(build / link_map.name, link_map)
    names = symbols(target["prefix"] + "nm", image)
    require(REQUIRED <= names.keys(), f"{mcu}: required Fabric production symbols missing")
    require(not HEAP.intersection(names), f"{mcu}: heap symbols in the linked image")
    result = image_sections(target["prefix"], image, target["flash"], target["sram_origin"], names)
    observed = (
        observe_avr(build, image) if mcu == "atmega644p" else
        trace_arm(image, build / "cpu.trace", names, False)
    )
    require(0 < result["flash_span"] <= target["flash"], f"{mcu}: flash range")
    remaining = target["sram"] - result["static_span"] - observed["stack_bytes"]
    require(observed["stack_bytes"] > 0 and remaining >= 0, f"{mcu}: SRAM range")
    require(inputs(target) == captured, f"{mcu}: build inputs changed during measurement")
    record = {"target": mcu, "evidence": "instruction-simulation", **tools(target, mcu),
              "inputs": captured, "image_sha256": digest(image), "link_map_sha256": digest(link_map),
              "linked_api": sorted(name for name in names if name.startswith("xlink_fabric_")),
              **result, **observed, "remaining_sram": remaining}
    (output / "measurement.json").write_text(json.dumps(record, indent=2, sort_keys=True) + "\n")
    print(f"{mcu}: flash {result['flash_span']} B, static {result['static_span']} B, "
          f"observed stack {observed['stack_bytes']} B")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=(*TARGETS, "all"))
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    selection = TARGETS if args.target == "all" else [args.target]
    with tempfile.TemporaryDirectory(prefix="xlink-fabric-target-") as scratch:
        for mcu in selection:
            measure(mcu, Path(scratch) / mcu, args.output.resolve() / mcu)


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"{error.cmd[0]} returned {error.returncode}: {error.stderr or error.stdout}")
