"""Observe bounded Wire traffic and expose declared heartbeat and correlated RPC times."""

from collections import OrderedDict
from dataclasses import dataclass
import struct
import time

from .wire import MAX_PACKET, SECURE, Kind, WireError, decode


@dataclass(slots=True)
class _Node:
    session: int
    last: float
    packets: int = 0
    heartbeat: float = 0
    period: float = 0
    health: int | None = None
    state: int | None = None
    observed_rpc_ms: float | None = None


class Monitor:
    """Packet counters and per-node observations with configurable bounded history."""
    def __init__(self, node_limit=256, mtu=MAX_PACKET):
        if node_limit < 1 or mtu < 22:
            raise ValueError("node capacity or MTU too small")
        self.node_limit = node_limit
        self.mtu = mtu
        self.packets = 0
        self.invalid = 0
        self.bytes = 0
        self.sources = OrderedDict()
        self._requests = OrderedDict()

    def observe(self, data, *, now=None):
        try:
            packet = decode(data, max_size=self.mtu)
        except WireError:
            self.invalid += 1
            return None
        now = time.monotonic() if now is None else now
        self.packets += 1
        self.bytes += len(data)
        node = self.sources.pop(packet.source, None)
        if node is None or node.session != packet.session:
            node = _Node(packet.session, now)
        node.packets += 1
        node.last = now
        self.sources[packet.source] = node
        if len(self.sources) > self.node_limit:
            self.sources.popitem(last=False)
        if packet.type == Kind.REQUEST:
            key = (packet.source, packet.destination, packet.port, packet.session, packet.sequence)
            self._requests.setdefault(key, now)
            if len(self._requests) > self.node_limit:
                self._requests.popitem(last=False)
        elif packet.type == Kind.RESPONSE:
            key = (packet.destination, packet.source, packet.port, *packet.reference)
            start = self._requests.pop(key, None)
            if start is not None:
                node.observed_rpc_ms = round((now - start) * 1000, 2)
        if packet.type == Kind.EVENT and not packet.flags & SECURE:
            if packet.port == 2 and len(packet.payload) == 36 and packet.payload[34] == 1:
                node.period = struct.unpack_from("<I", packet.payload, 30)[0] / 1000
                node.heartbeat = now
            elif packet.port == 3 and len(packet.payload) == 6:
                _, node.state, node.health = struct.unpack("<IBB", packet.payload)
                node.heartbeat = now
        return {"type": packet.type.name, "source": packet.source, "destination": packet.destination,
                "session": packet.session, "sequence": packet.sequence, "port": packet.port,
                "priority": packet.priority, "hops": packet.hops, "secure": bool(packet.flags & SECURE),
                "payload_bytes": len(packet.payload), "wire_bytes": len(data)}

    def summary(self, *, now=None):
        now = time.monotonic() if now is None else now
        nodes = {}
        for address, node in self.sources.items():
            elapsed = max(0.0, now - node.heartbeat)
            presence = "observed"
            if node.period:
                presence = ("offline" if elapsed >= 3 * node.period else
                            "suspect" if elapsed >= 1.5 * node.period else "online")
            nodes[address] = {"session": node.session, "packets": node.packets, "presence": presence,
                              "last_seen_ms": round(max(0.0, now - node.last) * 1000), "health": node.health,
                              "application_state": node.state, "observed_rpc_ms": node.observed_rpc_ms}
        return {"packets": self.packets, "invalid": self.invalid, "wire_bytes": self.bytes, "recent_sources": nodes}
