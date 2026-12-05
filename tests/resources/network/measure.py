#!/usr/bin/env python3
"""Measure linked M5 forwarding and proxy fixtures on their target ABIs."""
import argparse
import importlib.util
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("xlink_m4_measure", HERE.parent / "messaging/measure.py")
m4 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m4)
ROOT = m4.ROOT
m2, m1 = m4.m2, m4.m1
CASES = ("router", "gateway")


def source_digest(mcu):
    inputs = [HERE / name for name in ("CMakeLists.txt", "measure.py", "router.c", "gateway.c")]
    sources = [
        "CMakeLists.txt",
        "cmake/XLinkComponents.cmake",
        "cmake/XLinkTargets.cmake",
        "include/xlink/base/status.h",
        "include/xlink/base/requirements.h",
        "include/xlink/codec/canonical.h",
        "include/xlink/messaging/delivery.h",
        "include/xlink/messaging/port.h",
        "include/xlink/network/router.h",
        "include/xlink/network/gateway.h",
        "src/codec/bytes.h",
        "src/codec/crc32c.h",
        "src/codec/canonical/record.c",
        "src/codec/canonical/record_internal.h",
        "src/messaging/delivery.c",
        "src/messaging/port.c",
        "src/network/router.c",
        "src/network/gateway.c",
        f"cmake/toolchains/{m4.TARGETS[mcu][0]}.cmake",
    ]
    inputs.extend(ROOT / name for name in sources)
    inputs.extend(Path(module.__file__) for module in (m4, m2, m1))
    if mcu == "cortex-m0":
        inputs.extend((m1.FIRMWARE / "cortex_m0.c", m1.FIRMWARE / "cortex-m0.ld",
                       ROOT / "tools/support/firmware/observe.py"))
    else:
        inputs.append(m1.FIRMWARE / "avr_stack.c")
    return m2.source_digest(inputs)


def configure(build, mcu=None):
    command = ["cmake", "-S", HERE, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=MinSizeRel",
               "-DXLINK_BUILD_TRANSPORT=OFF", "-DXLINK_BUILD_CODEC=ON", "-DXLINK_BUILD_MESSAGING=ON",
               "-DXLINK_BUILD_NETWORK=ON", "-DXLINK_BUILD_GATEWAY=ON",
               "-DXLINK_BUILD_TIME=OFF", "-DXLINK_BUILD_SECURITY=OFF",
               "-DCMAKE_C_FLAGS_MINSIZEREL=" + m4.optimization(mcu)]
    if mcu:
        toolchain = m4.TARGETS[mcu][0] if mcu in m4.TARGETS else mcu
        command.append(f"-DCMAKE_TOOLCHAIN_FILE={ROOT}/cmake/toolchains/{toolchain}.cmake")
    m1.execute(command)


def build_case(build, case):
    m1.execute(["cmake", "--build", build, "--target", f"m5_{case}"])


def verify_api(names, case):
    if case == "router":
        required = {"xlink_router_init", "xlink_router_ingress", "xlink_router_step",
                    "xlink_canonical_inspect", "xlink_canonical_forward"}
        forbidden = ("xlink_gateway_", "xlink_delivery_", "xlink_messaging_", "xlink_stream_")
    else:
        required = {"xlink_gateway_init", "xlink_gateway_receive", "xlink_gateway_complete",
                    "xlink_gateway_step", "xlink_delivery_submit", "xlink_delivery_ingress",
                    "xlink_delivery_resolve", "xlink_delivery_step"}
        forbidden = ("xlink_router_", "xlink_stream_", "xlink_canonical_")
    forbidden += ("xlink_kernel_", "xlink_transport_", "xlink_compact_",
                  "xlink_protected_", "xlink_security_", "xlink_time_", "xlink_management_")
    m1.require(required <= names.keys(), f"{case}: missing production API {sorted(required - names.keys())}")
    unexpected = m2.HEAP.intersection(names) | {name for name in names if name.startswith(forbidden)}
    m1.require(not unexpected, f"{case}: unexpected linked symbols {sorted(unexpected)}")
    return sorted(name for name in names if name.startswith("xlink_"))


def measure_case(build, output, mcu, case):
    _, prefix, origin, ram, flash = m4.TARGETS[mcu]
    filename = f"m5-{case}"
    try:
        build_case(build, case)
    except subprocess.CalledProcessError as error:
        diagnostic = (error.stdout or "") + (error.stderr or "")
        overflow = re.findall(r"region [`'](text|data)' overflowed by (\d+) bytes", diagnostic)
        if mcu != "attiny85" or not overflow:
            raise
        shutil.copyfile(build / f"{filename}.map", output / f"{filename}.map")
        (output / f"{filename}.link.log").write_text(diagnostic)
        return {"linked": False, "overflow_bytes": {k: int(v) for k, v in overflow}}
    image = output / f"{filename}.elf"
    shutil.copyfile(build / image.name, image)
    shutil.copyfile(build / f"{filename}.map", output / f"{filename}.map")
    names = m1.symbols(prefix + "nm", image)
    row = {"linked": True, "linked_api": verify_api(names, case)}
    row.update(m2.image_sections(prefix, image, flash, origin, names))
    if mcu == "cortex-m0":
        row.update(m1.trace_arm(image, build / "cpu.trace", names, False))
    else:
        row.update(m4.observe_avr(build, image, mcu))
    row["remaining_sram"] = ram - row["static_span"] - row["stack_bytes"]
    return row


