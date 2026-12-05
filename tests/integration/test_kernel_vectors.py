"""Compare the production local callback views with M1's immutable Canonical records."""

import argparse
import importlib.util
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
LAYOUT = {
    "sample-motion": "sample4", "sample-empty": "sample0", "sample-eight": "sample8",
    "sample-bulk": "sample256", "rpc-request": "request2", "rpc-response": "response2",
}


def observations(lines):
    captured = {}
    for line in lines.splitlines():
        *header, payload = line.split()
        flow, schema, kind, traffic, domain, source, sep, target, dep, sgen, tgen, *identity = map(int, header)
        if flow in captured:
            raise ValueError(f"duplicate local delivery for flow {flow}")
        result = {
            "schema_id": schema, "traffic_class": traffic,
            "kind": {1: "SAMPLE", 3: "REQUEST", 4: "RESPONSE"}[kind],
            "source": [domain, source, sep], "destination": [domain, target, dep],
            "source_generation": sgen, "target_generation": tgen,
            "payload": bytes.fromhex("" if payload == "-" else payload).hex(" "),
        }
        if kind == 1:
            result["sequence"], = identity
        else:
            message, requester, transaction, outcome = identity
            result.update(message_id=message, requester_generation=requester, transaction_id=transaction)
            if kind == 4:
                result["outcome"] = outcome
            elif outcome:
                raise ValueError("request received a response outcome")
        captured[flow] = result
    return captured


def verify(peer):
    codec_spec = importlib.util.spec_from_file_location("m1_codec", ROOT / "tests/research/m1/codec/check.py")
    codec = importlib.util.module_from_spec(codec_spec)
    codec_spec.loader.exec_module(codec)
    corpus = json.loads((ROOT / "tests/research/m1/layout/vectors.json").read_text())
    raw = {row["name"]: bytes.fromhex(row["a_pdu"]) for row in corpus["workloads"]}
    for wide in (False, True):
        expected = {}
        for name, case in LAYOUT.items():
            flow = codec.WORKLOADS[name]
            fields = codec.python_read(name, raw[case])
            if fields["kind"] == "SAMPLE":
                if (fields.pop("flow_id"), fields.pop("schema")) != (flow["flow"], flow["schema"]):
                    raise ValueError(f"invalid M1 mapping for {name}")
            fields["schema_id"] = flow["schema_id"]
            if wide:
                for field in ("source_generation", "target_generation", "message_id",
                              "requester_generation", "transaction_id"):
                    if field in fields:
                        fields[field] += 0x1234567800000000
                if "sequence" in fields:
                    fields["sequence"] = 0xFFFFFFFF
            expected[flow["flow"]] = fields
        args = [peer, "--wide"] if wide else [peer]
        output = subprocess.run(args, check=True, capture_output=True, text=True, timeout=10).stdout
        actual = observations(output)
        if actual != expected:
            raise ValueError(f"local callback mismatch (wide={wide})\nexpected {expected}\nreceived {actual}")
    print("Six M1 records match local C delivery, including an empty sample and a 256-byte sample. "
          "All six also preserve full-width generation, sequence and RPC identities.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--peer", required=True, type=Path)
    verify(parser.parse_args().peer.resolve())
