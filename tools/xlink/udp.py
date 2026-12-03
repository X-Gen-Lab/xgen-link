"""Bounded, synchronous UDP client and deterministic request/reply simulator."""

from collections import OrderedDict
from dataclasses import dataclass
import math
import secrets
import socket
import struct
import time

from .wire import (EXT_REFERENCE, REFERENCE, RELIABLE, SECURE, Extension, Kind, Packet,
                   WireError, decode, encode)

DEFAULT_PORT = 45891
UDP_LIMIT = 65507


class RemoteError(Exception):
    """The remote service returned an error status."""
    def __init__(self, status):
        self.status = status
        super().__init__(f"remote status {status}")


def _unicast(node):
    if type(node) is not int or not 1 <= node <= 0x7fff:
        raise ValueError("unicast node must be in the range 1..32767")
    return node


class Sequence:
    """One source scope. Rotate the session before using another 16-bit cycle."""
    def __init__(self, session):
        if session is None:
            session = secrets.randbelow(0xffffffff) + 1
        if type(session) is not int or not 0 < session <= 0xffffffff:
            raise ValueError("session must be in the range 1..4294967295")
        self.session = session
        self.next = 0

    def take(self):
        if self.next > 65535:
            raise OverflowError("sequence exhausted, select a new source session")
        value = self.next
        self.next += 1
        return value


def datagram(packet, mtu):
    data = encode(packet)
    if len(data) > mtu:
        raise ValueError(f"encoded packet length {len(data)} exceeds MTU {mtu}")
    return data


def _validate_mtu(mtu):
    if type(mtu) is not int or not 22 <= mtu <= UDP_LIMIT:
        raise ValueError(f"UDP packet MTU must be in the range 22..{UDP_LIMIT}")
    return mtu


class Client:
    """Single-owner UDP client with an optional explicitly provisioned secure peer."""
    def __init__(self, peer, node, *, session=None, mtu=1200, security=None):
        self.node = _unicast(node)
        self.security = security
        if security and (node != security.node or session not in (None, security.session)):
            raise ValueError("node or session conflicts with security association")
        self.sequence = Sequence(security.session if security else session)
        self.mtu = _validate_mtu(mtu)
        family, mode, proto, _, address = socket.getaddrinfo(
            peer[0], peer[1], type=socket.SOCK_DGRAM)[0]
        self.socket = socket.socket(family, mode, proto)
        try:
            self.socket.connect(address)
        except BaseException:
            self.socket.close()
            raise

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def close(self):
        self.socket.close()

    @property
    def max_request_payload(self):
        return self.mtu - 22 - (30 if self.security else 0)

    def _sequence(self):
        return self.security.next_sequence() if self.security else self.sequence.take()

    def _encode(self, packet):
        if self.security:
            packet = self.security.seal(packet)
        return datagram(packet, self.mtu)

    def send(self, destination, port, payload, *, kind=Kind.DATA, priority=4):
        if kind not in (Kind.DATA, Kind.EVENT):
            raise ValueError("send accepts DATA and EVENT")
        packet = Packet(kind, self.node, destination, port, self._sequence(),
                        self.sequence.session, payload, priority)
        self.socket.send(self._encode(packet))

    def request(self, destination, port, payload, *, timeout=0.5, retries=2):
        """Retry one RPC identity until its correlated application result arrives."""
        return self._exchange(Kind.REQUEST, destination, port, payload, 4, timeout, retries)

    def send_reliable(self, destination, port, payload, *, kind=Kind.DATA, priority=4,
                      timeout=0.5, retries=2):
        """Return after the destination accepts one DATA or a published EVENT."""
        if kind not in (Kind.DATA, Kind.EVENT):
            raise ValueError("reliable send accepts DATA and EVENT")
        self._exchange(kind, destination, port, payload, priority, timeout, retries)

    def write_block(self, destination, port, offset, data, *, priority=6, timeout=0.5, retries=2):
        """Send one STREAM block and wait for its protocol acknowledgement."""
        if type(offset) is not int or not 0 <= offset <= 0xffffffff or not data:
            raise ValueError("a stream block needs a uint32 offset and at least one data byte")
        self._exchange(Kind.STREAM, destination, port, struct.pack("<I", offset) + data,
                       priority, timeout, retries)

    def _exchange(self, kind, destination, port, payload, priority, timeout, retries):
        if not math.isfinite(timeout) or timeout <= 0 or type(retries) is not int or retries < 0:
            raise ValueError("timeout must be positive and retries must be nonnegative")
        expected = Kind.RESPONSE if kind == Kind.REQUEST else Kind.ACK
        request = Packet(kind, self.node, _unicast(destination), port, self._sequence(),
                         self.sequence.session, payload, priority, flags=RELIABLE)
        for _ in range(retries + 1):
            self.socket.send(self._encode(request))
            deadline = time.monotonic() + timeout
            while True:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    break
                self.socket.settimeout(remaining)
                try:
                    reply = decode(self.socket.recv(self.mtu + 1), max_size=self.mtu)
                    if self.security:
                        reply = self.security.open(reply)
                except socket.timeout:
                    break
                except WireError:
                    continue
                if (reply.type != expected or reply.flags != (SECURE if self.security else 0) or
                        (reply.source, reply.destination, reply.port) != (destination, self.node, port) or
                        reply.reference != (request.session, request.sequence)):
                    continue
                status = [e.value for e in reply.extensions if e.type == 1]
                if status:
                    if expected != Kind.RESPONSE or len(status) != 1 or len(status[0]) != 1 or status[0][0] > 12:
                        continue
                    if status[0][0]:
                        if reply.payload:
                            continue
                        raise RemoteError(status[0][0])
                return reply.payload
        raise TimeoutError(f"{kind.name} to node {destination}, port {port} timed out")


