#!/usr/bin/env python3
"""Read the leaf mailbox in QEMU and export the controller's record and resource ledger."""

import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
TOOLS = ROOT / "tests/integration/kernel/measure.py"
BUDGETS = ROOT / "docs/specification/vectors/budgets.json"
spec = importlib.util.spec_from_file_location("xlink_kernel_measure", TOOLS)
kernel = importlib.util.module_from_spec(spec)
spec.loader.exec_module(kernel)


def execute(image, work):
    """Run from the mailbox directory using the existing reset-to-exit SP observer."""
    names = kernel.m1.symbols("arm-none-eabi-nm", image)
    if not {"xlink_time_t2", "xlink_kernel_ingress", "xlink_transport_admit", "xlink_transport_tx_submit",
            "xlink_transport_rx_feed"} <= names.keys() or kernel.HEAP.intersection(names):
        raise ValueError("controller image lacks the required heap-free SDK path")
    memory = kernel.image_sections("arm-none-eabi-", image, 262144, 0x20000000, names)
    cwd = Path.cwd()
    try:
        os.chdir(work)
        memory.update(kernel.m1.trace_arm(image, work / "registers.trace", names, False))
    finally:
        os.chdir(cwd)
    targets = json.loads(BUDGETS.read_text())["sram_targets"]
    model = next(row for row in targets if row["id"] == "RAM-REALTIME")
    budget = {key: model[key] for key in ("communication", "stack", "application")}
    budget["margin"] = model["expect"]["reserve_bytes"]
    capacity = model["capacity"]
    remaining = capacity - memory["static_span"] - memory["stack_bytes"]
    if (sum(budget.values()) != capacity or memory["static_span"] > budget["communication"] or
            not 0 < memory["stack_bytes"] <= budget["stack"] or
            remaining < budget["application"] + budget["margin"] or
            not 0 < memory["flash_span"] <= 262144 or memory["instructions_reset_to_exit_trap"] <= 0):
        raise ValueError("Cortex-M0 workload exceeds the M0 RAM-REALTIME reference budget")
    memory.update(sram_capacity=capacity, model_budget=budget, remaining_sram=remaining,
                  after_application_reserve=remaining - budget["application"],
                  elf_sha256=hashlib.sha256(image.read_bytes()).hexdigest(),
                  linked_api=sorted(name for name in names if name.startswith("xlink_")))
    return memory


def run(mailbox, output):
    with mailbox.open("rb") as source:
        data = source.read(9)
    if len(data) != 8:
        raise ValueError("the leaf Compact mailbox must contain exactly eight bytes")
    with tempfile.TemporaryDirectory(prefix="xlink-robot-controller-") as directory:
        work = Path(directory)
        build = work / "build"
        flags = "-Os -DNDEBUG -fno-lto"
        subprocess.run(["cmake", "-S", HERE, "-B", build, "-G", "Ninja",
                        "-DCMAKE_BUILD_TYPE=MinSizeRel", f"-DCMAKE_C_FLAGS_MINSIZEREL={flags}",
                        f"-DCMAKE_TOOLCHAIN_FILE={ROOT}/cmake/toolchains/cortex-m0.cmake",
                        "-DXLINK_BUILD_MESSAGING=OFF", "-DXLINK_BUILD_NETWORK=OFF",
                        "-DXLINK_BUILD_MANAGEMENT=OFF", "-DXLINK_BUILD_SECURITY=OFF"], check=True)
        subprocess.run(["cmake", "--build", build, "--target", "controller"], check=True)
        (work / "leaf.bin").write_bytes(data)
        row = execute(build / "controller.elf", work)
        status = (work / "status.bin").read_bytes()
        if len(status) != 51:
            raise ValueError("Cortex-M0 did not export one complete 51-byte status sample")
        row["toolchain"] = kernel.tool_versions("arm", "arm-none-eabi-")
        row.update(mcu="cortex-m0", optimization=flags,
                   input_sha256=hashlib.sha256(data).hexdigest(),
                   status_sha256=hashlib.sha256(status).hexdigest(), status_bytes=len(status))
        output.mkdir(parents=True, exist_ok=True)
        for name in ("controller.elf", "controller.map"):
            shutil.copyfile(build / name, output / name)
        (output / "status.bin").write_bytes(status)
        (output / "controller.json").write_text(json.dumps(row, indent=2) + "\n")
        print(f"Cortex-M0 controller: Flash={row['flash_span']}, static={row['static_span']}, "
              f"observed stack={row['stack_bytes']}, remaining SRAM={row['remaining_sram']} bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, required=True, help="8-byte Compact CAN mailbox")
    parser.add_argument("--output", type=Path, required=True, help="ELF, map, status.bin and ledger")
    args = parser.parse_args()
    run(args.input, args.output)
