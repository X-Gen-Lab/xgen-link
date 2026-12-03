"""Exercise durable updates and single-owner scheduling over a real UDP socket."""

import argparse
from contextlib import contextmanager
from itertools import count
import json
import os
from pathlib import Path
import select
import signal
import struct
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from xlink.ota import (ABORTED, ACTIVATE, BEGIN, DEVICE_INFO, FINISH, PROGRESS,
                       SELECTED, VERIFIED, WRITE, WRITING)
from xlink.udp import Client, RemoteError
from xlink.wire import Kind, Packet, RELIABLE, decode, encode

ABORT = 0x0046
CHECKPOINT = struct.Struct("<BIIII")  # local file also records the boot choice
PROGRESS_RECORD = struct.Struct("<BIII")


def command(*args, check=True):
    return subprocess.run(
        [sys.executable, "-m", "xlink", *map(str, args)],
        env={**os.environ, "PYTHONPATH": str(ROOT / "tools")},
        capture_output=True, text=True, check=check, timeout=12,
    )


def enqueue(client, port, data):
    """Submit without waiting, so another request can enter the same socket."""
    seq = client.sequence.take()
    packet = Packet(Kind.REQUEST, client.node, 2, port, seq,
                    client.sequence.session, data, flags=RELIABLE)
    client.socket.send(encode(packet))
    return (packet.session, seq)


def progress(client):
    return PROGRESS_RECORD.unpack(client.request(2, PROGRESS, b""))


