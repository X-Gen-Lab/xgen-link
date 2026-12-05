#!/usr/bin/env python3
"""Execute the M1 storage contracts and reproduce linked target evidence."""
import argparse
import hashlib
import json
import re
import subprocess
import tempfile
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
FIRMWARE = ROOT / "tools/support/firmware"
CODEC = HERE.parent / "codec"
sys.path.insert(0, str(FIRMWARE))
from firmware_ledger import TARGETS, execute, require, sram_symbols, symbols, target_flags, trace_arm, trace_avr
CASES = {f"{layout}-{n}": [f"-DM1_NODES={n}", f"-DM1_POOL={int(layout == 'pool')}"]
         for layout in ("direct", "pool") for n in (1, 2)}
CODECS = {name: [f"-DM1_MCU_COMPACT={compact}"] for compact, name in
          enumerate(("canonical", "compact"))}
CFLAGS = ["-std=c11", "-Os", "-Wall", "-Wextra", "-Werror",
          "-ffunction-sections", "-fdata-sections", "-fno-lto"]
FACTS = ("pointer", "size_t", "sample", "sample_alignment", "cursor",
         "cursor_alignment", "slots", "store", "store_alignment",
         "samples_offset", "metadata_offset")


def source_digest(target):
    sources = [FIRMWARE / "firmware_ledger.py"] + [HERE / name for name in ("layout.c", "layout.h", "trial.c", "check.py")]
    sources += [CODEC / name for name in ("codec.c", "codec.h", "mcu.c")]
    if target == "avr":
        sources.append(FIRMWARE / "avr_stack.c")
    else:
        sources += [FIRMWARE / "cortex_m0.c", FIRMWARE / "cortex-m0.ld",
                    ROOT / "tools/support/firmware/observe.py"]
    digest = hashlib.sha256()
    for source in sources:
        digest.update(source.relative_to(ROOT).as_posix().encode() + b"\0")
        digest.update(source.read_bytes() + b"\0")
    return digest.hexdigest()


def compile_case(target, name, defines, folder, observer):
    prefix, ram, flash = TARGETS[target]
    codec = name in CODECS
    sources = [CODEC / "codec.c", CODEC / "mcu.c"] if codec else [HERE / "layout.c", HERE / "trial.c"]
    flags = target_flags(target)
    link_flags = []
    if target == "arm":
        sources.append(FIRMWARE / "cortex_m0.c")
        link_flags = ["-nostartfiles", "-T", FIRMWARE / "cortex-m0.ld"]
    objects = []
    for source in sources:
        obj = folder / f"{name}-{source.stem}.o"
        execute([prefix + "gcc", *CFLAGS, *flags, *defines, "-c", source, "-o", obj])
        objects.append(obj)
    image = folder / f"{name}.elf"
    execute([prefix + "gcc", *flags, "-Os", "-fno-lto", *objects, *link_flags,
             f"-Wl,--gc-sections,-Map={folder / (name + '.map')}", "-o", image])
    names = symbols(prefix + "nm", image)
    require("s_layout" not in names, "ABI measurement record linked into application")
    sections = execute([prefix + "size", image]).splitlines()[-1].split()
    text, data, bss = (int(n) for n in sections[:3])
    # Account for alignment gaps between loadable flash sections and between
    # writable SRAM sections. Section payload and reserved address span can differ.
    headers = execute([prefix + "objdump", "-h", image]).splitlines()
    ends = []
    for i, line in enumerate(headers[:-1]):
        fields = line.split()
        if len(fields) >= 7 and fields[0].isdigit() and "LOAD" in headers[i + 1]:
            size, lma = int(fields[2], 16), int(fields[4], 16)
            if size and lma < flash:
                ends.append(lma + size)
    sram_origin = 0x800060 if target == "avr" else 0x20000000
    static = names["__bss_end"] - sram_origin
    result = {"text": text, "data": data, "bss": bss, "flash_span": max(ends), "static_span": static}
    result["sram_symbols"] = sram_symbols(prefix, image, sram_origin, static)
    if not codec:
        raw = folder / f"{name}-layout.bin"
        execute([prefix + "objcopy", "-j", ".m1_layout", "-O", "binary", objects[0], raw])
        values = raw.read_bytes()
        require(len(values) == len(FACTS), f"incomplete ABI layout: {values!r}")
        result["abi"] = dict(zip(FACTS, values))
    if target == "avr":
        result.update(trace_avr(observer, image, codec))
    else:
        result.update(trace_arm(image, folder / f"{name}.trace", names, codec))
    result["free_after_observed_stack"] = ram - static - result["stack_bytes"]
    return result


def measure(target, folder):
    folder.mkdir(parents=True, exist_ok=True)
    prefix, ram, flash = TARGETS[target]
    if target == "avr":
        observer = folder / "avr-observer"
        execute(["cc", "-std=c11", "-O2", FIRMWARE / "avr_stack.c", "-lsimavr", "-o", observer])
        simulator = "simavr " + execute(["pkg-config", "--modversion", "simavr"])
    else:
        observer = None
        simulator = execute(["qemu-system-arm", "--version"]).splitlines()[0]
    result = {"target": target, "sram_capacity": ram, "flash_capacity": flash,
              "compiler": execute([prefix + "gcc", "--version"]).splitlines()[0],
              "linker": execute([prefix + "ld", "--version"]).splitlines()[0],
              "simulator": simulator, "source_sha256": source_digest(target), "cases": {}}
    # Compiler versions can match across distributions which ship different
    # startup objects or run-time libraries. Only identical inputs compare byte counts.
    libraries = ["libgcc.a", "libc.a"] + (["crtattiny85.o"] if target == "avr" else [])
    result["library_sha256"] = {}
    for name in libraries:
        library = Path(execute([prefix + "gcc", *target_flags(target), f"-print-file-name={name}"]))
        require(library.is_file(), f"unable to locate selected target library {name}")
        result["library_sha256"][name] = hashlib.sha256(library.read_bytes()).hexdigest()
    for name, defines in (CASES | CODECS).items():
        result["cases"][name] = compile_case(target, name, defines, folder, observer)
    return result


