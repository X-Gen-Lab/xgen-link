#!/usr/bin/env python3
"""Build the F407 SRAM probe and optionally capture bench evidence."""

import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import time

from check import HERE, ROOT, verify_checkout


RAM = 0x20000000
STACK_TOP = RAM + 112 * 1024
FLASH = 0x08000000
FLASH_BYTES = 1024 * 1024
RESULT = (
    "magic", "phase", "error", "echoes", "corrupt_frames", "stop_requests",
    "rx_enabled_before_stop", "rx_dma_cr", "tx_dma_cr", "usart_cr1",
    "usart_cr3", "usart_status", "dma_low_status", "dma_high_status",
    "rx_remaining", "tx_remaining", "tx_fifo_warnings",
)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(*args, log=None, timeout=60):
    try:
        process = subprocess.run(
            list(map(str, args)), cwd=ROOT, stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            errors="replace", timeout=timeout,
        )
    except subprocess.TimeoutExpired as error:
        if log:
            partial = error.stdout or b""
            log.write_text(partial.decode("utf-8", errors="replace"), encoding="utf-8")
        raise
    if log:
        log.write_text(process.stdout, encoding="utf-8")
    require(process.returncode == 0,
            f"{args[0]} exited {process.returncode}: {process.stdout[-1800:]}")
    return process.stdout


def inspect_image(elf, binary, symbol_map):
    image = elf.read_bytes()
    require(image[:7] == b"\x7fELF\x01\x01\x01", "expected little-endian ELF32")
    kind, machine, _, entry, phoff = struct.unpack_from("<HHIII", image, 16)
    phsize, phcount = struct.unpack_from("<HH", image, 42)
    require(kind == 2 and machine == 40 and phsize == 32,
            "expected a Cortex-M executable with ELF32 program headers")
    segments = []
    for index in range(phcount):
        kind, _, address, physical, size, memory, flags, _ = struct.unpack_from(
            "<8I", image, phoff + index * phsize)
        if kind != 1:
            continue
        require(address == physical and RAM <= address < address + memory <= STACK_TOP,
                "a loadable segment is outside DMA-accessible SRAM1")
        require(size <= memory, "invalid ELF segment sizes")
        segments.append({"address": address, "file_bytes": size,
                         "memory_bytes": memory, "flags": flags})
    require(segments and min(row["address"] for row in segments) == RAM,
            "image must start at the SRAM1 base")
    raw = binary.read_bytes()
    stack, reset = struct.unpack_from("<II", raw)
    require(stack == STACK_TOP and reset == entry and reset & 1 and
            RAM + 64 <= (reset & ~1) < RAM + len(raw) <= STACK_TOP,
            "invalid stack or Thumb reset vector in the RAM image")
    match = re.search(r"^([0-9a-fA-F]+) ([0-9a-fA-F]+) b s_result$",
                      symbol_map, re.MULTILINE)
    require(match is not None, "probe result symbol missing")
    result_address, size = (int(value, 16) for value in match.groups())
    require(size == 4 * len(RESULT) and
            RAM <= result_address < result_address + size <= STACK_TOP,
            "unexpected probe result location or size")
    return {"stack": stack, "reset_vector": reset, "result_address": result_address,
            "load_segments": segments, "binary_bytes": len(raw)}


def build(args, output):
    revisions = {"core": verify_checkout("core", args.cmsis_core),
                 "f4": verify_checkout("f4", args.cmsis_f4)}
    elf, binary = output / "probe.elf", output / "probe.bin"
    compiler = args.tool_prefix + "gcc"
    sources = [HERE / "jiaoyang_probe.c", HERE / "irq.c", HERE / "uart.c",
               ROOT / "ports/stm32/uart_dma.c", ROOT / "src/bindings/uart/uart.c"]
    linker = HERE / "jiaoyang_ram.ld"
    run(compiler, "-std=c11", "-mcpu=cortex-m4", "-mthumb", "-Os", "-Wall",
        "-Wextra", "-Werror", "-Wconversion", "-ffunction-sections", "-fdata-sections",
        "-DSTM32F407xx", "-I", ROOT / "include", "-isystem",
        args.cmsis_core / "CMSIS/Core/Include", "-isystem", args.cmsis_f4 / "Include",
        "-nostartfiles", "--specs=nano.specs", "--specs=nosys.specs",
        "-Wl,--gc-sections", f"-Wl,-Map={output / 'probe.map'}", "-T", linker,
        *sources, "-o", elf, log=output / "build.log")
    run(args.tool_prefix + "objcopy", "-O", "binary", elf, binary)
    run(args.tool_prefix + "readelf", "-lW", elf, log=output / "segments.txt")
    symbols = run(args.tool_prefix + "nm", "-S", elf)
    return {**inspect_image(elf, binary, symbols),
            "source_revision": run("git", "rev-parse", "HEAD").strip(),
            "source_tree": run("git", "rev-parse", "HEAD^{tree}").strip(),
            "source_clean": not run("git", "status", "--porcelain").strip(),
            "cmsis": revisions, "compiler": run(compiler, "--version").splitlines()[0],
            "elf_sha256": sha(elf), "binary_sha256": sha(binary),
            "map_sha256": sha(output / "probe.map"),
            "sources_sha256": {path.relative_to(ROOT).as_posix(): sha(path)
                               for path in (*sources, linker, Path(__file__).resolve())}}


