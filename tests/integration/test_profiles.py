"""Exchange RPCs between separately linked Full and Tiny SDK processes."""

import argparse
from contextlib import AbstractContextManager
from dataclasses import dataclass
from pathlib import Path
import queue
import subprocess
import sys
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from xlink.wire import Kind, decode

OK, BUSY, NOT_FOUND, DENIED, EXHAUSTED = 0, 3, 4, 8, 11


@dataclass
class State:
    status: int
    calls: int
    completed: int
    value: int
    completion_status: int
    remaining: int
    acknowledged: int
    telemetry: int
    heartbeats: int
    local_samples: int


class Peer(AbstractContextManager):
    def __init__(self, binary, role, profile):
        self.process = subprocess.Popen(
            [str(binary), role], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            text=True, bufsize=1,
        )
        self.lines = queue.Queue()
        self.reader = threading.Thread(target=self._collect, daemon=True)
        self.reader.start()
        try:
            ready = self.line().split()
            if len(ready) != 5 or ready[:4] != ["READY", profile, role, str(int(profile == "full"))]:
                raise RuntimeError(f"unexpected SDK identity {ready}")
            self.session = int(ready[4])
        except BaseException:
            self._close()
            raise

    def _collect(self):
        try:
            for line in self.process.stdout:
                self.lines.put(line.rstrip("\r\n"))
        finally:
            self.lines.put(None)

    def line(self):
        try:
            line = self.lines.get(timeout=15)
        except queue.Empty as exc:
            raise TimeoutError("profile peer failed to respond") from exc
        if line is None:
            raise RuntimeError(f"profile peer exited with {self.process.poll()}")
        return line

    def step(self, command):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()
        packets = []
        while True:
            fields = self.line().split()
            if fields and fields[0] == "S" and len(fields) == 1 + len(State.__annotations__):
                return packets, State(*map(int, fields[1:]))
            if len(fields) != 2 or fields[0] != "F":
                raise RuntimeError(f"invalid peer response {fields}")
            packets.append(bytes.fromhex(fields[1]))

    def receive(self, now, frame):
        return self.step(f"R {now} {frame.hex()}")

    def _close(self):
        self.process.kill()
        self.process.wait(timeout=2)
        self.reader.join(timeout=2)
        self.process.stdin.close()
        self.process.stdout.close()

    def __exit__(self, exc_type, *_):
        try:
            if exc_type is None:
                self.process.stdin.write("Q\n")
                self.process.stdin.flush()
                if self.process.wait(timeout=2) != 0:
                    raise RuntimeError("profile peer failed to shut down")
        finally:
            self._close()


def exchange(client_path, server_path, client_name, server_name):
    check = unittest.TestCase()
    with Peer(client_path, "client", client_name) as client, Peer(server_path, "server", server_name) as server:
        requests, cs = client.step("S 4294967288")
        check.assertEqual((len(requests), cs.status, cs.completed), (1, 0, 0))
        original, first = server.receive(4294967289, requests[0])
        check.assertEqual((len(original), first.status, first.calls), (1, 0, 1))

        # Discard the server response and advance the caller clock through wrap.
        early, waiting = client.step("T 7")
        check.assertEqual((early, waiting.status, waiting.completed), ([], 0, 0))
        retry, waiting = client.step("T 13")
        check.assertEqual((retry, waiting.status, waiting.completed), (requests, 0, 0))
        repeated, again = server.receive(14, retry[0])
        check.assertEqual((repeated, again.calls, again.status), (original, 1, 0))
        packets, done = client.receive(15, repeated[0])
        check.assertEqual((packets, done.completed, done.value, done.completion_status), ([], 1, 1, 0))

        # A late duplicate response cannot settle the transaction twice.
        packets, duplicate = client.receive(16, original[0])
        check.assertEqual((packets, duplicate.completed, duplicate.value), ([], 1, 1))
        second, cs = client.step("S 17")
        check.assertEqual((len(second), cs.status), (1, 0))
        check.assertNotEqual(second, requests)
        reply, ss = server.receive(18, second[0])
        check.assertEqual((len(reply), ss.calls, ss.status), (1, 2, 0))
        packets, done = client.receive(19, reply[0])
        check.assertEqual((packets, done.status, done.completed, done.value,
                           done.completion_status), ([], 0, 2, 2, 0))
        print(f"{client_name} requester <-> {server_name} responder: 2 calls, "
              "1 retransmission, 1 duplicate response, 2 completions")


