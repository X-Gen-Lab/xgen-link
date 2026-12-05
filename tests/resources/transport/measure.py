#!/usr/bin/env python3
"""Run the production transport fixtures on the host and measure their target images."""

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from vectors import records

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


def load_inputs(arch):
    inputs = [HERE / name for name in ("CMakeLists.txt", "interleaved.c", "compact.c", "vectors.py", "measure.py")]
    if arch == "avr":
        inputs.append(HERE / "publisher.c")
    inputs += [ROOT / path for path in ("CMakeLists.txt", "cmake/XLinkComponents.cmake", "cmake/XLinkTargets.cmake", "tests/vectors/encoding.json",
                                        "tests/research/m1/codec/workloads.json", "tests/research/m1/transport/vectors.json")]
    inputs += [Path(m1.__file__), Path(m2.__file__)]
    # The target images link the portable kernel, codecs and CAN transport.
    # Linux descriptor handling has its own target and cannot affect these images.
    for part in ("base", "runtime", "codec", "transport", "bindings/can"):
        inputs.extend((ROOT / "include/xlink" / part).rglob("*.h"))
    for part in ("runtime", "codec", "transport", "bindings/can"):
        inputs.extend((ROOT / "src" / part).rglob("*.[ch]"))
    if arch == "avr":
        inputs += [m1.FIRMWARE / "avr_stack.c", ROOT / "cmake/toolchains/avr.cmake",
                   ROOT / "cmake/toolchains/attiny85.cmake"]
    else:
        inputs += [m1.FIRMWARE / "cortex_m0.c", m1.FIRMWARE / "cortex-m0.ld",
                   ROOT / "cmake/toolchains/cortex-m0.cmake", ROOT / "tools/support/firmware/observe.py"]
    return m2.source_digest(inputs)


def optimization(mcu):
    flags = "-Os -DNDEBUG -fno-lto"
    return flags + " -mcall-prologues" if mcu == "attiny85" else flags


def build(build_dir, images, mcu=None):
    command = ["cmake", "-S", HERE, "-B", build_dir, "-G", "Ninja", "-DXLINK_BUILD_MESSAGING=OFF",
               "-DXLINK_BUILD_NETWORK=OFF", "-DXLINK_BUILD_GATEWAY=OFF",
               "-DXLINK_BUILD_TIME=OFF", "-DXLINK_BUILD_SECURITY=OFF",
               "-DCMAKE_BUILD_TYPE=MinSizeRel", "-DCMAKE_C_FLAGS_MINSIZEREL=" + optimization(mcu)]
    if mcu:
        command.append(f"-DCMAKE_TOOLCHAIN_FILE={ROOT}/cmake/toolchains/{TARGETS[mcu][0]}.cmake")
    m1.execute(command)
    if images:
        m1.execute(["cmake", "--build", build_dir, "--target", *["m3_" + name for name in images]])


def tool_versions(mcu):
    _, prefix, _, _, _ = TARGETS[mcu]
    if mcu != "atmega328p":
        return m2.tool_versions("arm" if mcu == "cortex-m0" else "avr", prefix)
    libraries = {}
    for name in ("libgcc.a", "libc.a", "crtatmega328p.o"):
        path = Path(m1.execute([prefix + "gcc", "-mmcu=atmega328p", "-print-file-name=" + name]))
        libraries[name] = hashlib.sha256(path.read_bytes()).hexdigest()
    return {"compiler": m1.execute([prefix + "gcc", "--version"]).splitlines()[0],
            "linker": m1.execute([prefix + "ld", "--version"]).splitlines()[0],
            "library_sha256": libraries, "simulator": "simavr " + m1.execute(["pkg-config", "--modversion", "simavr"])}