def validate(row, mcu):
    _, _, origin, ram, flash = m4.TARGETS[mcu]
    m1.require(row["mcu"] == mcu and row["source_sha256"] == source_digest(mcu),
               f"{mcu}: archived firmware inputs changed")
    m1.require(set(row["cases"]) == set(CASES) and row["optimization"] == m4.optimization(mcu),
               f"{mcu}: incomplete target results")
    for case, result in row["cases"].items():
        if not result["linked"]:
            overflow = result["overflow_bytes"]
            m1.require(mcu == "attiny85" and overflow and all(v > 0 for v in overflow.values()),
                       f"{mcu}/{case}: missing link result")
            continue
        verify_api(dict.fromkeys(result["linked_api"]), case)
        static, stack = result["static_span"], result["stack_bytes"]
        stack_top = origin + ram if mcu == "cortex-m0" else origin - 0x800000 + ram - 1
        clock = "instructions_reset_to_exit_trap" if mcu == "cortex-m0" else "cycles_main_to_exit"
        m1.require(0 < result["text"] + result["data"] <= result["flash_span"] <= flash,
                   f"{mcu}/{case}: Flash bounds")
        symbols = result["sram_symbols"]
        m1.require(result["data"] + result["bss"] <= static == sum(symbols.values()) and
                   all(size >= 0 for size in symbols.values()),
                   f"{mcu}/{case}: SRAM ledger")
        buffers = {"s_buffers": 102} if case == "router" else {
            "s_association_bytes": 2, "s_pending_bytes": 2,
            "s_request_bytes": 2, "s_result_bytes": 2,
        }
        m1.require(all(symbols.get(name) == size for name, size in buffers.items()),
                   f"{mcu}/{case}: dedicated workload buffers")
        m1.require(result[clock] > 0 and result["stack_top"] == stack_top and
                   0 < stack == stack_top - result["lowest_sp"] and
                   0 <= result["remaining_sram"] == ram - static - stack,
                   f"{mcu}/{case}: execution or stack bounds")


def measure(build, output, mcu):
    output.mkdir(parents=True, exist_ok=True)
    row = {"mcu": mcu, "source_sha256": source_digest(mcu), "toolchain": m4.tool_versions(mcu),
           "optimization": m4.optimization(mcu)}
    configure(build, mcu)
    row["cases"] = {case: measure_case(build, output, mcu, case) for case in CASES}
    validate(row, mcu)
    (output / f"{mcu}.json").write_text(json.dumps(row, indent=2) + "\n")
    for case, result in row["cases"].items():
        if result["linked"]:
            print(f"{mcu} {case}: Flash {result['flash_span']} B, static SRAM {result['static_span']} B, "
                  f"observed stack {result['stack_bytes']} B, remaining SRAM {result['remaining_sram']} B")
        else:
            print(f"{mcu} {case}: linker overflow (bytes) {result['overflow_bytes']}")
    return row


def run_msp430(build, output):
    configure(build, "msp430")
    output.mkdir(parents=True, exist_ok=True)
    for case in CASES:
        build_case(build, case)
        image = output / f"m5-{case}.elf"
        shutil.copyfile(build / image.name, image)
        shutil.copyfile(build / f"m5-{case}.map", output / f"m5-{case}.map")
        verify_api(m1.symbols("msp430-elf-nm", image), case)
        m1.execute(["msp430-elf-run", image])
        print(f"MSP430 {case}: passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("arch", nargs="?", choices=("avr", "arm", "msp430", "all"),
                        help="execute targets in addition to the host workload")
    parser.add_argument("--output", type=Path, help="retain linked images, maps and measured ledgers")
    args = parser.parse_args()
    targets = {"avr": ("atmega328p", "attiny85"), "arm": ("cortex-m0",)}
    selection = tuple(m4.TARGETS) if args.arch == "all" else targets.get(args.arch, ())
    with tempfile.TemporaryDirectory(prefix="xlink-m5-") as temp:
        scratch = Path(temp)
        output = (args.output or scratch / "images").resolve()
        host = scratch / "host"
        configure(host)
        for case in CASES:
            build_case(host, case)
            m1.execute([host / f"m5-{case}"])
        observations = {mcu: measure(scratch / mcu, output / mcu, mcu) for mcu in selection}
        if args.arch in ("msp430", "all"):
            run_msp430(scratch / "msp430", output / "msp430")
        for mcu in m4.TARGETS:
            reference = json.loads((HERE / f"{mcu}.json").read_text())
            validate(reference, mcu)
            observed = observations.get(mcu)
            if observed and observed["toolchain"] == reference["toolchain"]:
                m1.require(observed == reference, f"{mcu}: results changed with the same toolchain")
    print("M5 routing and gateway workloads and archived target ledgers passed.")


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"{error.cmd[0]} returned {error.returncode}: {error.stderr or error.stdout}")
