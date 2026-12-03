"""Exercise the OTA CLI against a rebooted production C UDP endpoint."""

from contextlib import contextmanager
import json
import os
from pathlib import Path
import select
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from xlink.udp import Client


def command(*args, check=True):
    return subprocess.run(
        [sys.executable, "-m", "xlink", *map(str, args)],
        env={**os.environ, "PYTHONPATH": str(ROOT / "tools")},
        capture_output=True, text=True, check=check, timeout=12,
    )


@contextmanager
def peer(exe, directory, public_key, incarnation):
    with subprocess.Popen(
        [exe, str(directory), public_key.hex(), str(incarnation)],
        stdout=subprocess.PIPE, text=True,
    ) as process:
        try:
            if not select.select([process.stdout], [], [], 5)[0]:
                raise RuntimeError("C OTA peer did not start")
            line = process.stdout.readline().split()
            if len(line) != 2 or line[0] != "READY":
                raise RuntimeError(f"C OTA peer startup failed: {line!r}")
            yield ("127.0.0.1", int(line[1]))
        finally:
            # An abrupt restart must preserve vehicle-side staging and journal.
            process.kill()
            process.wait(timeout=2)


def run(exe):
    checks = unittest.TestCase()
    with tempfile.TemporaryDirectory() as name:
        folder = Path(name)
        key = folder / "test-only.pem"
        subprocess.run(["openssl", "genpkey", "-algorithm", "Ed25519",
                        "-out", key], check=True)
        public = subprocess.check_output(["openssl", "pkey", "-in", key,
                                          "-pubout", "-outform", "DER"])[-32:]
        payload, image = folder / "firmware.bin", folder / "signed.xli"
        payload.write_bytes(bytes(i % 251 for i in range(352)))
        command("ota-sign", payload, "--key", key, "--out", image, "--target",
                "0x1234", "--version", "7")
        signed = image.read_bytes()
        transfer = 42
        ident = struct.pack("<I", transfer)

        with peer(exe, folder, public, 101) as endpoint:
            with Client(endpoint, node=1, session=11) as client:
                checks.assertEqual(client.request(2, 0x41, ident + struct.pack("<I", len(signed))), b"")
                checks.assertEqual(client.request(2, 0x42, ident + struct.pack("<I", 0) + signed[:53]), b"")
                progress = client.request(2, 0x43, b"")
                checks.assertEqual(struct.unpack("<BIII", progress), (1, 42, len(signed), 53))

        def send(endpoint, path, op_id, session, check=True):
            return command("ota-send", path, "--peer", f"{endpoint[0]}:{endpoint[1]}",
                           "--node", 1, "--destination", 2, "--session", session,
                           "--transfer-id", op_id, "--chunk", 41,
                           "--activate", "--timeout", "0.25", "--retries", 2,
                           check=check)

        with peer(exe, folder, public, 102) as endpoint:
            result = send(endpoint, image, transfer, 12)
            report = json.loads(result.stdout)
            checks.assertEqual((report["phase"], report["committed"]), (3, len(signed)))
        checks.assertEqual((folder / "image-42.bin").read_bytes(), signed)
        checkpoint = (folder / "checkpoint").read_bytes()
        checks.assertEqual(struct.unpack("<BIIII", checkpoint), (3, 42, len(signed), len(signed), 42))

        # Keep a valid digest and alter only the detached signature. The CLI
        # sends it to the receiver, where the installed C verifier refuses it.
        damaged = folder / "wrong-signature.xli"
        damaged.write_bytes(signed[:-1] + bytes((signed[-1] ^ 1,)))
        with peer(exe, folder, public, 103) as endpoint:
            result = send(endpoint, damaged, 43, 13, check=False)
            checks.assertNotEqual(result.returncode, 0, result.stdout)
        checks.assertEqual((folder / "image-42.bin").read_bytes(), signed)
        checkpoint = (folder / "checkpoint").read_bytes()
        checks.assertEqual(struct.unpack("<BIIII", checkpoint), (1, 43, len(signed), len(signed), 42))


if __name__ == "__main__":
    run(sys.argv[1])