class SignedUpdate(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        files = tempfile.TemporaryDirectory()
        cls.addClassCleanup(files.cleanup)
        folder = Path(files.name)
        key = folder / "test-only.pem"
        subprocess.run(["openssl", "genpkey", "-algorithm", "Ed25519",
                        "-out", key], check=True)
        cls.public = subprocess.check_output(
            ["openssl", "pkey", "-in", key, "-pubout", "-outform", "DER"])[-32:]

        def sign(name, data, version):
            source, image = folder / f"{name}.bin", folder / f"{name}.xli"
            source.write_bytes(data)
            command("ota-sign", source, "--key", key, "--out", image, "--target",
                    "0x1234", "--version", version)
            return image

        cls.old = sign("previous", b"previous release", 7)
        cls.image = sign("firmware", bytes(i % 251 for i in range(352)), 8)
        cls.signed = cls.image.read_bytes()

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.store = Path(directory.name)
        self.sessions = count(101)

    def line(self, proc):
        self.assertTrue(select.select([proc.stdout], [], [], 5)[0],
                        "C OTA endpoint did not reach the expected boundary")
        return proc.stdout.readline().split()

    @contextmanager
    def peer(self, *gate):
        args = [self.exe, str(self.store), self.public.hex(),
                str(next(self.sessions)), *gate]
        with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              text=True) as proc:
            try:
                ready = self.line(proc)
                self.assertEqual(ready[:1], ["READY"], f"endpoint exited: {ready!r}")
                yield ("127.0.0.1", int(ready[1])), proc
            finally:
                if proc.poll() is None:
                    proc.kill()
                    self.assertEqual(proc.wait(timeout=5), -signal.SIGKILL)

    @contextmanager
    def connection(self, *gate):
        with self.peer(*gate) as (address, proc):
            with Client(address, node=1, session=next(self.sessions)) as client:
                yield client, proc

    def upload(self, image, ident, check=True):
        with self.peer() as (address, _):
            return command("ota-send", image, "--peer", f"{address[0]}:{address[1]}",
                           "--node", 1, "--destination", 2, "--session", next(self.sessions),
                           "--transfer-id", ident, "--chunk", 41, "--activate",
                           "--timeout", "0.25", "--retries", 2, check=check)

    def checkpoint(self, file="checkpoint"):
        return CHECKPOINT.unpack((self.store / file).read_bytes())

    def test_cli_resume_and_reject_signature(self):
        size = len(self.signed)
        with self.connection() as (client, _):
            self.assertEqual(client.request(2, BEGIN, struct.pack("<II", 42, size)), b"")
            block = struct.pack("<II", 42, 0) + self.signed[:53]
            self.assertEqual(client.request(2, WRITE, block), b"")
            self.assertEqual(progress(client), (WRITING, 42, size, 53))

        result = json.loads(self.upload(self.image, 42).stdout)
        self.assertEqual((result["phase"], result["committed"]), (SELECTED, size))
        self.assertEqual(self.checkpoint(), (SELECTED, 42, size, size, 42))

        # Corrupt only the signature so the CLI reaches the installed C verifier.
        damaged = self.store / "wrong-signature.xli"
        damaged.write_bytes(self.signed[:-1] + bytes([self.signed[-1] ^ 1]))
        rejected = self.upload(damaged, 43, check=False)
        self.assertNotEqual(rejected.returncode, 0)
        self.assertIn("remote status 8", rejected.stderr)  # XLINK_DENIED
        self.assertEqual((self.store / "image-42.bin").read_bytes(), self.signed)
        self.assertEqual(self.checkpoint(), (WRITING, 43, size, size, 42))

    def cut_and_replay(self, op, port, body, before, after, staged):
        for edge, durable in (("before", before), ("after", after)):
            with self.subTest(op=op, cut=edge):
                with self.connection(op, edge) as (client, proc):
                    self.assertEqual(progress(client), before[:4])
                    enqueue(client, port, body)
                    self.assertEqual(self.line(proc), ["PAUSED", op, edge])
                    self.assertFalse(select.select([client.socket], [], [], 0)[0])
                    # Leaving the context kills the paused owner before its reply.
                self.assertEqual(self.checkpoint(), durable)
                if edge == "before":
                    self.assertEqual(self.checkpoint(".new"), after)
                else:
                    self.assertFalse((self.store / ".new").exists())
                self.assertEqual((self.store / f"image-{after[1]}.bin").read_bytes(), staged)
                self.assertEqual((self.store / "image-41.bin").read_bytes(), self.old.read_bytes())

        with self.connection(op, "before") as (client, _):
            self.assertEqual(progress(client), after[:4])
            # A new session repeats the lost reply's operation. Any second
            # journal write would block at the armed gate and fail this request.
            self.assertEqual(client.request(2, port, body), b"")
            self.assertEqual(progress(client), after[:4])

    def write_tail(self, client):
        for offset in range(53, len(self.signed), 53):
            block = struct.pack("<II", 42, offset) + self.signed[offset:offset + 53]
            self.assertEqual(client.request(2, WRITE, block), b"")

    def test_journal_cuts(self):
        size, old_size = len(self.signed), self.old.stat().st_size
        self.upload(self.old, 41)
        selected_old = (SELECTED, 41, old_size, old_size, 41)
        writing = (WRITING, 42, size, 0, 41)
        first = (WRITING, 42, size, 53, 41)
        complete = (WRITING, 42, size, size, 41)
        verified = (VERIFIED, 42, size, size, 41)
        selected = (SELECTED, 42, size, size, 42)
        ident = struct.pack("<I", 42)
        block = struct.pack("<II", 42, 0) + self.signed[:53]
        self.cut_and_replay("begin", BEGIN, struct.pack("<II", 42, size),
                            selected_old, writing, b"")
        self.cut_and_replay("write", WRITE, block, writing, first, self.signed[:53])
        with self.connection() as (client, _):
            with self.assertRaises(RemoteError) as error:
                client.request(2, WRITE, block[:-1] + bytes([block[-1] ^ 1]))
            self.assertEqual(error.exception.status, 9)  # XLINK_CORRUPT
            self.assertEqual(progress(client), first[:4])
            self.write_tail(client)
        self.cut_and_replay("finish", FINISH, ident, complete, verified, self.signed)
        self.cut_and_replay("activate", ACTIVATE, ident, verified, selected, self.signed)

        with self.connection() as (client, _):
            self.assertEqual(client.request(2, BEGIN, struct.pack("<II", 43, size)), b"")
        writing_next = (WRITING, 43, size, 0, 42)
        aborted = (ABORTED, 43, size, 0, 42)
        self.cut_and_replay("abort", ABORT, struct.pack("<I", 43), writing_next, aborted, b"")
        with self.connection() as (client, _):
            with self.assertRaises(RemoteError) as error:
                client.request(2, BEGIN, struct.pack("<II", 43, size))
            self.assertEqual(error.exception.status, 8)  # XLINK_DENIED
        self.assertEqual((self.store / "image-42.bin").read_bytes(), self.signed)

    def held_callback(self, op, port, body):
        with self.connection(op, "work") as (client, proc):
            ota = enqueue(client, port, body)
            self.assertEqual(self.line(proc), ["PAUSED", op, "work"])
            probe = enqueue(client, DEVICE_INFO, b"")
            start = time.monotonic()
            self.assertFalse(select.select([client.socket], [], [], self.hold_ms / 1000)[0])
            released = time.monotonic()
            proc.stdin.write("\n")
            proc.stdin.flush()
            client.socket.settimeout(3)
            replies = {}
            for _ in range(2):
                reply = decode(client.socket.recv(256))
                self.assertEqual((reply.type, reply.source, reply.destination),
                                 (Kind.RESPONSE, 2, 1))
                for extension in reply.extensions:
                    if extension.type == 1:  # XLINK_EXT_RESULT
                        self.assertEqual(extension.value, b"\x00")
                replies[reply.reference] = (reply.port, reply.payload)
            self.assertEqual(replies[ota], (port, b""))
            info_port, info = replies[probe]
            self.assertEqual((info_port, len(info)), (DEVICE_INFO, 36))
            print(f"{op} held_ms={(released - start) * 1000:.1f} "
                  f"release_to_both_replies_ms={(time.monotonic() - released) * 1000:.1f}")

    def test_single_owner_stalls(self):
        self.held_callback("begin", BEGIN, struct.pack("<II", 42, len(self.signed)))
        self.held_callback("write", WRITE, struct.pack("<II", 42, 0) + self.signed[:53])
        with self.connection() as (client, _):
            self.write_tail(client)
        self.held_callback("finish", FINISH, struct.pack("<I", 42))
        self.assertEqual(self.checkpoint(), (VERIFIED, 42, len(self.signed), len(self.signed), 0))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("peer", help="path to xlink_ota_peer")
    parser.add_argument("--hold-ms", type=int, default=50,
                        help="owner pause per timing probe (1..5000 ms)")
    config = parser.parse_args()
    if not 1 <= config.hold_ms <= 5000:
        parser.error("--hold-ms must be between 1 and 5000")
    SignedUpdate.exe = config.peer
    SignedUpdate.hold_ms = config.hold_ms
    unittest.main(argv=[sys.argv[0]], verbosity=2)
