"""Provisioned ChaCha20-Poly1305 peer with crash-safe counters for host clients."""

from contextlib import contextmanager
from dataclasses import replace
import hashlib
import json
from pathlib import Path
import sqlite3
import struct

from .wire import EXT_SECURITY, SECURE, Extension, WireError, canonical_header

_DOMAIN = struct.Struct("<IQ")
_MAX_COUNTER = (1 << 64) - 1


class SecurePeer:
    """One directional association. Persist nonce, replay and transaction state in SQLite."""
    def __init__(self, association, state):
        try:
            from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
            from cryptography.exceptions import InvalidTag
        except ImportError as exc:
            raise RuntimeError("install the xgen-link[security] Python extra") from exc
        association = Path(association)
        config = json.loads(association.read_text(encoding="utf-8"))
        if not isinstance(config, dict) or set(config) != {"node", "session", "remote", "remote_session", "tx", "rx"}:
            raise ValueError("invalid security association fields")
        for name in ("node", "session", "remote", "remote_session"):
            value = config[name]
            maximum = 0x7fff if name in ("node", "remote") else 0xffffffff
            if type(value) is not int or not 1 <= value <= maximum:
                raise ValueError(f"invalid association {name}")
            setattr(self, name, value)
        if self.node == self.remote:
            raise ValueError("local and remote identities must differ")
        for direction in ("tx", "rx"):
            options = config[direction]
            if not isinstance(options, dict) or set(options) != {"key_id", "key_file", "prefix", "floor"}:
                raise ValueError(f"invalid {direction} association fields")
            key_id, prefix, floor = options["key_id"], options["prefix"], options["floor"]
            for value, maximum in ((key_id, 0xffffffff), (prefix, 0xffffffff), (floor, _MAX_COUNTER)):
                if type(value) is not int or not 0 <= value <= maximum:
                    raise ValueError(f"invalid {direction} association counter or identifier")
            with (association.parent / options["key_file"]).open("rb") as file:
                key = file.read(33)
            if len(key) != 32:
                raise ValueError("a ChaCha20-Poly1305 key is exactly 32 raw bytes")
            domain = hashlib.sha256(key + struct.pack("<I", prefix)).hexdigest()
            setattr(self, direction, (ChaCha20Poly1305(key), domain, key_id, prefix, floor))
        if self.tx[1] == self.rx[1]:
            raise ValueError("TX and RX require distinct actual key/nonce domains")
        self._invalid_tag = InvalidTag
        if str(state) in ("", ":memory:"):
            raise ValueError("protected sessions require a persistent state file")
        self._db = sqlite3.connect(state, timeout=5, isolation_level=None)
        try:
            self._db.execute("PRAGMA synchronous=FULL")
            self._db.execute("CREATE TABLE IF NOT EXISTS xlink_counter "
                             "(kind TEXT, domain TEXT, value TEXT, mask TEXT, PRIMARY KEY(kind,domain))")
        except BaseException:
            self._db.close()
            raise

    def close(self):
        self._db.close()

    @contextmanager
    def _transaction(self):
        self._db.execute("BEGIN IMMEDIATE")
        try:
            yield
            self._db.commit()
        except BaseException:
            self._db.rollback()
            raise

    def _get(self, kind, domain, default):
        row = self._db.execute("SELECT value,mask FROM xlink_counter WHERE kind=? AND domain=?",
                               (kind, domain)).fetchone()
        return tuple(map(int, row)) if row else (default, 0)

    def _save(self, kind, domain, value, mask=0):
        self._db.execute("INSERT OR REPLACE INTO xlink_counter VALUES (?,?,?,?)",
                         (kind, domain, str(value), str(mask)))

    def _reserve(self, kind, domain, floor, maximum):
        with self._transaction():
            next_value = max(floor, self._get(kind, domain, floor)[0])
            if next_value > maximum:
                raise OverflowError(f"{kind} exhausted; provision a new scope")
            self._save(kind, domain, next_value + 1)
        return next_value

    def next_sequence(self):
        return self._reserve("transaction", f"{self.node}/{self.session}", 0, 65535)

    def seal(self, packet):
        if ((packet.source, packet.destination, packet.session) != (self.node, self.remote, self.session) or
                packet.flags & SECURE or len(packet.payload) > 65519):
            raise WireError("outgoing packet does not match provisioned scope")
        cipher, domain, key_id, prefix, floor = self.tx
        counter = self._reserve("transmit", domain, floor, _MAX_COUNTER)
        descriptor = Extension(EXT_SECURITY, _DOMAIN.pack(key_id, counter))
        sealed = replace(packet, flags=packet.flags | SECURE,
                         extensions=packet.extensions + (descriptor,), payload=bytes(len(packet.payload) + 16))
        body = cipher.encrypt(_DOMAIN.pack(prefix, counter), packet.payload, canonical_header(sealed))
        return replace(sealed, payload=body)

    def open(self, packet):
        if ((packet.source, packet.destination, packet.session) != (self.remote, self.node, self.remote_session)
                or not packet.flags & SECURE or not packet.extensions or packet.extensions[-1].type != EXT_SECURITY):
            raise WireError("incoming packet does not match protected scope")
        cipher, domain, key_id, prefix, floor = self.rx
        key, counter = _DOMAIN.unpack(packet.extensions[-1].value)
        if key != key_id or counter < floor:
            raise WireError("protected key or counter outside provisioned domain")
        try:
            body = cipher.decrypt(_DOMAIN.pack(prefix, counter), packet.payload, canonical_header(packet))
        except self._invalid_tag as exc:
            raise WireError("authentication failed") from exc
        # Check against the latest committed window even if multiple processes
        # authenticated packets concurrently on this peer's socket group.
        with self._transaction():
            high, seen = self._get("receive", domain, counter)
            if counter > high:
                delta = counter - high
                seen = 0 if delta >= 64 else (seen << delta) & _MAX_COUNTER
                high = counter
            age = high - counter
            if age >= 64 or seen & (1 << age):
                raise WireError("protected counter has already been retired")
            self._save("receive", domain, high, seen | (1 << age))
        return replace(packet, extensions=packet.extensions[:-1], payload=body)
