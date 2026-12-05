#!/usr/bin/env python3
"""Link and exercise bounded M4 endpoints and observe their target memory use."""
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
ROOT = HERE.parents[2]
spec = importlib.util.spec_from_file_location("xlink_m2_measure", HERE.parent / "kernel/measure.py")
m2 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m2)
m1 = m2.m1
TARGETS = {
    "atmega328p": ("avr", "avr-", 0x800100, 2048, 32768),
    "attiny85": ("attiny85", "avr-", 0x800060, 512, 8192),
    "cortex-m0": ("cortex-m0", "arm-none-eabi-", 0x20000000, 16384, 262144),
}
CASES = {
    "reliable": ("xlink_delivery_", {"init", "submit", "ingress", "resolve", "step"}),
    "stream": ("xlink_stream_", {"init", "open", "accept", "write", "finish", "step"}),
}


def source_digest(mcu):
    inputs = [HERE / path for path in ("CMakeLists.txt", "measure.py", "reliable.c", "stream.c")]
    inputs += [ROOT / path for path in ("CMakeLists.txt", "include/xlink/base/status.h",
                                        "include/xlink/codec/canonical.h",
                                        "cmake/toolchains/" + TARGETS[mcu][0] + ".cmake")]
    inputs += [Path(m1.__file__), Path(m2.__file__)]
    # The local workloads link logical messaging without its CAN adapter.
    for module in ("port", "delivery", "stream"):
        inputs += [ROOT / f"src/messaging/{module}.c", ROOT / f"include/xlink/messaging/{module}.h"]
    if mcu == "cortex-m0":
        inputs += [m1.FIRMWARE / "cortex_m0.c", m1.FIRMWARE / "cortex-m0.ld", ROOT / "tools/support/firmware/observe.py"]
    else:
        inputs.append(m1.FIRMWARE / "avr_stack.c")
    return m2.source_digest(inputs)


def optimization(mcu):
    flags = "-Os -DNDEBUG -fno-lto"
    return flags + " -mcall-prologues" if mcu == "attiny85" else flags


def configure(build, mcu=None):
    toolchain = TARGETS[mcu][0] if mcu in TARGETS else mcu
    command = ["cmake", "-S", HERE, "-B", build, "-G", "Ninja",
               "-DXLINK_BUILD_MESSAGING=ON", "-DXLINK_BUILD_CODEC=ON", "-DXLINK_BUILD_TRANSPORT=OFF",
               "-DXLINK_BUILD_NETWORK=OFF", "-DXLINK_BUILD_GATEWAY=OFF",
               "-DXLINK_BUILD_TIME=OFF", "-DXLINK_BUILD_SECURITY=OFF",
               "-DCMAKE_BUILD_TYPE=MinSizeRel", "-DCMAKE_C_FLAGS_MINSIZEREL=" + optimization(mcu)]
    if toolchain:
        command.append(f"-DCMAKE_TOOLCHAIN_FILE={ROOT}/cmake/toolchains/{toolchain}.cmake")
    m1.execute(command)


def build_case(build, case):
    m1.execute(["cmake", "--build", build, "--target", f"m4_{case}"])


def tool_versions(mcu):
    prefix = TARGETS[mcu][1]
    if mcu != "atmega328p":
        return m2.tool_versions("arm" if mcu == "cortex-m0" else "avr", prefix)
    row = m2.tool_versions("avr", prefix)
    row["library_sha256"] = {}
    for name in ("libgcc.a", "libc.a", "crtatmega328p.o"):
        path = Path(m1.execute([prefix + "gcc", "-mmcu=atmega328p", "-print-file-name=" + name]))
        row["library_sha256"][name] = hashlib.sha256(path.read_bytes()).hexdigest()
    return row


def verify_api(names, case):
    own, suffixes = CASES[case]
    required = {own + suffix for suffix in suffixes}
    m1.require(required <= names.keys(), f"{case}: missing linked production entry points")
    forbidden_prefixes = ("xlink_kernel_", "xlink_transport_", "xlink_canonical_", "xlink_compact_")
    forbidden_prefixes += tuple(prefix for prefix, _ in CASES.values() if prefix != own)
    forbidden = m2.HEAP.intersection(names) | {symbol for symbol in names if symbol.startswith(forbidden_prefixes)}
    m1.require(not forbidden, f"{case}: unexpected linked code {sorted(forbidden)}")
    return sorted(symbol for symbol in names if symbol.startswith("xlink_"))


def observe_avr(build, image, mcu):
    observer = build / "observer"
    if not observer.exists():
        m1.execute(["cc", "-std=c11", "-O2", m1.FIRMWARE / "avr_stack.c", "-lsimavr", "-o", observer])
    log = m1.execute([observer, image, mcu])
    fields = re.search(r"stack top=(0x\w+) lowest=(0x\w+) static end=0x\w+ observed=(\d+) bytes"
                       r"\s+main-to-exit cycles=(\d+)", log)
    m1.require(fields is not None, f"{mcu}: incomplete target stack trace")
    return dict(zip(("stack_top", "lowest_sp", "stack_bytes", "cycles_main_to_exit"),
                    (int(field, 0) for field in fields.groups())))


