#!/usr/bin/env python3
"""Check load-image reconciliation and signature trust with synthetic unit data."""

import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests/hil"))
from physical import ARM_HEADER, FLASH_ORIGIN, PROGRAM_HEADER, REVIEW_SCOPE, identity, stm32_image, verify_review
from qualify import digest, read_json


def rejects(action, reason):
    try:
        action()
    except ValueError as error:
        assert reason in str(error), error
    else:
        raise AssertionError(f"did not reject {reason}")


def image_contract():
    marker = identity("1" * 40, "2" * 64, "primary", "controller")
    sram = 0x20000000
    reset = FLASH_ORIGIN + 9
    body = struct.pack("<II", sram + 1024, reset) + b"\x00\xbf" + marker
    header = ARM_HEADER.pack(b"\x7fELF\x01\x01\x01", 2, 40, 1, reset, ARM_HEADER.size,
                             0, 0, ARM_HEADER.size, PROGRAM_HEADER.size, 2, 0, 0, 0)
    body_at = len(header) + 2 * PROGRAM_HEADER.size
    flash_load = PROGRAM_HEADER.pack(1, body_at, FLASH_ORIGIN, FLASH_ORIGIN, len(body), len(body), 5, 4)
    data_load = PROGRAM_HEADER.pack(1, body_at + len(body), sram, FLASH_ORIGIN + len(body), 2, 13, 6, 4)
    readback = body + b"\x11\x22"
    image = header + flash_load + data_load + readback
    ram = {"sram": (sram, sram + 1024)}
    assert stm32_image(image, readback, 1024, ram, marker) == (len(readback), {"sram": 13})
    rejects(lambda: stm32_image(image, readback[:-1] + b"\x00", 1024, ram, marker),
            "Flash readback differs")
    rejects(lambda: stm32_image(image, readback[:-1], 1024, ram, marker), "outside Flash readback")
    rejects(lambda: stm32_image(image, readback, 1024, ram, marker[:-1] + b"2"),
            "missing linked deployment identity")
    unbootable = bytearray(image)
    struct.pack_into("<I", unbootable, 24, 0x8001)
    rejects(lambda: stm32_image(unbootable, readback, 1024, ram, marker), "executable reset vector")


def review_contract(root):
    private, key, statement, signature = (root / name for name in ("private.pem", "key.pem", "record.json", "record.sig"))
    def openssl(*args):
        subprocess.run(("openssl", *args), check=True, capture_output=True, timeout=15)

    openssl("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", private)
    openssl("pkey", "-in", private, "-pubout", "-out", key)
    expected = {"manifest_sha256": "3" * 64, "revision": "1" * 40}
    record = {"format": 1, "purpose": "xlink-independent-physical-review", "confirmed": list(REVIEW_SCOPE),
              "reviewer": "unit fixture", "projection_method": "unit fixture",
              "board_observation_method": "unit fixture", **expected}
    statement.write_text(json.dumps(record), encoding="utf-8")
    openssl("dgst", "-sha256", "-sign", private, "-out", signature, statement)
    assert verify_review(statement, signature, key, expected, read_json, digest)["trust_key_sha256"] == digest(key)
    rejects(lambda: verify_review(statement, signature, key, {**expected, "revision": "4" * 40}, read_json, digest),
            "does not cover this evidence")
    record["reviewer"] = "modified fixture"
    statement.write_text(json.dumps(record), encoding="utf-8")
    rejects(lambda: verify_review(statement, signature, key, expected, read_json, digest), "signature was rejected")


if __name__ == "__main__":
    image_contract()
    with tempfile.TemporaryDirectory(prefix="xlink-physical-review-") as scratch:
        review_contract(Path(scratch))
    print("STM32 image and independent review unit contracts passed (no physical qualification)")
