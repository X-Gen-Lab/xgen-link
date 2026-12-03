#!/usr/bin/env python3
"""Check every translatable source string and build both reference sites."""
import argparse
from pathlib import Path
import subprocess
import sys

from babel.messages.pofile import read_po


def build(root, output):
    source = root / "docs" / "zh"
    catalogues = root / "docs" / "locale" / "en" / "LC_MESSAGES"
    templates = output / "gettext"
    sphinx = [sys.executable, "-m", "sphinx", "-q", "-W", "--keep-going", "-E", "-a"]
    subprocess.run([*sphinx, "-b", "gettext", source, templates], check=True)
    stems = {p.stem for p in source.glob("*.md")}
    if {p.stem for p in catalogues.glob("*.po")} != stems:
        raise SystemExit("English catalogues must match all Chinese source pages")
    for name in sorted(stems):
        with (templates / (name + ".pot")).open("rb") as f:
            expected = {m.id for m in read_po(f) if m.id}
        with (catalogues / (name + ".po")).open("rb") as f:
            translations = read_po(f, locale="en")
        actual = {m.id for m in translations if m.id and m.string and not m.fuzzy}
        if expected != actual:
            raise SystemExit(f"{name}: incomplete or stale English strings {expected ^ actual}")
    for lang in ("zh_CN", "en"):
        subprocess.run([*sphinx, "-b", "html", "-D", f"language={lang}",
                        source, output / lang], check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=Path("build/docs"))
    args = parser.parse_args()
    build(Path(__file__).resolve().parents[2], args.output.resolve())