def crc32c(data):
    value = 0xFFFFFFFF
    for byte in data:
        value ^= byte
        for _ in range(8):
            value = (value >> 1) ^ (0x82F63B78 if value & 1 else 0)
    return value ^ 0xFFFFFFFF


def frame(record, corrupt=False):
    data = record + struct.pack("<I", crc32c(record) ^ int(corrupt))
    return data.replace(b"\xdb", b"\xdb\xdd").replace(b"\xc0", b"\xdb\xdc") + b"\xc0"


def serial_contract(port, log, echoes):
    def received(expected):
        raw = port.read_until(b"\xc0", 32)
        print(f"RX {raw.hex(' ')}", file=log, flush=True)
        require(raw == frame(expected), f"expected record {expected.hex()}, saw {raw.hex()}")

    def send(record, corrupt=False):
        raw = frame(record, corrupt)
        print(f"TX {raw.hex(' ')}", file=log, flush=True)
        require(port.write(raw) == len(raw), "short serial write")

    received(b"\x80\x00\x00\xdb")
    for sequence in range(1, echoes + 1):
        marker = 0xC0 if sequence % 2 else 0xDB
        payload = struct.pack("<HB", sequence, marker)
        if sequence == 6:
            send(b"\x01\xee\xee\xc0", corrupt=True)
            port.timeout = 0.25
            unexpected = port.read(1)
            print(f"RX after bad CRC in 250 ms: {unexpected.hex() or 'none'}",
                  file=log, flush=True)
            require(not unexpected, "corrupt frame generated a response")
            port.timeout = 2
        send(b"\x01" + payload)
        received(b"\x81" + payload)
    send(b"\x02\xfe\x00\xdb")
    received(b"\x82\xfe\x00\xdb")


def jlink(args, output, stage, *commands, timeout=60):
    script = output / f"{stage}.jlink"
    script.write_text("\n".join((*commands, "exit", "")), encoding="ascii")
    log = run(args.jlink, "-NoGui", "1", "-ExitOnError", "1", "-Device",
              "STM32F407IG", "-If", "SWD", "-Speed", "1000", "-AutoConnect", "1",
              "-CommandFile", script, log=output / f"{stage}.log", timeout=timeout)
    require("Cortex-M4 identified" in log and "****** Error" not in log,
            f"J-Link failed at {stage}; see {stage}.log")
    return log