@dataclass(slots=True)
class _Result:
    expires: float
    reply: Packet


class Simulator:
    """Single-owner RPC node with a bounded result cache for the retry horizon."""
    def __init__(self, node, session, handlers, *, cache_size=16, cache_seconds=10, mtu=1200):
        self.node = _unicast(node)
        self.sequence = Sequence(session)
        if type(cache_size) is not int or cache_size < 1 or not math.isfinite(cache_seconds) or cache_seconds <= 0:
            raise ValueError("cache capacity and lifetime must be positive")
        self.mtu = _validate_mtu(mtu)
        self.handlers = dict(handlers)
        self.cache_size = cache_size
        self.cache_seconds = cache_seconds
        self._results = OrderedDict()

    def handle(self, request, now):
        """Return a cached or freshly accepted RPC response; None requests a retry."""
        if (request.destination != self.node or request.type != Kind.REQUEST or
                request.flags != RELIABLE):
            return None
        while self._results and next(iter(self._results.values())).expires <= now:
            self._results.popitem(last=False)
        key = (request.source, request.session, request.sequence)
        if key in self._results:
            cached = self._results[key].reply
            return cached if cached.port == request.port else None
        if len(self._results) == self.cache_size:
            return None
        handler = self.handlers.get(request.port)
        extensions = (Extension(EXT_REFERENCE, REFERENCE.pack(request.session, request.sequence)),)
        if self.mtu < 33:
            return None
        seq = self.sequence.take()
        try:
            if handler is None:
                raise RemoteError(4)  # XLINK_NOT_FOUND
            payload = handler(request.payload)
            if not isinstance(payload, bytes) or len(payload) > self.mtu - 30:
                raise RemoteError(2)  # XLINK_NO_SPACE
        except RemoteError as exc:
            if type(exc.status) is not int or not 1 <= exc.status <= 12:
                raise ValueError("invalid terminal service status") from exc
            extensions += (Extension(1, bytes((exc.status,))),)
            payload = b""
        reply = Packet(Kind.RESPONSE, self.node, request.source, request.port, seq,
                       self.sequence.session, payload, request.priority, extensions=extensions)
        self._results[key] = _Result(now + self.cache_seconds, reply)
        return reply

    def serve_once(self, sock):
        raw, peer = sock.recvfrom(self.mtu + 1)
        try:
            request = decode(raw, max_size=self.mtu)
        except WireError:
            return False
        reply = self.handle(request, time.monotonic())
        if reply is None:
            return False
        sock.sendto(datagram(reply, self.mtu), peer)
        return True
