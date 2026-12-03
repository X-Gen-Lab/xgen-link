"""Run protected C/Python interchange and re-open the host's durable nonce state."""

import argparse
from contextlib import closing
from dataclasses import replace
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from xlink.security import SecurePeer
from xlink.wire import (
    EXT_REFERENCE, EXT_SECURITY, REFERENCE, RELIABLE, Extension, Kind, Packet,
    WireError, decode, encode,
)


class PeerTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.key = self.root / "public-test-vector.key"
        self.key.write_bytes(bytes(range(32)))

    def provision(self, name, local, remote, *, tx, rx):
        path = self.root / f"{name}.json"
        cfg = {"node": local[0], "session": local[1], "remote": remote[0], "remote_session": remote[1]}
        for direction, (key_id, prefix) in (("tx", tx), ("rx", rx)):
            cfg[direction] = {"key_id": key_id, "key_file": self.key.name, "prefix": prefix, "floor": 0}
        path.write_text(json.dumps(cfg), encoding="utf-8")
        return path, self.root / f"{name}.sqlite3"

    def test_authenticated_interop_after_restart(self):
        files = self.provision("host", (9, 22), (2, 0x01020304), tx=(7, 77), rx=(7, 55))
        with closing(SecurePeer(*files)) as p:
            sealed = decode(subprocess.check_output([PEER, "seal-vector"]))
            with self.assertRaises(WireError):
                p.open(replace(sealed, payload=b"\x00" + sealed.payload[1:]))
            plain = p.open(replace(sealed, hops=1))
            self.assertEqual(plain.payload, b"\0\x80\xff")
            self.assertEqual(p.next_sequence(), 0)
            msg = Packet(Kind.EVENT, 9, 2, 7, 0, 22, b"abc")
            first = p.seal(msg)
            self.assertEqual(decode(subprocess.check_output([PEER, "open-vector"], input=encode(first))), msg)
        with closing(SecurePeer(*files)) as p:
            self.assertEqual(p.next_sequence(), 1)
            with self.assertRaises(WireError):
                p.open(sealed)
            self.assertNotEqual(encode(first), encode(p.seal(msg)))

    def test_rotated_rpc_ignores_delayed_authenticated_reply(self):
        def reply(peer, request):
            ref = Extension(EXT_REFERENCE, REFERENCE.pack(request.session, request.sequence))
            return peer.seal(Packet(Kind.RESPONSE, peer.node, request.source, request.port,
                                    peer.next_sequence(), peer.session, request.payload, extensions=(ref,)))

        server = (2, 111)
        old, new = (9, 22), (9, 23)
        client_files = self.provision("client", old, server, tx=(7, 77), rx=(7, 55))
        server_files = self.provision("server", server, old, tx=(7, 55), rx=(7, 77))
        with closing(SecurePeer(*client_files)) as sender, closing(SecurePeer(*server_files)) as receiver:
            old_seq = sender.next_sequence()
            first = Packet(Kind.REQUEST, old[0], server[0], 7, old_seq, old[1], b"old", flags=RELIABLE)
            delayed_reply = reply(receiver, receiver.open(sender.seal(first)))
            delayed_request = sender.seal(first)

        # The new CLI process shares the original durable state; key ID 8 is
        # a new deployment label for the same key bytes and directional prefix.
        client_files = self.provision("client", new, server, tx=(8, 77), rx=(7, 55))
        server_files = self.provision("server", server, new, tx=(7, 55), rx=(8, 77))
        with closing(SecurePeer(*server_files)) as receiver, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
            with self.assertRaises(WireError):
                receiver.open(delayed_request)
            udp.bind(("127.0.0.1", 0))
            udp.settimeout(5)
            cmd = [
                sys.executable, "-m", "xlink", "rpc", "--node", str(new[0]), "--destination", str(server[0]),
                "--port", "7", "--hex", b"new".hex(), "--peer", f"127.0.0.1:{udp.getsockname()[1]}",
                "--association", str(client_files[0]), "--state", str(client_files[1]), "--timeout", "3",
                "--retries", "0",
            ]
            with subprocess.Popen(cmd, env={**os.environ, "PYTHONPATH": str(ROOT / "tools")},
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as process:
                try:
                    raw, address = udp.recvfrom(1200)
                    sealed = decode(raw)
                    self.assertEqual(sealed.extensions[-1], Extension(EXT_SECURITY, struct.pack("<IQ", 8, 2)))
                    request = receiver.open(sealed)
                    self.assertEqual((request.session, request.sequence), (new[1], old_seq))
                    current = reply(receiver, request)
                    self.assertEqual(current.extensions[-1], Extension(EXT_SECURITY, struct.pack("<IQ", 7, 1)))
                    udp.sendto(encode(delayed_reply), address)
                    udp.sendto(encode(current), address)
                    output, error = process.communicate(timeout=5)
                    self.assertEqual(process.returncode, 0, error)
                    self.assertEqual(output.strip(), b"new".hex())
                finally:
                    if process.poll() is None:
                        process.kill()

        # Both valid server replies reached authentication; only the reference
        # to the current client session completed the RPC.
        with closing(SecurePeer(*client_files)) as reopened:
            for sealed in (delayed_reply, current):
                with self.assertRaises(WireError):
                    reopened.open(sealed)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--peer", required=True)
    opts, rest = parser.parse_known_args()
    PEER = opts.peer
    unittest.main(argv=[sys.argv[0], *rest])
