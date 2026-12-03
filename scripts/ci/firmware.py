#!/usr/bin/env python3
"""Verify a reference ELF on its simulator, optionally observing its live stack."""
import argparse
import os
from pathlib import Path
import re
import selectors
import subprocess
import tempfile
import time


def run(target, image, trace=None):
    if target == "avr":
        command = ["simavr", "-m", "atmega328p", "-f", "16000000"]
    elif target == "msp430":
        command = ["msp430-elf-run"]
        if trace is not None:
            command += ["--trace-register=on", f"--trace-file={trace}"]
    else:
        command = ["qemu-system-arm", "-M", "microbit", "-nographic", "-semihosting"]
        if trace is not None:
            command += ["-accel", "tcg,one-insn-per-tb=on", "-d", "cpu,nochain", "-D", trace]
        command += ["-kernel"]
    with subprocess.Popen([*command, image], stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as child:
        output = bytearray()
        try:
            with selectors.DefaultSelector() as selector:
                selector.register(child.stdout, selectors.EVENT_READ)
                end = time.monotonic() + 20
                while time.monotonic() < end and len(output) < 65536:
                    if not selector.select(max(0, end - time.monotonic())):
                        break
                    block = os.read(child.stdout.fileno(), 4096)
                    if not block:
                        break
                    output.extend(block)
                    if target == "avr" and b"XLINK PASS" in output:
                        break
            if target == "avr":
                child.terminate()
            result = child.wait(timeout=2)
            print(output.decode(errors="replace").strip(), flush=True)
            if b"XLINK PASS" not in output or (target != "avr" and result != 0):
                raise SystemExit(f"{target} did not complete {image.name}")
        finally:
            if child.poll() is None:
                child.kill()


def msp430_samples(lines, symbols):
    """Include every architectural SP write from CRT initialization to exit."""
    writes = re.compile(r"^reg:\s+(0x[\da-f]+)\s+-PUT: (0x[\da-f]+|0) -> (SP|PC)$")
    saw_main = returned = False
    last_sp = None
    for line in lines:
        match = writes.match(line.rstrip())
        if not match:
            continue
        pc, value = (int(field, 16) for field in match.group(1, 2))
        if match[3] == "SP":
            if last_sp is None and (pc != symbols["_start"] or value != symbols["__stack"]):
                raise SystemExit("MSP430 trace missed the initial stack assignment")
            last_sp = value
            yield value
        else:
            saw_main |= value == symbols["main"]
            if value == symbols["__crt0_call_exit"]:
                returned = saw_main and last_sp == symbols["__stack"]
    if not returned:
        raise SystemExit("MSP430 trace missed the return from main to the CRT stack top")


def arm_samples(lines, symbols, image):
    """QEMU dumps registers before each instruction including the exit trap."""
    registers = re.compile(r"^R12=[\da-f]+ R13=([\da-f]+) R14=[\da-f]+ R15=([\da-f]+)")
    first = True
    saw_main = False
    operation = last_operation = last_pc = None
    for line in lines:
        if line.startswith("R00="):
            operation = int(line[4:12], 16)
        match = registers.match(line)
        if not match:
            continue
        sp, pc = (int(field, 16) for field in match.groups())
        if first and (pc != symbols["Reset_Handler"] or sp != symbols["__stack_top"]):
            raise SystemExit("Cortex-M0 trace missed the reset vector and initial SP")
        first = False
        saw_main |= pc == symbols["main"]
        last_operation, last_pc = operation, pc
        yield sp
    if not saw_main or last_operation != 0x20:  # SYS_EXIT_EXTENDED from Reset_Handler
        raise SystemExit("Cortex-M0 trace missed main or the final semihosted exit")
    instruction = subprocess.check_output([
        "arm-none-eabi-objdump", "-d", f"--start-address={last_pc}",
        f"--stop-address={last_pc + 2}", image,
    ], text=True)
    if not re.search(rf"^\s*{last_pc:x}:\s+beab\s+bkpt\b", instruction, re.MULTILINE):
        raise SystemExit("Cortex-M0 trace ended before the semihosting breakpoint")


def observe(target, image):
    prefix = {"avr": "avr-", "msp430": "msp430-elf-", "arm": "arm-none-eabi-"}[target]
    subprocess.run([prefix + "size", image], check=True)
    with tempfile.TemporaryDirectory(prefix="xlink-stack-") as directory:
        if target == "avr":
            source = Path(__file__).resolve().parents[2] / "tests/integration/firmware/avr_stack.c"
            observer = Path(directory) / "observe"
            subprocess.run(["cc", source, "-lsimavr", "-o", observer], check=True)
            result = subprocess.run([observer, image], stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, timeout=30)
            print(result.stdout.decode(errors="replace").strip())
            if result.returncode != 0 or b"XLINK PASS" not in result.stdout:
                raise SystemExit("ATmega328P did not finish the observed workload")
            return

        trace = Path(directory) / "registers.log"
        run(target, image, trace)
        symbols = {}
        for line in subprocess.check_output([prefix + "nm", "--defined-only", image], text=True).splitlines():
            address, _, name = line.split(maxsplit=2)
            symbols[name] = int(address, 16)
        with trace.open() as lines:
            if target == "arm":
                floor, top, alignment = symbols["__bss_end"], symbols["__stack_top"], 4
                samples = arm_samples(lines, symbols, image)
            else:
                floor, top, alignment = symbols["_end"], symbols["__stack"], 2
                samples = msp430_samples(lines, symbols)
            lowest, count = top, 0
            for sp in samples:
                if not floor <= sp <= top or sp % alignment:
                    raise SystemExit(f"{target} SP {sp:#x} violates the {alignment}-byte aligned "
                                     f"linked stack range [{floor:#x}, {top:#x}]")
                lowest, count = min(lowest, sp), count + 1
        if lowest == top:
            raise SystemExit(f"No active {target} stack observed")
        print(f"stack top={top:#x} lowest={lowest:#x} static end={floor:#x} "
              f"observed={top - lowest} bytes samples={count}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=["avr", "msp430", "arm"])
    parser.add_argument("image", type=Path)
    parser.add_argument("--stack", action="store_true", help="report linked sections and trace the live SP")
    args = parser.parse_args()
    if args.stack:
        observe(args.target, args.image.resolve())
    else:
        run(args.target, args.image.resolve())