def memory(log, address, count, digits=8):
    values = {}
    for line in log.splitlines():
        match = re.search(r"\b([0-9A-Fa-f]{8})\s*=\s*(.*)", line)
        if match:
            start = int(match[1], 16)
            for index, word in enumerate(match[2].split()):
                if not re.fullmatch(f"[0-9A-Fa-f]{{{digits}}}", word):
                    break
                values[start + index * (digits // 2)] = int(word, 16)
    addresses = range(address, address + count * (digits // 2), digits // 2)
    require(all(item in values for item in addresses), f"missing SWD read at {address:#x}")
    return [values[item] for item in addresses]


def flash_snapshot(args, output, path, stage):
    log = jlink(args, output, stage, "mem32 0xE0042000 1", "mem16 0x1FFF7A22 1",
                f'savebin "{path.as_posix()}" {FLASH:#x} {FLASH_BYTES:#x}', timeout=150)
    idcode = memory(log, 0xE0042000, 1)[0]
    size = memory(log, 0x1FFF7A22, 1, digits=4)[0] * 1024
    require(idcode & 0xFFF == 0x413 and size == FLASH_BYTES,
            "unexpected silicon identity or Flash size")
    voltage = re.search(r"VTref=([0-9.]+)V", log)
    require(voltage is not None and 3.0 <= float(voltage[1]) <= 3.6,
            "unexpected target voltage")
    require(path.stat().st_size == size, "incomplete Flash snapshot")
    return {"vtref_v": float(voltage[1]), "idcode": idcode,
            "flash_bytes": size, "sha256": sha(path)}


def check_result(result, echoes):
    expected = {"magic": 0x584C4634, "phase": 2, "error": 0, "echoes": echoes,
                "corrupt_frames": 1, "stop_requests": 1, "rx_enabled_before_stop": 1}
    require(all(result[key] == value for key, value in expected.items()),
            f"unexpected target result: {result}")
    require(not (result["rx_dma_cr"] & 1 or result["tx_dma_cr"] & 1 or
                 result["usart_cr1"] & 0x0C or result["usart_cr3"] & 0xC0) and
            result["usart_status"] & 0x40 and result["tx_remaining"] == 0,
            "DMA or USART still active after stop")


def capture_and_restore(args, output, scratch, report):
    try:
        address = report["result_address"]
        # The final serial ACK can arrive just before the owner completes stop.
        time.sleep(0.1)
        log = jlink(args, output, "swd-result", f"mem32 {address:#x} {len(RESULT)}")
        report["target_result"] = dict(zip(RESULT, memory(log, address, len(RESULT))))
        report["flash_after"] = flash_snapshot(args, output, scratch / "after.bin", "swd-after")
        report["flash_preserved"] = (
            report["flash_before"]["sha256"] == report["flash_after"]["sha256"])
    finally:
        # Restore normal execution from the original boot image.
        jlink(args, output, "swd-restore", "r", "h", "g")


def bench(args, output, report):
    try:
        import serial
    except ImportError as error:
        raise ValueError("bench mode requires pyserial==3.5") from error

    require(crc32c(b"123456789") == 0xE3069283, "invalid host CRC32C")
    report["serial"] = {"port": args.port, "baud": 115200, "format": "8N1",
                        "expected_echoes": args.echoes, "pyserial": serial.VERSION}
    port = serial.Serial(baudrate=115200, timeout=2, write_timeout=2)
    port.port = args.port
    port.dtr = port.rts = False
    with tempfile.TemporaryDirectory(prefix="xlink-flash-compare-") as scratch:
        path = Path(scratch)
        report["flash_before"] = flash_snapshot(args, output, path / "before.bin", "swd-before")
        port.open()
        try:
            port.reset_input_buffer()
            binary = output / "probe.bin"
            try:
                jlink(args, output, "swd-load", "r", "h",
                      f'loadfile "{binary.as_posix()}" {RAM:#x} noreset',
                      f'verifybin "{binary.as_posix()}" {RAM:#x}',
                      f'wreg MSP {report["stack"]:#x}',
                      f'setpc {report["reset_vector"] & ~1:#x}', "g")
                with (output / "serial.log").open("w", encoding="utf-8") as log:
                    serial_contract(port, log, args.echoes)
            finally:
                capture_and_restore(args, output, path, report)
        finally:
            port.close()
    require(report["flash_preserved"], "Flash hashes differ across the bench run")
    check_result(report["target_result"], args.echoes)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--cmsis-core", type=Path, default=ROOT / "build/dependencies/cmsis-core")
    parser.add_argument("--cmsis-f4", type=Path, default=ROOT / "build/dependencies/cmsis-f4")
    parser.add_argument("--tool-prefix", default="arm-none-eabi-")
    parser.add_argument("--port", help="serial port for the powered, unloaded bench")
    parser.add_argument("--jlink", type=Path, help="J-Link Commander executable")
    parser.add_argument("--echoes", type=int, default=10, help="number of valid echo records")
    args = parser.parse_args()
    if bool(args.port) != bool(args.jlink):
        parser.error("--port and --jlink are required together for bench mode")
    if not 6 <= args.echoes <= 65535:
        parser.error("--echoes must be between 6 and 65535")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {"board": "EmbedFire Jiaoyang STM32F407IGT6",
              "scope": "single-board UART DMA probe", "started_utc": datetime.now(timezone.utc).isoformat()}
    try:
        report.update(build(args, output))
        if args.port:
            bench(args, output, report)
        report["result"] = "passed" if args.port else "built-and-inspected"
    except (ValueError, OSError, subprocess.TimeoutExpired) as error:
        report.update(result="failed", error=str(error))
    finally:
        report["logs_sha256"] = {path.name: sha(path) for path in sorted(output.glob("*.log"))}
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"{report['result']}: {output / 'report.json'}")
    if report["result"] == "failed":
        parser.exit(1, report["error"] + "\n")


if __name__ == "__main__":
    main()
