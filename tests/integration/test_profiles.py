"""Exchange RPCs between separately linked Full and Tiny SDK processes."""

import argparse
from contextlib import AbstractContextManager
from dataclasses import dataclass
from pathlib import Path
import queue
import subprocess
import threading
import unittest


@dataclass
class State:
    status: int
    calls: int
    completed: int
    value: int
    completion_status: int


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
            if ready != ["READY", profile, role, str(int(profile == "full"))]:
                raise RuntimeError(f"unexpected SDK identity {ready}")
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
            line = self.lines.get(timeout=4)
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
            if fields and fields[0] == "S" and len(fields) == 6:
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


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--full-peer", type=Path, required=True)
    parser.add_argument("--tiny-peer", type=Path, required=True)
    args = parser.parse_args()
    exchange(args.full_peer, args.tiny_peer, "full", "tiny")
    exchange(args.tiny_peer, args.full_peer, "tiny", "full")