def avr_observation(build_dir, image, mcu):
    observer = build_dir / "observe"
    if not observer.exists():
        m1.execute(["cc", "-std=c11", "-O2", m1.FIRMWARE / "avr_stack.c", "-lsimavr", "-o", observer])
    # When .bss is empty GNU ld emits a local end symbol. simavr only imports
    # global symbols. Change its visibility on a trace copy, preserving all loaded bytes.
    trace_image = build_dir / "observe.elf"
    m1.execute(["avr-objcopy", "--globalize-symbol=__bss_end", image, trace_image])
    text = m1.execute([observer, trace_image, mcu])
    match = re.search(r"stack top=(0x\w+) lowest=(0x\w+) static end=0x\w+ observed=(\d+) bytes"
                      r"\s+main-to-exit cycles=(\d+)", text)
    m1.require(match is not None, f"{mcu}: no complete AVR stack trace")
    return dict(zip(("stack_top", "lowest_sp", "stack_bytes", "cycles_main_to_exit"),
                    (int(field, 0) for field in match.groups())))


def measure_image(build_dir, output, mcu, name, workload):
    _, prefix, origin, ram, flash = TARGETS[mcu]
    image = output / f"m3-{name}.elf"
    shutil.copyfile(build_dir / image.name, image)
    shutil.copyfile(build_dir / f"m3-{name}.map", output / f"m3-{name}.map")
    names = m1.symbols(prefix + "nm", image)
    forbidden = m2.HEAP.intersection(names) | {sym for sym in names if sym.startswith("xlink_wire_")}
    m1.require(not forbidden, f"{name}: unexpected linked features {sorted(forbidden)}")
    symbols = sorted(sym for sym in names if sym.startswith(("xlink_transport_", "xlink_kernel_",
                                                             "xlink_canonical_", "xlink_compact_")))
    row = {"mcu": mcu, "toolchain": tool_versions(mcu), "optimization": optimization(mcu),
           "linked_api": symbols, "workload": workload,
           **m2.image_sections(prefix, image, flash, origin, names)}
    # AVR GCC also emits initializers without individual symbols in SRAM.
    row["sram_symbols"]["anonymous_data_padding_and_gaps"] = row["sram_symbols"].pop("alignment_and_gaps")
    if mcu == "cortex-m0":
        row.update(m1.trace_arm(image, build_dir / "cpu.trace", names, False))
    else:
        row.update(avr_observation(build_dir, image, mcu))
    row["remaining_sram"] = ram - row["static_span"] - row["stack_bytes"]
    # M0 specified a 128-byte example application reserve; a product supplies its actual budget.
    row["after_128_byte_application"] = row["remaining_sram"] - 128
    if mcu == "attiny85":
        row["fits_m0_leaf_budget"] = (row["static_span"] <= 112 and row["stack_bytes"] <= 128 and
                                      row["remaining_sram"] >= 128 + 144)
    if mcu == "cortex-m0":
        row["after_6144_byte_application_and_3072_byte_margin"] = row["remaining_sram"] - 6144 - 3072
    return row


