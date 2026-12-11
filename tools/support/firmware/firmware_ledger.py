"""Read final firmware sections and observe architectural stack use."""
import hashlib
from pathlib import Path
import re
import subprocess

from observe import arm_samples

FIRMWARE = Path(__file__).resolve().parent
TARGETS = {"avr": ("avr-", 512, 8192), "arm": ("arm-none-eabi-", 16384, 262144)}
HEAP = {"malloc", "calloc", "realloc", "free", "_malloc_r", "_calloc_r", "_realloc_r", "_free_r", "_sbrk", "sbrk"}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def execute(command, **kwargs):
    return subprocess.run(command, text=True, capture_output=True, check=True,
                          timeout=60, **kwargs).stdout.strip()


def symbols(tool, image):
    output = execute([tool, "-n", "--defined-only", image])
    return {name: int(address, 16) for address, kind, name in
            (line.split(maxsplit=2) for line in output.splitlines())}


def sram_symbols(prefix, image, origin, static):
    output = execute([prefix + "readelf", "-sW", image])
    objects = []
    for line in output.splitlines():
        fields = line.split()
        if len(fields) < 8 or not fields[0].endswith(":") or fields[3] != "OBJECT" or not fields[6].isdigit():
            continue
        address, size = int(fields[1], 16), int(fields[2], 0)
        if size and origin <= address < origin + static:
            require(address + size <= origin + static, f"SRAM object exceeds its section: {fields[7]}")
            objects.append((address, -size, fields[7]))
    report = {}
    covered_until = origin
    for address, negative_size, name in sorted(objects):
        end = address - negative_size
        # Aliases and compiler-emitted subobjects describe the same storage.
        if end <= covered_until:
            continue
        key = "widths" if name.startswith("widths.") else name
        require(key not in report, f"ambiguous SRAM symbol: {key}")
        report[key] = end - max(address, covered_until)
        covered_until = end
    report["alignment_and_gaps"] = static - sum(report.values())
    return report


def target_flags(target):
    return ["-mmcu=attiny85"] if target == "avr" else ["-mcpu=cortex-m0", "-mthumb"]


def trace_arm(image, trace, names, codec):
    # The existing instruction-level observer checks reset, aligned SP and exit.
    execute(["qemu-system-arm", "-M", "microbit", "-nographic", "-semihosting",
             "-accel", "tcg,one-insn-per-tb=on", "-d", "cpu,nochain",
             "-D", trace, "-kernel", image])
    floor, top = names["__bss_end"], names["__stack_top"]
    lowest, count = top, 0
    with trace.open() as lines:
        for sp in arm_samples(lines, names, image):
            require(floor <= sp <= top and sp % 4 == 0, f"ARM stack out of range: {sp:#x}")
            lowest = min(lowest, sp)
            count += 1
    result = {"stack_top": top, "lowest_sp": lowest, "stack_bytes": top - lowest,
              "instructions_reset_to_exit_trap": count}
    if codec:
        # Registers are dumped before each instruction. Count the complete
        # first successful call including its return, excluding the caller.
        call_pc = names["m1_decode_trial"]
        registers = re.compile(r"^R12=[\da-f]+ R13=([\da-f]+) R14=([\da-f]+) R15=([\da-f]+)")
        return_pc = entry_sp = None
        elapsed = 0
        with trace.open() as lines:
            for line in lines:
                match = registers.match(line)
                if not match:
                    continue
                sp, lr, pc = (int(field, 16) for field in match.groups())
                if return_pc is None:
                    if pc != call_pc:
                        continue
                    entry_sp, return_pc = sp, lr & ~1
                elif (pc, sp) == (return_pc, entry_sp):
                    break
                elapsed += 1
            else:
                raise ValueError("ARM trace missed the first decode return")
        require(elapsed > 0, "ARM trace missed the first decode call")
        result["first_valid_decode_instructions"] = elapsed
    trace.unlink()
    return result


def trace_avr(observer, image, codec):
    command = [observer, image, "attiny85"]
    if codec:
        command.append("m1_decode_trial")
    output = execute(command)
    stack = re.search(r"stack top=(0x\w+) lowest=(0x\w+) static end=(0x\w+) observed=(\d+)", output)
    require(stack is not None, f"AVR run missed stack observation: {output}")
    top, lowest, _, used = (int(value, 0) for value in stack.groups())
    result = {"stack_top": top, "lowest_sp": lowest, "stack_bytes": used,
              "cycles_main_to_exit": int(re.search(r"main-to-exit cycles=(\d+)", output)[1])}
    if codec:
        result["first_valid_decode_cycles"] = int(re.search(r"first-call cycles=(\d+)", output)[1])
    return result


def image_sections(prefix, image, flash, origin, names):
    fields = execute([prefix + "size", image]).splitlines()[-1].split()
    text, data, bss = map(int, fields[:3])
    headers = execute([prefix + "objdump", "-h", image]).splitlines()
    ends = []
    for i, line in enumerate(headers[:-1]):
        fields = line.split()
        if len(fields) >= 7 and fields[0].isdigit() and "LOAD" in headers[i + 1]:
            size, address = int(fields[2], 16), int(fields[4], 16)
            if size and address < flash:
                ends.append(address + size)
    static = names["__bss_end"] - origin
    return {"text": text, "data": data, "bss": bss, "flash_span": max(ends), "static_span": static,
            "sram_symbols": sram_symbols(prefix, image, origin, static)}


def tool_versions(target, prefix):
    libraries = ["libgcc.a", "libc.a"] + (["crtattiny85.o"] if target == "avr" else [])
    hashes = {}
    for name in libraries:
        library = Path(execute([prefix + "gcc", *target_flags(target), "-print-file-name=" + name]))
        hashes[name] = hashlib.sha256(library.read_bytes()).hexdigest()
    return {"compiler": execute([prefix + "gcc", "--version"]).splitlines()[0],
            "linker": execute([prefix + "ld", "--version"]).splitlines()[0],
            "library_sha256": hashes, "simulator": (
                "simavr " + execute(["pkg-config", "--modversion", "simavr"]) if target == "avr" else
                execute(["qemu-system-arm", "--version"]).splitlines()[0])}
