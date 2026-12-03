#!/usr/bin/env python3
"""Measure the M2 local kernel on ATtiny85 and Cortex-M0 and enforce the 512-byte leaf budget."""

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
# Reuse the exact architectural SP observers that measured the M1 reference.
spec = importlib.util.spec_from_file_location("xlink_m1_memory", ROOT / "research/m1/memory/check.py")
m1 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m1)

TOOLCHAINS = {"avr": "attiny85", "arm": "cortex-m0"}
LEAF_BUDGET = {"communication": 112, "stack": 128, "application": 128, "margin": 144}
HEAP = {"malloc", "calloc", "realloc", "free", "_malloc_r", "_calloc_r", "_realloc_r", "_free_r", "_sbrk", "sbrk"}
REQUIRED = {"xlink_kernel_" + name for name in ("init", "bind", "submit", "step", "quiesce", "unbind", "deinit")}


def source_digest(inputs):
    digest = hashlib.sha256()
    for path in sorted(inputs):
        digest.update(path.relative_to(ROOT).as_posix().encode() + b"\0" + path.read_bytes() + b"\0")
    return digest.hexdigest()


def tracked_inputs(target):
    inputs = [HERE / name for name in ("leaf.c", "CMakeLists.txt", "measure.py")]
    inputs += [ROOT / name for name in ("CMakeLists.txt", "src/runtime/kernel.c", "src/runtime/partition.c",
                                        "include/xlink/runtime/kernel.h", "include/xlink/base/status.h")]
    inputs += [Path(m1.__file__), ROOT / f"cmake/toolchains/{TOOLCHAINS[target]}.cmake"]
    if target == "avr":
        inputs.append(m1.FIRMWARE / "avr_stack.c")
    else:
        inputs.extend([ROOT / "examples/multi_node/main.c", m1.FIRMWARE / "cortex_m0.c",
                       m1.FIRMWARE / "cortex-m0.ld", ROOT / "scripts/ci/firmware.py"])
    return source_digest(inputs)


def build_leaf(build, target=None):
    command = ["cmake", "-S", HERE, "-B", build, "-G", "Ninja", "-DXLINK_BUILD_TRANSPORT=OFF",
               "-DCMAKE_BUILD_TYPE=MinSizeRel", "-DCMAKE_C_FLAGS_MINSIZEREL=-Os -DNDEBUG -fno-lto"]
    if target:
        command.append(f"-DCMAKE_TOOLCHAIN_FILE={ROOT}/cmake/toolchains/{TOOLCHAINS[target]}.cmake")
    m1.execute(command)
    targets = ["m2_leaf", "m2_nodes"] if target == "arm" else ["m2_leaf"]
    m1.execute(["cmake", "--build", build, "--target", *targets])


def image_sections(prefix, image, flash, origin, names):
    fields = m1.execute([prefix + "size", image]).splitlines()[-1].split()
    text, data, bss = map(int, fields[:3])
    headers = m1.execute([prefix + "objdump", "-h", image]).splitlines()
    ends = []
    for i, line in enumerate(headers[:-1]):
        fields = line.split()
        if len(fields) >= 7 and fields[0].isdigit() and "LOAD" in headers[i + 1]:
            size, address = int(fields[2], 16), int(fields[4], 16)
            if size and address < flash:
                ends.append(address + size)
    static = names["__bss_end"] - origin
    return {"text": text, "data": data, "bss": bss, "flash_span": max(ends), "static_span": static,
            "sram_symbols": m1.sram_symbols(prefix, image, origin, static)}


def tool_versions(target, prefix):
    libraries = ["libgcc.a", "libc.a"] + (["crtattiny85.o"] if target == "avr" else [])
    hashes = {}
    for name in libraries:
        library = Path(m1.execute([prefix + "gcc", *m1.target_flags(target), "-print-file-name=" + name]))
        hashes[name] = hashlib.sha256(library.read_bytes()).hexdigest()
    return {"compiler": m1.execute([prefix + "gcc", "--version"]).splitlines()[0],
            "linker": m1.execute([prefix + "ld", "--version"]).splitlines()[0],
            "library_sha256": hashes, "simulator": (
                "simavr " + m1.execute(["pkg-config", "--modversion", "simavr"]) if target == "avr" else
                m1.execute(["qemu-system-arm", "--version"]).splitlines()[0])}


