"""Exercise the installed-format codec, generated consumer and UDP tools."""

import argparse
from dataclasses import replace
import importlib.util
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from xlink.wire import Extension, Kind, Packet, WireError, crc32c, decode, encode
from xlink.idl import generate
from xlink.udp import Client, Simulator
from xlink.monitor import Monitor
from xlink.ros2_bridge import TopicBinding

VECTOR = bytes.fromhex("11030712020009003412feff0403020103000080ff6d29119b")
SAMPLE = Packet(Kind.DATA, source=2, destination=9, port=0x1234,
                sequence=65534, session=0x01020304, payload=b"\x00\x80\xff",
                priority=3, hops=7)
CC = None
PEER = None


class WireTests(unittest.TestCase):
    def test_pinned_cross_language_vector(self):
        self.assertEqual(crc32c(b"123456789"), 0xe3069283)
        self.assertEqual(encode(SAMPLE), VECTOR)
        self.assertEqual(decode(VECTOR), SAMPLE)
        self.assertEqual(encode(replace(SAMPLE, hops=3))[-4:], VECTOR[-4:])

    def test_rejects_corruption_and_illegal_packets(self):
        for raw in (VECTOR[:-1], VECTOR + b"\0", VECTOR[:9] + bytes([22]) + VECTOR[10:]):
            with self.assertRaises(WireError):
                decode(raw)
        for packet in (replace(SAMPLE, source=0), replace(SAMPLE, type=Kind.RESPONSE),
                       replace(SAMPLE, extensions=(Extension(0xc1, b""),)),
                       replace(SAMPLE, extensions=(Extension(0x81, bytes(6)),)),
                       replace(SAMPLE, destination=0xffff, flags=8)):
            with self.assertRaises(WireError):
                encode(packet)
        unknown = replace(SAMPLE, extensions=(Extension(0x33, b"abc"),))
        self.assertEqual(decode(encode(unknown)), unknown)

    def test_c_consumer_and_response_reference(self):
        self.assertEqual(subprocess.check_output([PEER, "emit"]), VECTOR)
        self.assertEqual(subprocess.check_output([PEER, "roundtrip"], input=VECTOR), VECTOR)
        request = replace(SAMPLE, type=Kind.REQUEST, flags=8, payload=b"hello")
        reply = decode(subprocess.check_output([PEER, "reply"], input=encode(request)))
        self.assertEqual((reply.type, reply.source, reply.destination, reply.payload),
                         (Kind.RESPONSE, request.destination, request.source, b"hello"))
        self.assertEqual(reply.reference, (request.session, request.sequence))
        self.assertNotEqual(subprocess.run([PEER, "roundtrip"], input=VECTOR[:-1]).returncode, 0)


