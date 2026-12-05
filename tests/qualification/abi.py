"""Execute Canonical and Compact known answers under RV32 and big-endian PPC64."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tests/vectors"))
from check_encoding import crc32c

TARGETS = {
    "riscv32": ("riscv32-linux-gnu", ("-march=rv32imac", "-mabi=ilp32"), 1, 1, 243),
    "ppc64": ("powerpc64-linux-gnu", ("-mabi=elfv2",), 2, 2, 21),
}


def result(command):
    return subprocess.check_output(command, text=True, timeout=45).strip()


def verify(target, build, compiler, linker):
    triple, options, elf_class, encoding, machine = TARGETS[target]
    document = json.loads((ROOT / "tests/vectors/encoding.json").read_text())
    pdus = {case["case"]: case["pdu"] for case in document["canonical"] if "pdu" in case}

    def envelope(name):
        wire = b"\x01" + bytes.fromhex(pdus[name])
        return wire + crc32c(wire).to_bytes(4, "little")

    sample = envelope("sample")
    reply = envelope("rpc-response")
    compact = bytes.fromhex(document["compact"][0]["data"])
    with (build / "wire_cases.h").open("w") as out:
        out.write(f"#include <stdint.h>\n#define TARGET_FIRST_BYTE {3 - encoding}\n")
        for name, data in (("sample", sample), ("compact", compact), ("reply", reply)):
            out.write(f"static const uint8_t {name}_wire[] = {{{', '.join(map(str, data))}}};\n")
    image = build / f"{target}.elf"
    subprocess.run([
        compiler, f"--target={triple}", *options, f"--ld-path={linker}", "-std=c11",
        "-Os", "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-fno-pie",
        "-nostdlib", "-static", "-I", HERE, "-I", build, "-I", ROOT / "include",
        HERE / "start.S", HERE / "codec.c",
        ROOT / "src/codec/canonical/record.c", ROOT / "src/codec/compact/sample.c",
        "-Wl,-e,_start", f"-Wl,-Map,{build / (target + '.map')}", "-o", image,
    ], check=True, timeout=45)
    raw = image.read_bytes()
    endian = "little" if encoding == 1 else "big"
    if raw[:6] != b"\x7fELF" + bytes([elf_class, encoding]) or int.from_bytes(raw[18:20], endian) != machine:
        raise ValueError(f"unexpected {target} ELF ABI header")
    emulator = f"qemu-{target}"
    subprocess.run([emulator, image], check=True, timeout=15)
    report = {"target": target, "endian": endian, "elf_sha256": sha256(raw).hexdigest(),
              "compiler": result([compiler, "--version"]).splitlines()[0],
              "emulator": result([emulator, "--version"]).splitlines()[0],
              "verified": ["canonical-sample", "compact-sample", "rpc-reply", "bad-crc"]}
    (build / f"{target}.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"{target}: production codec known answers passed ({endian}-endian ELF)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=("all", *TARGETS))
    parser.add_argument("--compiler", default="clang")
    parser.add_argument("--linker", default="ld.lld")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xlink-abi-") as temp:
        directory = (args.output or Path(temp)).resolve()
        directory.mkdir(parents=True, exist_ok=True)
        for target in TARGETS if args.target == "all" else (args.target,):
            verify(target, directory, args.compiler, args.linker)


if __name__ == "__main__":
    main()