def validate(evidence, target):
    _, ram, flash = TARGETS[target]
    require(evidence["target"] == target and (evidence["sram_capacity"], evidence["flash_capacity"])
            == (ram, flash), f"{target}: wrong board or capacities")
    require(evidence["source_sha256"] == source_digest(target), f"{target}: inputs changed; rerun target")
    require(all(evidence[key] for key in ("compiler", "simulator", "linker")), "missing tool version")
    cases = evidence["cases"]
    require(set(cases) == CASES.keys() | CODECS.keys(), f"{target}: incomplete experiment")
    for name, row in cases.items():
        symbols_used = row["sram_symbols"]
        require(all(value >= 0 for value in symbols_used.values()) and
                sum(symbols_used.values()) == row["static_span"],
                f"{target}/{name}: linked SRAM symbols and padding do not balance")
        require(0 < row["text"] + row["data"] <= row["flash_span"] <= flash,
                f"{target}/{name}: flash accounting")
        require(row["static_span"] >= row["data"] + row["bss"] and row["stack_bytes"] > 0 and
                row["stack_top"] - row["lowest_sp"] == row["stack_bytes"] and
                ram - row["static_span"] - row["stack_bytes"] == row["free_after_observed_stack"] >= 0,
                f"{target}/{name}: SRAM accounting")
        total = row["cycles_main_to_exit" if target == "avr" else "instructions_reset_to_exit_trap"]
        if name in CODECS:
            measured = row["first_valid_decode_cycles" if target == "avr" else "first_valid_decode_instructions"]
            require(0 < measured < total, f"{target}/{name}: measurement interval")
            require(all(symbols_used.get(symbol, 0) > 0 for symbol in
                        ("message", "last_result", "pdu" if name == "canonical" else "frame")),
                    f"{target}/{name}: missing linked representation or observation")
            continue
        layout, nodes = name.split("-")
        nodes = int(nodes)
        facts = row["abi"]
        slots = nodes + 1 if layout == "pool" else 2 * nodes
        sample_align, cursor_align = (1, 1) if target == "avr" else (4, 4)
        word = 2 if target == "avr" else 4
        require((facts["pointer"], facts["size_t"], facts["sample"], facts["sample_alignment"],
                 facts["cursor_alignment"], facts["store_alignment"], facts["slots"])
                == (word, word, 8, sample_align, cursor_align, sample_align, slots),
                f"{target}/{name}: incompatible ABI")
        align = lambda value, unit: value + (-value % unit)
        cursor = align(5, cursor_align)  # u32 sequence and one valid byte
        samples_at = align(nodes * cursor, sample_align)
        meta_at = samples_at + 8 * slots
        meta_bytes = (slots + nodes + 1) if layout == "pool" else nodes
        require((facts["cursor"], facts["samples_offset"], facts["metadata_offset"], facts["store"])
                == (cursor, samples_at, meta_at, align(meta_at + meta_bytes, sample_align)),
                f"{target}/{name}: target offsets disagree with independent ledger")
        require(symbols_used.get("s_store") == facts["store"] and total > 0, f"{target}/{name}: missing storage")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--targets", choices=("all", *TARGETS),
                        help="rebuild and execute target ELFs and compare ABI, stack and raw references")
    parser.add_argument("--output", type=Path,
                        help="retain ELF, map, object code and target JSON under this directory")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xlink-m1-memory-") as temporary:
        build = Path(temporary)
        for name, defines in CASES.items():
            image = build / name
            execute(["cc", *CFLAGS, *defines, HERE / "layout.c", HERE / "trial.c", "-o", image])
            execute([image])
        print("Four native storage admission and return workloads passed.")
        selected = TARGETS if args.targets == "all" else ([args.targets] if args.targets else [])
        observed = {}
        for target in selected:
            folder = (args.output.resolve() if args.output else build) / target
            measured = measure(target, folder)
            validate(measured, target)
            (folder / f"{target}.json").write_text(json.dumps(measured, indent=2) + "\n")
            observed[target] = measured
            print(f"{target}: six ELF workloads executed successfully.")
        for target in TARGETS:
            reference = json.loads((HERE / f"{target}.json").read_text())
            validate(reference, target)
            if target in observed:
                measured = observed[target]
                same_toolchain = all(measured[key] == reference[key] for key in
                                     ("compiler", "linker", "simulator", "library_sha256"))
                if same_toolchain:
                    require(measured == reference, f"{target}: fixed-toolchain results changed; inspect output")
                else:
                    print(f"{target}: verified on alternate toolchain {measured['compiler']}")
        print("Twelve archived target runs passed ABI, section, stack and execution checks.")


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"{error.cmd[0]} returned {error.returncode}: {error.stderr or error.stdout}")