def validate_record(row, name, mcu, host):
    _, _, origin, ram, flash = TARGETS[mcu]
    m1.require(row["mcu"] == mcu and row["workload"] == host, f"{name}: fixture differs from target record")
    m1.require(0 < row["text"] + row["data"] <= row["flash_span"] <= flash, f"{mcu}: Flash capacity")
    used = row["static_span"]
    m1.require(row["data"] + row["bss"] <= used == sum(row["sram_symbols"].values()) and
               min(row["sram_symbols"].values()) >= 0, f"{mcu}: incomplete static SRAM accounting")
    top = origin + ram if mcu == "cortex-m0" else origin - 0x800000 + ram - 1
    count = row["instructions_reset_to_exit_trap"] if mcu == "cortex-m0" else row["cycles_main_to_exit"]
    m1.require(row["stack_top"] == top and 0 < row["stack_bytes"] == top - row["lowest_sp"]
               and count > 0, f"{mcu}: incomplete stack observation")
    remaining = ram - used - row["stack_bytes"]
    m1.require(0 <= remaining == row["remaining_sram"] and remaining - 128 == row["after_128_byte_application"],
               f"{mcu}: SRAM capacity")
    if mcu == "cortex-m0":
        m1.require(row["after_6144_byte_application_and_3072_byte_margin"] == remaining - 6144 - 3072,
                   "incorrect 16-KiB reference reservation")
    if name in ("classic", "fd"):
        required = {"xlink_transport_tx_submit", "xlink_transport_tx_step", "xlink_transport_rx_feed"}
        m1.require(not any(sym.startswith(("xlink_kernel_", "xlink_canonical_", "xlink_compact_",
                                           "xlink_transport_compact_", "xlink_transport_endpoint_"))
                           for sym in row["linked_api"]), f"{name}: raw transport pulled endpoint or codec code")
        mtu = 8 if name == "classic" else 64
        for symbol, size in (("s_tx_payload", host["tx_peak_bytes"]), ("s_rx_payload", host["rx_peak_reserved_bytes"]),
                             ("s_frame_data", mtu), ("s_mailbox_data", mtu)):
            m1.require(row["sram_symbols"].get(symbol) == size, f"{mcu}: {symbol} reservation")
    elif name == "publisher":
        required = {"xlink_transport_compact_publish", "xlink_transport_barrier_ready"}
        m1.require(not any(sym.startswith(("xlink_transport_rx_", "xlink_transport_tx_", "xlink_kernel_", "xlink_canonical_"))
                           for sym in row["linked_api"]), "telemetry publisher pulled a general runtime")
    else:
        required = {"xlink_transport_compact_accept", "xlink_kernel_ingress", "xlink_kernel_step"}
        required.add("xlink_transport_rx_feed" if name == "compact" else "xlink_transport_frame_valid")
    m1.require(required <= set(row["linked_api"]), f"{mcu}: target entry points absent")
    if mcu == "attiny85":
        m1.require(row["fits_m0_leaf_budget"] == (used <= 112 and row["stack_bytes"] <= 128 and remaining >= 272),
                   "incorrect 512-byte resource classification")
        if name == "publisher":
            m1.require(row["fits_m0_leaf_budget"], "ATtiny85 telemetry publisher exceeds M0 partition")


def cases(arch):
    mcu = "atmega328p" if arch == "avr" else "cortex-m0"
    return mcu, ("classic", "fd", "compact")


def try_tiny(scratch, output, host):
    """Measure actual linked images; record a toolchain's explicit Flash overflow if it cannot link."""
    mcu = "attiny85"
    output.mkdir(parents=True, exist_ok=True)
    build_dir = scratch / mcu
    build(build_dir, (), mcu)
    result = {}
    for name in ("publisher", "direct", "compact"):
        try:
            m1.execute(["cmake", "--build", build_dir, "--target", "m3_" + name])
        except subprocess.CalledProcessError as error:
            diagnostic = (error.stdout or "") + (error.stderr or "")
            match = re.search(r"region [`']text' overflowed by (\d+) bytes", diagnostic)
            if not match or name == "publisher":
                raise
            (output / f"m3-{name}.log").write_text(diagnostic)
            shutil.copyfile(build_dir / f"m3-{name}.map", output / f"m3-{name}.map")
            result[name] = {"linked": False, "mcu": mcu, "toolchain": tool_versions(mcu),
                            "optimization": optimization(mcu), "flash_capacity": TARGETS[mcu][4],
                            "overflow_bytes": int(match.group(1))}
            print(f"{mcu} {name}: linker reports Flash overflow by {match.group(1)} bytes")
        else:
            row = measure_image(build_dir, output, mcu, name, host[name])
            validate_record(row, name, mcu, host[name])
            result[name] = {"linked": True, **row}
            show(row, name)
    return result


def show(row, name):
    print(f"{row['mcu']} {name}: Flash {row['flash_span']}, static SRAM {row['static_span']}, "
          f"observed stack {row['stack_bytes']}, remaining SRAM {row['remaining_sram']} bytes")


