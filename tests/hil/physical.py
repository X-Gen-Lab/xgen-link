"""Verify STM32 load images and the independent review of a lab acquisition."""

from pathlib import Path
import re
import struct
import subprocess

FLASH_ORIGIN = 0x08000000
ARM_HEADER = struct.Struct("<16sHHIIIIIHHHHHH")
PROGRAM_HEADER = struct.Struct("<IIIIIIII")
REVIEW_SCOPE = ("physical-boards", "candidate-firmware-build-provenance", "running-firmware", "flash-readback",
                "link-map-and-memory", "raw-calibration-and-event-projection")


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def stm32_image(image, flash, capacity, ram, marker):
    """Return the Flash span and per-region SRAM span after checking readback."""
    require(len(image) >= ARM_HEADER.size, "truncated firmware ELF")
    ident, kind, machine, version, reset, offset, _, _, size, ph_size, count, *_ = ARM_HEADER.unpack_from(image)
    require(ident[:7] == b"\x7fELF\x01\x01\x01" and kind == 2 and machine == 40 and version == 1 and
            size == ARM_HEADER.size and ph_size == PROGRAM_HEADER.size and offset >= size and
            0 < count <= 128 and offset + count * ph_size <= len(image),
            "expected a linked little-endian ARM executable")
    require(0 < capacity <= 0x10000000 and 8 <= len(flash) <= capacity,
            "invalid Flash readback span")
    ranges = {name: [] for name in ram}
    programmed = []
    entry = marker_found = False
    vector = None
    for index in range(count):
        kind, position, virtual, physical, file_size, memory_size, flags, _ = (
            PROGRAM_HEADER.unpack_from(image, offset + index * ph_size))
        if kind != 1 or not memory_size:
            continue
        require(file_size <= memory_size and position + file_size <= len(image),
                "firmware load segment exceeds its ELF")
        if file_size:
            start = physical - FLASH_ORIGIN
            stop = start + file_size
            require(0 <= start < stop <= len(flash), "firmware load segment is outside Flash readback")
            data = image[position:position + file_size]
            require(data == flash[start:stop], "Flash readback differs from the linked image")
            programmed.append((start, stop))
            if virtual == physical:
                require(file_size == memory_size, "invalid zero-fill segment in Flash")
                marker_found |= bool(marker and marker in data)
                entry |= bool(flags & 1 and virtual <= (reset & ~1) < virtual + file_size)
                if physical == FLASH_ORIGIN and file_size >= 8:
                    vector = struct.unpack_from("<II", data)
                continue
        owners = [name for name, (start, limit) in ram.items()
                  if start <= virtual < virtual + memory_size <= limit]
        require(len(owners) == 1, "firmware VMA is outside its declared SRAM")
        ranges[owners[0]].append((virtual, virtual + memory_size))
    require(vector is not None and marker_found and entry and reset & 1 and vector[1] == reset and
            vector[0] % 8 == 0 and any(start < vector[0] <= stop for start, stop in ram.values()),
            "missing linked deployment identity, executable reset vector or initial stack")
    programmed.sort()
    require(programmed[-1][1] == len(flash) and
            all(a[1] <= b[0] for a, b in zip(programmed, programmed[1:])),
            "overlapping or incomplete Flash load segments")
    spans = {}
    for name, intervals in ranges.items():
        intervals.sort()
        require(all(a[1] <= b[0] for a, b in zip(intervals, intervals[1:])), "overlapping SRAM load segments")
        spans[name] = intervals[-1][1] - ram[name][0] if intervals else 0
    return len(flash), spans


def identity(revision, ir_digest, scenario, role):
    require(re.fullmatch(r"[a-zA-Z][a-zA-Z0-9_]{0,47}", role) and
            re.fullmatch(r"[a-zA-Z][a-zA-Z0-9_]{0,47}", scenario), "invalid physical role or scenario")
    return f"XLinkHIL1:{revision}:{ir_digest}:{scenario}:{role}".encode("ascii") + b"\0"


def verify_review(statement, signature, key, expected, read_json, digest):
    """Trust the key selected by the qualification authority outside the evidence."""
    statement, signature, key = (Path(path).resolve(strict=True) for path in (statement, signature, key))
    require(len({statement, signature, key}) == 3, "review requires separate files and trust key")
    before = digest(statement), digest(signature), digest(key)
    review = read_json(statement)
    require(type(review["format"]) is int and review["format"] == 1 and
            review["purpose"] == "xlink-independent-physical-review" and
            set(review["confirmed"]) == set(REVIEW_SCOPE) and len(review["confirmed"]) == len(REVIEW_SCOPE) and
            all(review.get(field) == value for field, value in expected.items()) and
            all(isinstance(review[field], str) and review[field].strip()
                for field in ("reviewer", "projection_method", "board_observation_method")),
            "independent physical review does not cover this evidence")
    result = subprocess.run(("openssl", "dgst", "-sha256", "-verify", str(key), "-signature", str(signature),
                             str(statement)), capture_output=True, timeout=15)
    require(result.returncode == 0, "independent physical review signature was rejected")
    require(before == (digest(statement), digest(signature), digest(key)), "review files changed during verification")
    return {"statement_sha256": before[0], "signature_sha256": before[1],
            "trust_key_sha256": before[2], "reviewer": review["reviewer"]}
