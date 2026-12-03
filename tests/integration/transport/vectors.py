"""Render the existing M0 record bytes and M1 workload limits for the target fixture."""

import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]


def records():
    corpus = json.loads((ROOT / "docs/specification/vectors/encoding.json").read_text())
    work = json.loads((ROOT / "research/m1/codec/workloads.json").read_text())["workloads"]
    transport = json.loads((ROOT / "research/m1/transport/vectors.json").read_text())
    geometry = {item["pdu"]: item for item in transport["geometry"]}
    order = transport["interleaving"]
    sample = bytes.fromhex(next(row["ingress"] for row in corpus["hop"] if row["case"] == "one-router"))
    response = bytes.fromhex(next(row["pdu"] for row in corpus["canonical"] if row["case"] == "rpc-response"))
    crc = bytes.fromhex(next(row["one_hop_crc_le"] for row in work if row["name"] == "rpc-response"))
    compact = bytes.fromhex(next(row["data"] for row in corpus["compact"] if row["case"] == "motion"))
    return {"sample": sample, "reply": b"\x01" + response + crc, "compact": compact}, geometry, order


def write_header(path):
    octets, geometry, order = records()
    lines = ["/* Generated from the versioned protocol corpus. */", "#include <stdint.h>"]
    for name, data in octets.items():
        values = ", ".join(f"0x{byte:02x}" for byte in data)
        lines.append(f"static const uint8_t m3_{name}[] = {{{values}}};")
    for name, pdu in (("SAMPLE", "sample"), ("REPLY", "rpc-response")):
        for bus in ("classic", "fd"):
            for field in ("frames", "data_bytes"):
                value = geometry[pdu][f"{bus}_{field}"]
                lines.append(f"#define M3_{bus.upper()}_{name}_{field.upper()} {value}U")
    for name, value in (("FRAME_US", order["frame_time_us"]), ("LIFETIME_US", order["deadline_us"]),
                        ("CONTROL_US", order["multiple"]["control_latency_us"]),
                        ("PEAK_SLOTS", order["multiple"]["rx_peak_count"]),
                        ("PEAK_BYTES", order["multiple"]["rx_peak_reserved_bytes"])):
        lines.append(f"#define M3_{name} {value}U")
    path.write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    write_header(Path(sys.argv[1]))