def check_workload(name, row):
    octets, geo, schedule = records()
    if name == "publisher":
        m1.require(row == {"published": 1, "busy_offers": 1, "record_bytes": len(octets["compact"]),
                           "payload_bytes": 4, "mailbox_peak_frames": 1}, "telemetry publishing workload")
    elif name in ("compact", "direct"):
        m1.require(row == {"adoptions": 1, "payload_bytes": len(octets["compact"]) - 4,
                           "record_bytes": len(octets["compact"])}, "Compact sample")
    else:
        for key, pdu in (("sample", "sample"), ("reply", "rpc-response")):
            for field in ("frames", "data_bytes"):
                m1.require(row[f"{key}_{field}"] == geo[pdu][f"{name}_{field}"], f"{name}: M1 {key} {field}")
        for key in ("tx_peak_count", "tx_peak_bytes", "rx_peak_count", "rx_peak_reserved_bytes"):
            m1.require(row[key] == schedule["multiple"][key], f"{name}: M1 {key}")
        if name == "classic":
            m1.require(row["control_latency_us"] == schedule["multiple"]["control_latency_us"] and
                       row["rx_peak_received_bytes"] == schedule["multiple"]["rx_peak_received_bytes"],
                       "Classic CAN latency or RX occupancy")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("arch", choices=("avr", "arm", "all"), nargs="?")
    parser.add_argument("--output", type=Path, help="directory for each target's ELF, map and JSON")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xlink-m3-") as tmp:
        scratch = Path(tmp)
        host = {}
        build(scratch / "host", ("classic", "fd", "compact", "direct", "publisher"))
        for name in ("classic", "fd", "compact", "direct", "publisher"):
            host[name] = json.loads(m1.execute([scratch / "host" / f"m3-{name}"]))
            check_workload(name, host[name])
        observations = {}
        for arch in (("avr", "arm") if args.arch == "all" else ([args.arch] if args.arch else [])):
            out = (args.output or scratch / "images").resolve() / arch
            out.mkdir(parents=True, exist_ok=True)
            current = {"arch": arch, "source_sha256": load_inputs(arch)}
            mcu, images = cases(arch)
            build_dir = scratch / mcu
            build(build_dir, images, mcu)
            for name in images:
                row = measure_image(build_dir, out, mcu, name, host[name])
                validate_record(row, name, mcu, host[name])
                current[name] = row
                show(row, name)
            if arch == "avr":
                current["attiny85"] = try_tiny(scratch, out / "attiny85", host)
            m1.require(current["source_sha256"] == load_inputs(arch), f"{arch}: firmware inputs changed during the build")
            (out / f"{arch}.json").write_text(json.dumps(current, indent=2) + "\n")
            observations[arch] = current
        for arch in ("avr", "arm"):
            ref = json.loads((HERE / (arch + ".json")).read_text())
            m1.require(ref["arch"] == arch and ref["source_sha256"] == load_inputs(arch), f"{arch}: stale reference inputs")
            mcu, images = cases(arch)
            for name in images:
                validate_record(ref[name], name, mcu, host[name])
            if arch == "avr":
                for name in ("compact", "direct", "publisher"):
                    tiny = ref["attiny85"][name]
                    if tiny["linked"]:
                        validate_record(tiny, name, "attiny85", host[name])
                    else:
                        m1.require(name != "publisher" and tiny["flash_capacity"] == 8192 and tiny["overflow_bytes"] > 0,
                                   f"ATtiny85 {name}: missing Flash overflow evidence")
            if arch in observations:
                current = observations[arch]
                if all(current[name]["toolchain"] == ref[name]["toolchain"] for name in images) and (
                        arch != "avr" or current["attiny85"]["direct"]["toolchain"] == ref["attiny85"]["direct"]["toolchain"]):
                    m1.require(current == ref, f"{arch}: results differ with the same toolchain")
    print("M3 native workloads and both target archives passed.")


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"{error.cmd[0]} returned {error.returncode}: {error.stderr or error.stdout}")
