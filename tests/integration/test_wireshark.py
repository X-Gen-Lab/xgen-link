"""Ask the real TShark Lua API to dissect valid and damaged UDP captures."""

import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
VECTOR = bytes.fromhex("11030712020009003412feff0403020103000080ff6d29119b")


def datagram(payload):
    udp = struct.pack("!HHHH", 55999, 45891, 8 + len(payload), 0) + payload
    ip = struct.pack("!BBHHHBBH4s4s", 0x45, 0, len(udp) + 20, 1, 0, 64, 17, 0,
                     bytes([127, 0, 0, 1]), bytes([127, 0, 0, 1]))
    return bytes(12) + b"\x08\x00" + ip + udp


def check(tshark):
    damaged = bytearray(VECTOR)
    damaged[-1] ^= 1
    with tempfile.TemporaryDirectory() as tmp:
        pcap = Path(tmp, "echo.pcap")
        with pcap.open("wb") as output:
            output.write(struct.pack("<IHHIIII", 0xa1b2c3d4, 2, 4, 0, 0, 65535, 1))
            for packet in (VECTOR, damaged, VECTOR[:-5]):
                ethernet = datagram(packet)
                output.write(struct.pack("<IIII", 1, 0, len(ethernet), len(ethernet)) + ethernet)
        command = [tshark, "-n", "-r", str(pcap), "-X", f"lua_script:{ROOT}/tools/xlink/xlink.lua",
                   "-T", "fields", "-e", "xlink.src", "-e", "xlink.port", "-e", "xlink.crc.good",
                   "-e", "xlink.bad_crc", "-e", "xlink.malformed"]
        result = subprocess.run(command, capture_output=True, text=True, check=True)
        valid, corrupt, short = (line.split("\t") for line in result.stdout.splitlines())
        if (int(valid[0], 16), int(valid[1], 16)) != (2, 0x1234) or valid[2].lower() not in {"1", "true"}:
            raise AssertionError(result.stdout + result.stderr)
        if corrupt[2].lower() not in {"0", "false"} or corrupt[3] != "1" or short[4] != "1":
            raise AssertionError(result.stdout + result.stderr)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tshark", default="tshark")
    check(parser.parse_args().tshark)
