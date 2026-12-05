#!/usr/bin/env python3
"""Compare independently stated M1 delivery expectations with the runnable probes."""

import argparse
import json
from pathlib import Path

from ownership import probe_ownership
from rpc import probe_rpc


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json", action="store_true", help="print all observed fixture outputs")
    args = parser.parse_args()
    expected = json.loads(Path(__file__).with_name("expected.json").read_text(encoding="utf-8"))
    observed = {"rpc": probe_rpc(), "ownership": probe_ownership()}
    if args.json:
        print(json.dumps(observed, indent=2))
    if expected != observed:
        from difflib import unified_diff
        old = json.dumps(expected, indent=2, sort_keys=True).splitlines()
        new = json.dumps(observed, indent=2, sort_keys=True).splitlines()
        raise SystemExit("\n".join(unified_diff(old, new, "expected", "observed", lineterm="")))
    if not args.json:
        print("M1 delivery: three RPC window policies, seven batch traces, history boundaries and three buffer modes passed.")


if __name__ == "__main__":
    main()
