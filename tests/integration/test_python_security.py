"""Run protected C/Python interchange and re-open the host's durable nonce state."""

import argparse
from dataclasses import replace
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from xlink.security import SecurePeer
from xlink.wire import Kind, Packet, WireError, decode, encode


class PeerTests(unittest.TestCase):
    def test_authenticated_interop_after_restart(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            key = root / "public-test-vector.key"
            key.write_bytes(bytes(range(32)))
            assoc, db = root / "peer.json", root / "counters.sqlite3"
            assoc.write_text(json.dumps({"node": 9, "session": 22, "remote": 2, "remote_session": 0x01020304,
                                         "tx": {"key_id": 7, "key_file": key.name, "prefix": 77, "floor": 0},
                                         "rx": {"key_id": 7, "key_file": key.name, "prefix": 55, "floor": 0}}))
            p = SecurePeer(assoc, db)
            try:
                sealed = decode(subprocess.check_output([PEER, "seal-vector"]))
                with self.assertRaises(WireError):
                    p.open(replace(sealed, payload=b"\x00" + sealed.payload[1:]))
                plain = p.open(replace(sealed, hops=1))
                self.assertEqual(plain.payload, b"\0\x80\xff")
                self.assertEqual(p.next_sequence(), 0)
                msg = Packet(Kind.EVENT, 9, 2, 7, 0, 22, b"abc")
                first = p.seal(msg)
                self.assertEqual(decode(subprocess.check_output([PEER, "open-vector"], input=encode(first))), msg)
            finally:
                p.close()
            p = SecurePeer(assoc, db)
            try:
                self.assertEqual(p.next_sequence(), 1)
                with self.assertRaises(WireError):
                    p.open(sealed)
                self.assertNotEqual(encode(first), encode(p.seal(msg)))
            finally:
                p.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--peer", required=True)
    opts, rest = parser.parse_known_args()
    PEER = opts.peer
    unittest.main(argv=[sys.argv[0], *rest])
