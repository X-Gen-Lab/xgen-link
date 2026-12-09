#!/usr/bin/env python3
"""Cross-link the two STM32 reference providers against their pinned CMSIS headers."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
LOCK = json.loads((HERE / "dependencies.json").read_text())
BOARDS = {
    "f4": ("stm32f407", "STM32F407xx", "bxcan"),
    "g4": ("stm32g474", "STM32G474xx", "fdcan"),
}
COMMON = (
    ROOT / "ports/stm32/can.c",
    ROOT / "ports/stm32/uart_dma.c",
    ROOT / "src/bindings/can/frame.c",
    ROOT / "src/bindings/uart/uart.c",
    HERE / "irq.c",
    HERE / "uart.c",
    HERE / "link_probe.c",
)
REQUIRED = {
    "xlink_stm32_can_init", "xlink_stm32_can_offer", "xlink_stm32_can_poll",
    "xlink_stm32_can_read", "xlink_stm32_can_stop",
    "xlink_stm32_uart_dma_init", "xlink_stm32_uart_dma_write",
    "xlink_stm32_uart_dma_rx_step", "xlink_stm32_uart_dma_tx_step",
    "xlink_stm32_uart_dma_stop",
    "xlink_example_irq_wake", "xlink_example_irq_fence",
    "xlink_example_can_ops", "xlink_example_uart_ops",
}


def run(*command):
    return subprocess.check_output(command, text=True, stderr=subprocess.STDOUT)


def verify_checkout(key, path):
    revision = run("git", "-C", path, "rev-parse", "HEAD").strip()
    if revision != LOCK[key]["revision"] or run("git", "-C", path, "status", "--porcelain", "-uno"):
        raise ValueError(f"{key} requires an unmodified checkout of {LOCK[key]['revision']}")
    return revision


def check(key, core, cmsis, output, prefix):
    name, define, controller = BOARDS[key]
    source = output / name
    source.mkdir(parents=True, exist_ok=True)
    elf = source / (name + ".elf")
    mapping = source / (name + ".map")
    compiler = prefix + "gcc"
    flags = (
        "-std=c11", "-mcpu=cortex-m4", "-mthumb", "-Os", "-Wall", "-Wextra",
        "-Werror", "-Wconversion", "-ffunction-sections", "-fdata-sections",
        "-fstack-usage", "-isystem", core / "CMSIS/Core/Include", "-isystem",
        cmsis / "Include", f"-D{define}", "-I", ROOT / "include",
    )
    objects = []
    with tempfile.TemporaryDirectory(prefix="xlink-stm32-") as scratch:
        for index, path in enumerate((*COMMON, HERE / (controller + ".c"))):
            obj = Path(scratch) / f"{index}-{path.stem}.o"
            run(compiler, *flags, "-c", path, "-o", obj)
            stack = obj.with_suffix(".su")
            (source / stack.name).write_bytes(stack.read_bytes())
            objects.append(obj)
        run(compiler, "-mcpu=cortex-m4", "-mthumb", "-nostartfiles",
            "-specs=nano.specs", "-specs=nosys.specs", "-Wl,--gc-sections,-e,main",
            *(f"-Wl,--undefined={symbol}" for symbol in sorted(REQUIRED)),
            f"-Wl,-Map={mapping}", *objects, "-o", elf)

    binary = elf.read_bytes()
    if binary[:6] != b"\x7fELF\x01\x01" or int.from_bytes(binary[18:20], "little") != 40:
        raise ValueError(f"{name} did not link as ARM ELF32")
    symbols = {line.split()[-1] for line in run(prefix + "nm", elf).splitlines() if line}
    if not REQUIRED <= symbols or symbols & {"malloc", "calloc", "realloc", "free", "_sbrk"}:
        raise ValueError(f"{name} has missing providers or an unexpected heap dependency")
    _, row = run(prefix + "size", "-B", elf).splitlines()
    text, data, bss = (int(value) for value in row.split()[:3])
    report = {
        "target": name,
        "evidence": "compiled_and_linked",
        "can": controller,
        "compiler": run(compiler, "--version").splitlines()[0],
        "cmsis_core": LOCK["core"]["revision"],
        "cmsis_device": LOCK[key]["revision"],
        "elf_sha256": hashlib.sha256(binary).hexdigest(),
        "linked_sections": {"text": text, "data": data, "bss": bss},
    }
    (source / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"{name} {controller} and UART DMA cross-linked, {text} text, {data} data, {bss} bss bytes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cmsis-core", type=Path, required=True)
    parser.add_argument("--cmsis-f4", type=Path, required=True)
    parser.add_argument("--cmsis-g4", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--prefix", default="arm-none-eabi-")
    args = parser.parse_args()
    try:
        verify_checkout("core", args.cmsis_core)
        for key, source in (("f4", args.cmsis_f4), ("g4", args.cmsis_g4)):
            verify_checkout(key, source)
            check(key, args.cmsis_core, source, args.output, args.prefix)
    except subprocess.CalledProcessError as error:
        parser.exit(1, error.output)
    except ValueError as error:
        parser.exit(1, str(error) + "\n")


if __name__ == "__main__":
    main()