def observe_image(target, build, output, name):
    prefix, ram, flash = m1.TARGETS[target]
    image = output / f"{name}.elf"
    shutil.copyfile(build / image.name, image)
    shutil.copyfile(build / f"{name}.map", output / f"{name}.map")
    names = m1.symbols(prefix + "nm", image)
    forbidden = HEAP.intersection(names) | {symbol for symbol in names if symbol.startswith("xlink_wire_")}
    m1.require(not forbidden, f"unselected code in {name}: {sorted(forbidden)}")
    kernel = sorted(name for name in names if name.startswith("xlink_kernel_"))
    result = {"kernel_symbols": kernel}
    origin = 0x800060 if target == "avr" else 0x20000000
    result.update(image_sections(prefix, image, flash, origin, names))
    if target == "avr":
        observer = build / "observer"
        m1.execute(["cc", "-std=c11", "-O2", m1.FIRMWARE / "avr_stack.c", "-lsimavr", "-o", observer])
        result.update(m1.trace_avr(observer, image, False))
    else:
        result.update(m1.trace_arm(image, build / "cpu.trace", names, False))
    result["remaining_after_static_and_observed_stack"] = ram - result["static_span"] - result["stack_bytes"]
    return result


def measure(target, build, output):
    source_sha256 = tracked_inputs(target)
    build_leaf(build, target)
    output.mkdir(parents=True, exist_ok=True)
    prefix = m1.TARGETS[target][0]
    result = {"target": target, **tool_versions(target, prefix), "source_sha256": source_sha256}
    result.update(observe_image(target, build, output, "m2-leaf"))
    if target == "avr":
        result["sram_budget"] = LEAF_BUDGET
    else:
        result["two_node"] = observe_image(target, build, output, "m2-nodes")
    m1.require(source_sha256 == tracked_inputs(target), f"{target}: firmware inputs changed during the build")
    return result


def validate_image(value, target):
    _, ram, flash = m1.TARGETS[target]
    m1.require(REQUIRED <= set(value["kernel_symbols"]), f"{target}: incomplete linked production kernel")
    m1.require(0 < value["text"] + value["data"] <= value["flash_span"] <= flash, f"{target}: image exceeds flash")
    static, stack = value["static_span"], value["stack_bytes"]
    symbols = value["sram_symbols"]
    m1.require(static > 0 and all(size >= 0 for size in symbols.values()) and
               value["data"] + value["bss"] <= static == sum(symbols.values()), f"{target}: static SRAM ledger")
    stack_top = 0x25f if target == "avr" else 0x20004000
    steps = value["cycles_main_to_exit"] if target == "avr" else value["instructions_reset_to_exit_trap"]
    m1.require(steps > 0 and value["stack_top"] == stack_top and 0 < stack == stack_top - value["lowest_sp"],
               f"{target}: observed stack range")
    remaining = ram - static - stack
    m1.require(0 <= remaining == value["remaining_after_static_and_observed_stack"], f"{target}: SRAM capacity")
    if target == "avr":
        m1.require(value["sram_budget"] == LEAF_BUDGET and sum(LEAF_BUDGET.values()) == ram, "ATtiny85 budget")
        m1.require(static <= LEAF_BUDGET["communication"] and stack <= LEAF_BUDGET["stack"] and
                   remaining >= LEAF_BUDGET["application"] + LEAF_BUDGET["margin"],
                   f"ATtiny85 leaf uses {static} B of 112 B static and {stack} B of 128 B stack")


def validate(value, target):
    m1.require(value["target"] == target and value["source_sha256"] == tracked_inputs(target),
               f"{target}: archived evidence is for different firmware inputs")
    validate_image(value, target)
    if target == "arm":
        validate_image(value["two_node"], target)


def print_usage(label, row):
    print(f"{label}: Flash {row['flash_span']} B, static {row['static_span']} B, "
          f"observed stack {row['stack_bytes']} B, remaining {row['remaining_after_static_and_observed_stack']} B")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=("avr", "arm", "all"), nargs="?", help="cross-link and observe the target(s)")
    parser.add_argument("--output", type=Path, help="retain each target's ELF, link map and JSON in a subdirectory")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xlink-m2-leaf-") as tmp:
        scratch = Path(tmp)
        host = scratch / "native"
        build_leaf(host)
        m1.execute([host / "m2-leaf"])
        observed = {}
        for target in (TOOLCHAINS if args.target == "all" else ([args.target] if args.target else [])):
            out = (args.output or scratch / "results").resolve() / target
            row = measure(target, scratch / target, out)
            (out / f"{target}.json").write_text(json.dumps(row, indent=2) + "\n")
            validate(row, target)
            observed[target] = row
            print_usage(target + " leaf", row)
            if target == "arm":
                print_usage("arm two nodes", row["two_node"])
        for target in TOOLCHAINS:
            archived = json.loads((HERE / f"{target}.json").read_text())
            validate(archived, target)
            if target in observed:
                measured = observed[target]
                same_tools = all(measured[key] == archived[key] for key in
                                 ("compiler", "linker", "library_sha256", "simulator"))
                if same_tools:
                    m1.require(measured == archived, f"{target}: matched-toolchain results differ from archive")
        print("M2 leaf host run and both archived target ledgers passed.")


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"{error.cmd[0]} returned {error.returncode}: {error.stderr or error.stdout}")
