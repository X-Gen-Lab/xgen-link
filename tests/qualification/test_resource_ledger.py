#!/usr/bin/env python3
"""Check resident SRAM accounting on a real linked ELF with an object alias."""

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/support/firmware"))
from firmware_ledger import sram_symbols, symbols

SOURCE = """
volatile unsigned char payload[24] __attribute__((section(".ledger_payload")));
extern volatile unsigned char alias[24] __attribute__((alias("payload")));
int main(void) { return alias[0]; }
"""


def check(root):
    source = root / "object.c"
    image = root / "object.elf"
    source.write_text(SOURCE, encoding="utf-8")
    subprocess.run(("cc", source, "-o", image), check=True, timeout=15)
    names = symbols("nm", image)
    assert names["payload"] == names["alias"]
    report = sram_symbols("", image, names["payload"], 24)
    assert report == {"alias": 24, "alignment_and_gaps": 0}, report


if __name__ == "__main__":
    assert shutil.which("cc") and shutil.which("nm") and shutil.which("readelf")
    with tempfile.TemporaryDirectory(prefix="xlink-ledger-contract-") as scratch:
        check(Path(scratch))
    print("ELF aliases occupy one resident SRAM interval")