def quiet(result, status=OK):
    frames, state = result
    if frames or state.status != status:
        raise AssertionError(f"expected no frames and status {status}, got {result!r}")
    return state


def frame(result, kind, session, sequence):
    frames, state = result
    if len(frames) != 1 or state.status != OK:
        raise AssertionError(f"expected one {kind.name} and status OK, got {result!r}")
    packet = decode(frames[0])
    if (packet.type, packet.session, packet.sequence) != (kind, session, sequence):
        raise AssertionError(f"unexpected wire identity {packet!r}")
    return frames[0], state


def rollovers(client_path, server_path, client_name, server_name):
    check = unittest.TestCase()
    with Peer(client_path, "client", client_name) as client, Peer(server_path, "server", server_name) as server:
        stale_requests, stale_responses, stale_samples = (), (), ()
        calls = retries = rejected = 0
        for generation in range(3):
            now = 1000 * (1 + generation)
            for endpoint, remote in ((client, server), (server, client)):
                state = quiet(endpoint.step(f"B {now} {remote.session}"))
                check.assertEqual(state.remaining, 65536)

            # Reuse sequence 0 and the same addresses and port after each rotation.
            first, cs = frame(client.step(f"S {now}"), Kind.REQUEST, client.session, 0)
            for old in stale_requests:
                ss = quiet(server.receive(now + 1, old), DENIED)
                check.assertEqual((ss.calls, ss.remaining), (calls, 65536))
                rejected += 1
            for old in stale_responses:
                cs = quiet(client.receive(now + 1, old), NOT_FOUND)
                check.assertEqual((cs.completed, cs.remaining), (calls, 65535))
                rejected += 1
            for endpoint, old, accepted in stale_samples:
                check.assertEqual(quiet(endpoint.receive(now + 1, old), DENIED).telemetry, accepted)
                rejected += 1
            first_reply, ss = frame(server.receive(now + 2, first), Kind.RESPONSE, server.session, 0)
            calls += 1
            cs = quiet(client.receive(now + 3, first_reply))
            check.assertEqual(decode(first_reply).reference, (client.session, 0))
            check.assertEqual((ss.calls, ss.remaining), (calls, 65535))
            check.assertEqual((cs.completed, cs.value, cs.completion_status), (calls, calls, OK))
            if generation == 2:
                break

            # A local endpoint consumes the prefix. Exercise the final three
            # real identities over the link in each direction.
            for endpoint in (client, server):
                state = quiet(endpoint.step(f"F {now + 4} 65532"))
                check.assertEqual((state.remaining, state.local_samples),
                                  (3, (generation + 1) * 65532))
            c_sample, cs = frame(client.step(f"D {now + 5}"), Kind.DATA, client.session, 65533)
            ss = quiet(server.receive(now + 6, c_sample))
            s_sample, ss = frame(server.step(f"D {now + 7}"), Kind.DATA, server.session, 65533)
            cs = quiet(client.receive(now + 8, s_sample))
            check.assertEqual((cs.remaining, ss.remaining, cs.telemetry, ss.telemetry),
                              (2, 2, generation + 1, 2 * generation + 1))

            reliable, cs = frame(client.step(f"K {now + 9}"), Kind.DATA, client.session, 65534)
            ack, ss = frame(server.receive(now + 10, reliable), Kind.ACK, server.session, 65534)
            cs = quiet(client.receive(now + 11, ack))
            check.assertEqual(decode(ack).reference, (client.session, 65534))
            check.assertEqual((cs.remaining, ss.remaining, cs.acknowledged, cs.completion_status),
                              (1, 1, generation + 1, OK))
            check.assertEqual(ss.telemetry, 2 * (generation + 1))

            request, cs = frame(client.step(f"S {now + 12}"), Kind.REQUEST, client.session, 65535)
            lost, ss = frame(server.receive(now + 13, request), Kind.RESPONSE, server.session, 65535)
            calls += 1
            check.assertEqual((cs.remaining, ss.remaining, ss.calls), (0, 0, calls))
            # The responder's first reply is lost. A new binding must wait for the pending caller.
            quiet(client.step(f"B {now + 14} {server.session + 1}"), BUSY)
            for endpoint in (client, server):
                check.assertEqual(quiet(endpoint.step(f"D {now + 15}"), EXHAUSTED).remaining, 0)
            check.assertEqual(quiet(client.step(f"T {now + 31}")).completed, calls - 1)
            retry, cs = frame(client.step(f"T {now + 32}"), Kind.REQUEST, client.session, 65535)
            replay, ss = frame(server.receive(now + 33, retry), Kind.RESPONSE, server.session, 65535)
            retries += 1
            check.assertEqual((retry, replay), (request, lost))
            check.assertEqual(decode(replay).reference, (client.session, 65535))
            cs = quiet(client.receive(now + 34, replay))
            check.assertEqual((ss.calls, cs.completed, cs.value, cs.completion_status),
                              (calls, calls, calls, OK))
            check.assertEqual((cs.remaining, ss.remaining), (0, 0))
            check.assertEqual(quiet(client.receive(now + 35, lost), NOT_FOUND).completed, calls)
            stale_requests, stale_responses = (first, request), (first_reply, replay)
            stale_samples = ((client, s_sample, cs.telemetry), (server, c_sample, ss.telemetry))

            for endpoint in (client, server):
                # One sibling packet stays queued across removal. A second is
                # submitted while the primary is absent. Its identity advances.
                queued = quiet(endpoint.step(f"H {now + 36}"))
                check.assertEqual(queued.heartbeats, 2 * generation)
                down = quiet(endpoint.step(f"X {now + 37}"))
                check.assertEqual((down.remaining, down.heartbeats), (0xffffffff, 2 * generation + 1))
                queued = quiet(endpoint.step(f"H {now + 38}"))
                check.assertEqual(queued.heartbeats, 2 * generation + 1)
                active = quiet(endpoint.step(f"T {now + 39}"))
                check.assertEqual(active.heartbeats, 2 * generation + 2)
                endpoint.session += 1
                attached = quiet(endpoint.step(f"A {now + 40} {endpoint.session}"))
                check.assertEqual(attached.remaining, 65536)
        check.assertEqual((calls, retries, rejected, cs.acknowledged, cs.heartbeats, ss.heartbeats),
                          (5, 2, 12, 2, 4, 4))
        print(f"{client_name} requester <-> {server_name} responder: 2 session boundaries, "
              f"{cs.local_samples} local samples per peer, {cs.telemetry + ss.telemetry} remote samples, "
              f"{cs.acknowledged} ACKs, {ss.calls} RPC calls, {cs.completed} RPC completions, "
              f"{retries} lost replies replayed, {rejected} old packets rejected, "
              f"{cs.heartbeats} sibling deliveries per peer")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--full-peer", type=Path, required=True)
    parser.add_argument("--tiny-peer", type=Path, required=True)
    args = parser.parse_args()
    for client, server, client_name, server_name in (
        (args.full_peer, args.tiny_peer, "full", "tiny"),
        (args.tiny_peer, args.full_peer, "tiny", "full"),
    ):
        exchange(client, server, client_name, server_name)
        rollovers(client, server, client_name, server_name)