class IdlTests(unittest.TestCase):
    def test_generated_c_and_python(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            generate(ROOT / "examples/flagship_ecosystem/motor_status.json", out)
            spec = importlib.util.spec_from_file_location("generated", out / "motor_status.py")
            module = importlib.util.module_from_spec(spec)
            sys.modules[spec.name] = module
            try:
                spec.loader.exec_module(module)
                sample = module.MotorStatus(-210, -32768, 65535, 32767, 0xf1234567)
                self.assertEqual(module.MotorStatus.decode(sample.encode()), sample)
                with self.assertRaises(ValueError):
                    module.MotorStatus(32768, 0, 0, 0, 0).encode()
                with self.assertRaises(ValueError):
                    module.MotorStatus.decode(sample.encode() + b"0")
            finally:
                del sys.modules[spec.name]
            source = out / "consumer.c"
            source.write_text('''#include "motor_status.h"
#include <stdio.h>
int main(void) {
    uint8_t raw[MOTOR_STATUS_SIZE];
    motor_status_t value;
    if (fread(raw, 1, sizeof(raw), stdin) != sizeof(raw)) return 1;
    if (!motor_status_decode(&value, raw, sizeof(raw))) return 2;
    if (value.speed_rpm != -210 || value.current_ma != INT16_MIN ||
        value.fault_code != UINT32_C(0xf1234567)) return 3;
    if (!motor_status_encode(raw, sizeof(raw), &value)) return 4;
    return fwrite(raw, 1, sizeof(raw), stdout) != sizeof(raw);
}
''', encoding="utf-8")
            exe = out / "consumer"
            if Path(CC).name.lower() in {"cl", "cl.exe"}:
                subprocess.run([CC, "/nologo", "/std:c11", "/W4", "/WX", str(source),
                                f"/Fe:{exe}.exe"], check=True, cwd=out)
                exe = exe.with_suffix(".exe")
            else:
                subprocess.run([CC, "-std=c11", "-Wall", "-Wextra", "-Werror", str(source),
                                "-o", str(exe)], check=True)
            self.assertEqual(subprocess.check_output([str(exe)], input=sample.encode()), sample.encode())

    def test_invalid_and_array_schema(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            schema = out / "schema.json"
            for bad in ({"name": "return", "type": "int8"},
                        {"name": "v", "type": "float128"},
                        {"name": "v", "type": "uint64", "count": 65535}):
                schema.write_text(json.dumps({"name": "Value", "port_id": 1, "version": 1,
                                              "fields": [bad]}), encoding="utf-8")
                with self.assertRaises(ValueError):
                    generate(schema, out)

    def test_wide_fields_and_fixed_arrays(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            schema = out / "schema.json"
            schema.write_text(json.dumps({"name": "Wide", "port_id": 80, "version": 2,
                 "fields": [{"name": "s", "type": "int64", "count": 2},
                            {"name": "u", "type": "uint64"}, {"name": "b", "type": "int8"}]}))
            generate(schema, out)
            payload = struct.pack("<qqQb", -(1 << 63), (1 << 63) - 1, (1 << 64) - 1, -128)
            env = {**os.environ, "PYTHONPATH": str(out)}
            script = ("import wide, sys; x = wide.Wide.decode(sys.stdin.buffer.read()); "
                      "assert x == wide.Wide((-(1 << 63), (1 << 63) - 1), (1 << 64) - 1, -128); "
                      "sys.stdout.buffer.write(x.encode())")
            self.assertEqual(subprocess.check_output([sys.executable, "-c", script], input=payload, env=env), payload)



class TransportTests(unittest.TestCase):
    def test_duplicate_rpc_does_not_repeat_operation(self):
        calls = []
        server = Simulator(9, 7, {10: lambda payload: calls.append(payload) or bytes(reversed(payload))},
                           cache_size=1, cache_seconds=30)
        req = Packet(Kind.REQUEST, 2, 9, 10, 0, 4, b"abc", flags=8)
        self.assertEqual(server.handle(req, 0), server.handle(req, 3))
        self.assertEqual(calls, [b"abc"])
        self.assertIsNone(server.handle(replace(req, sequence=1), 4))
        self.assertIsNotNone(server.handle(replace(req, sequence=1), 32))
        self.assertEqual(calls, [b"abc", b"abc"])

    def test_udp_rpc_retries_and_ignores_unrelated_responses(self):
        errors = []
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.bind(("127.0.0.1", 0))
            sock.settimeout(2)
            def respond():
                try:
                    received, addr = sock.recvfrom(2048)
                    repeated, source = sock.recvfrom(2048)
                    self.assertEqual((received, addr), (repeated, source))
                    reply = subprocess.check_output([PEER, "reply"], input=received)
                    sock.sendto(encode(replace(decode(reply), port=8)), addr)
                    sock.sendto(reply, addr)
                except Exception as exc:
                    errors.append(exc)
            worker = threading.Thread(target=respond)
            worker.start()
            try:
                with Client(sock.getsockname(), node=2, session=5) as peer:
                    self.assertEqual(peer.request(9, 10, b"abc", timeout=0.10, retries=2), b"abc")
            finally:
                worker.join(timeout=3)
            self.assertFalse(worker.is_alive())
            self.assertEqual(errors, [])

    def test_stream_block_and_reliable_event(self):
        observed = []
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.bind(("127.0.0.1", 0))
            sock.settimeout(2)
            def receive():
                for _ in range(2):
                    raw, address = sock.recvfrom(2048)
                    packet = decode(raw)
                    observed.append(packet)
                    reference = Extension(0x81, struct.pack("<IH", packet.session, packet.sequence))
                    receipt = Packet(Kind.ACK, 9, 2, packet.port, 2, 9, extensions=(reference,))
                    sock.sendto(encode(receipt), address)
            worker = threading.Thread(target=receive)
            worker.start()
            try:
                with Client(sock.getsockname(), node=2, session=8) as client:
                    client.write_block(9, 4, 65536, b"data")
                    client.send_reliable(9, 7, b"event", kind=Kind.EVENT)
            finally:
                worker.join(timeout=3)
            self.assertEqual([(packet.type, packet.flags, packet.payload) for packet in observed],
                             [(Kind.STREAM, 8, struct.pack("<I", 65536) + b"data"), (Kind.EVENT, 8, b"event")])

    def test_monitor_and_ros_mapping(self):
        monitor = Monitor(2)
        self.assertEqual(monitor.observe(VECTOR)["port"], SAMPLE.port)
        self.assertIsNone(monitor.observe(b"broken"))
        self.assertEqual((monitor.packets, monitor.invalid), (1, 1))
        binding = TopicBinding(local=9, remote=2, port=SAMPLE.port)
        self.assertEqual(binding.inbound(SAMPLE), SAMPLE.payload)
        self.assertIsNone(binding.inbound(replace(SAMPLE, port=2)))
        self.assertIsNone(binding.inbound(replace(SAMPLE, flags=8)))
        outgoing = binding.outbound(b"abc", session=77, sequence=7)
        self.assertEqual((outgoing.source, outgoing.destination, outgoing.type), (9, 2, Kind.EVENT))

    def test_live_cli_and_heartbeat_period(self):
        env = {**os.environ, "PYTHONPATH": str(ROOT / "tools")}
        command = [sys.executable, "-m", "xlink"]
        with subprocess.Popen([*command, "simulate", "--listen", "127.0.0.1:0", "--node", "9",
                               "--port", "8", "--count", "1"], stdout=subprocess.PIPE,
                              text=True, env=env) as proc:
            try:
                host, port = json.loads(proc.stdout.readline())["listening"][:2]
                text = subprocess.check_output([*command, "rpc", "--node", "2", "--destination", "9",
                    "--port", "8", "--peer", f"{host}:{port}", "--hex", "de00ad"], env=env, text=True, timeout=6)
                self.assertEqual(text.strip(), "de00ad")
                self.assertEqual(proc.wait(timeout=3), 0)
            finally:
                if proc.poll() is None:
                    proc.kill()
        info = bytearray(36)
        info[34] = 1
        struct.pack_into("<I", info, 30, 1000)
        monitor = Monitor()
        event = Packet(Kind.EVENT, 2, 9, 2, 4, 3, bytes(info))
        monitor.observe(encode(event), now=1)
        monitor.observe(encode(replace(event, port=3, payload=struct.pack("<IBB", 50, 2, 1))), now=2)
        for now, status in ((3, "online"), (4, "suspect"), (5, "offline")):
            item = monitor.summary(now=now)["recent_sources"][2]
            self.assertEqual((item["presence"], item["application_state"], item["health"]), (status, 2, 1))


if __name__ == "__main__":
    args = argparse.ArgumentParser(add_help=False)
    args.add_argument("--peer", required=True)
    args.add_argument("--cc", default=shutil.which("cc"))
    opts, rest = args.parse_known_args()
    PEER, CC = opts.peer, opts.cc
    unittest.main(argv=[sys.argv[0], *rest])
