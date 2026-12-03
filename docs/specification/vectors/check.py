#!/usr/bin/env python3
"""Replay the three M0 specification corpora without an installed XLink SDK."""
from pathlib import Path
import subprocess
import sys


if __name__ == "__main__":
    directory = Path(__file__).resolve().parent
    for area in ("encoding", "budgets", "contracts"):
        subprocess.run([sys.executable, "-B", directory / f"check_{area}.py"], check=True)
