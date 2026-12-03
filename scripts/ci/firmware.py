#!/usr/bin/env python3
"""Run the tiny RPC receiver on one reference CPU and verify its result marker."""
import argparse
import os
from pathlib import Path
import selectors
import subprocess
import sys
import time


def run(target, image):
    if target == "avr":
        command = ["simavr", "-m", "atmega328p", "-f", "16000000", image]
    elif target == "msp430":
        command = ["msp430-elf-run", image]
    else:
        command = ["qemu-system-arm", "-M", "microbit", "-nographic",
                   "-semihosting", "-kernel", image]
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as child:
        output = bytearray()
        try:
            selector = selectors.DefaultSelector()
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
            print(output.decode(errors="replace").strip())
            if b"XLINK PASS" not in output or (target != "avr" and result != 0):
                raise SystemExit(f"{target} did not complete the RPC example")
        finally:
            if child.poll() is None:
                child.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=["avr", "msp430", "arm"])
    parser.add_argument("image", type=Path)
    args = parser.parse_args()
    run(args.target, args.image.resolve())