def measure_case(mcu, build, output, case):
    _, prefix, origin, ram, flash = TARGETS[mcu]
    filename = f"m4-{case}"
    try:
        build_case(build, case)
    except subprocess.CalledProcessError as error:
        diagnostic = (error.stdout or "") + (error.stderr or "")
        bounds = re.findall(r"region [`'](text|data)' overflowed by (\d+) bytes", diagnostic)
        if mcu != "attiny85" or not bounds:
            raise
        (output / f"{filename}.link.log").write_text(diagnostic)
        shutil.copyfile(build / f"{filename}.map", output / f"{filename}.map")
        return {"linked": False, "overflow_bytes": {key: int(value) for key, value in bounds}}
    image = output / f"{filename}.elf"
    shutil.copyfile(build / image.name, image)
    shutil.copyfile(build / f"{filename}.map", output / f"{filename}.map")
    names = m1.symbols(prefix + "nm", image)
    data = {"linked": True, "linked_api": verify_api(names, case)}
    data.update(m2.image_sections(prefix, image, flash, origin, names))
    if mcu == "cortex-m0":
        data.update(m1.trace_arm(image, build / "cpu.trace", names, False))
    else:
        data.update(observe_avr(build, image, mcu))
    data["remaining_sram"] = ram - data["static_span"] - data["stack_bytes"]
    return data


def validate(row, mcu):
    _, _, origin, ram, flash = TARGETS[mcu]
    m1.require(row["mcu"] == mcu and row["source_sha256"] == source_digest(mcu),
               f"{mcu}: archived firmware inputs changed")
    m1.require(set(row["cases"]) == set(CASES) and row["optimization"] == optimization(mcu),
               f"{mcu}: incomplete target results")
    for case, result in row["cases"].items():
        if not result["linked"]:
            overflow = result["overflow_bytes"]
            m1.require(mcu == "attiny85" and overflow and all(value > 0 for value in overflow.values()),
                       f"{mcu}: missing {case} link result")
            continue
        verify_api(dict.fromkeys(result["linked_api"]), case)
        m1.require(0 < result["text"] + result["data"] <= result["flash_span"] <= flash,
                   f"{mcu}/{case}: Flash image")
        static, stack = result["static_span"], result["stack_bytes"]
        sizes = result["sram_symbols"]
        top = origin + ram if mcu == "cortex-m0" else origin - 0x800000 + ram - 1
        count = result["instructions_reset_to_exit_trap" if mcu == "cortex-m0" else "cycles_main_to_exit"]
        m1.require(result["data"] + result["bss"] <= static == sum(sizes.values()) and
                   min(sizes.values()) >= 0 and count > 0, f"{mcu}/{case}: accounting")
        m1.require(0 < stack == top - result["lowest_sp"] and result["stack_top"] == top and
                   0 <= ram - static - stack == result["remaining_sram"], f"{mcu}/{case}: stack range")


def measure(mcu, build, output):
    output.mkdir(parents=True, exist_ok=True)
    row = {"mcu": mcu, "source_sha256": source_digest(mcu),
           "toolchain": tool_versions(mcu), "optimization": optimization(mcu)}
    configure(build, mcu)
    row["cases"] = {case: measure_case(mcu, build, output, case) for case in CASES}
    validate(row, mcu)
    (output / f"{mcu}.json").write_text(json.dumps(row, indent=2) + "\n")
    for case, result in row["cases"].items():
        if result["linked"]:
            print(f"{mcu} {case}: Flash {result['flash_span']} B, static {result['static_span']} B, "
                  f"observed stack {result['stack_bytes']} B, remaining {result['remaining_sram']} B")
        else:
            print(f"{mcu} {case}: linker overflow (bytes) {result['overflow_bytes']}")
    return row


def run_msp430(build, output):
    configure(build, "msp430")
    output.mkdir(parents=True, exist_ok=True)
    for case in CASES:
        build_case(build, case)
        image = output / f"m4-{case}.elf"
        shutil.copyfile(build / image.name, image)
        shutil.copyfile(build / f"m4-{case}.map", output / f"m4-{case}.map")
        verify_api(m1.symbols("msp430-elf-nm", image), case)
        m1.execute(["msp430-elf-run", image])
        print(f"MSP430 {case}: passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("arch", nargs="?", choices=("avr", "arm", "msp430", "all"),
                        help="execute targets in addition to the host workload")
    parser.add_argument("--output", type=Path, help="retain ELF, map and ledger under this directory")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xlink-m4-") as tmp:
        scratch = Path(tmp)
        output = (args.output or scratch / "evidence").resolve()
        host = scratch / "host"
        configure(host)
        for case in CASES:
            build_case(host, case)
            m1.execute([host / f"m4-{case}"])
        targets = {"avr": ("atmega328p", "attiny85"), "arm": ("cortex-m0",)}
        selection = tuple(TARGETS) if args.arch == "all" else targets.get(args.arch, ())
        measured = {mcu: measure(mcu, scratch / mcu, output / mcu) for mcu in selection}
        if args.arch in ("msp430", "all"):
            run_msp430(scratch / "msp430", output / "msp430")
        for mcu in TARGETS:
            reference = json.loads((HERE / f"{mcu}.json").read_text())
            validate(reference, mcu)
            if mcu in measured and measured[mcu]["toolchain"] == reference["toolchain"]:
                m1.require(measured[mcu] == reference, f"{mcu}: results changed with the same toolchain")
        print("M4 messaging workloads and archived target ledgers passed.")


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"{error.cmd[0]} returned {error.returncode}: {error.stderr or error.stdout}")
