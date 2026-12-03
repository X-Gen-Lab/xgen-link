#!/usr/bin/env python3
"""Run the protocol research comparisons in a checkout, failing on the first discrepancy."""

from pathlib import Path
import subprocess
import sys


def main():
    root = Path(__file__).resolve().parent
    gates = [
        root.parents[1] / "docs/specification/vectors/check.py",
        *(root / experiment / "check.py" for experiment in
          ("codec", "layout", "transport", "delivery", "assurance", "memory")),
        root / "check_path.py",
    ]
    for gate in gates:
        subprocess.run([sys.executable, gate], check=True, cwd=root.parents[1])
    print("M1 host comparisons passed. Target images and observed stacks use memory/check.py --targets all.")


if __name__ == "__main__":
    main()
