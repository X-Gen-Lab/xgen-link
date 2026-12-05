"""M1 directional record experiment for one statically admitted Canonical flow."""

from dataclasses import dataclass, field
import struct

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305

from check_encoding import Rejected, crc32c, extensions


CLEAR, HOP, END = 0xa1, 0xd1, 0xd2
RECORD_LIMIT = 128
SECURITY_HEADER = struct.Struct("<BIQ")
TAG_BYTES = 16
U64_MAX = (1 << 64) - 1


class Invalid(ValueError):
    """A protection, recovery or representation precondition failed."""


@dataclass(frozen=True)
class Association:
    """A statically bound sending direction. The identifier indexes local configuration."""

    scope: int
    number: int
    key: bytes
    prefix: int

    def __post_init__(self):
        if self.scope not in (HOP, END) or not 0 <= self.number < 1 << 32:
            raise Invalid("unknown scope or association")
        if len(self.key) != 32 or not 0 <= self.prefix < 1 << 32:
            raise Invalid("invalid ChaCha20-Poly1305 key or nonce prefix")


def envelope(hops, body):
    if not 0 <= hops <= 255 or not 1 <= len(body) <= RECORD_LIMIT - 5:
        raise Invalid("hop envelope capacity")
    raw = bytes([hops]) + body
    return raw + struct.pack("<I", crc32c(raw))


def split(raw):
    if not 6 <= len(raw) <= RECORD_LIMIT:
        raise Invalid("hop envelope length")
    data = raw[:-4]
    if crc32c(data) != int.from_bytes(raw[-4:], "little"):
        raise Invalid("hop envelope integrity")
    return data[0], data[1:]


def header_end(pdu, trailer):
    # Neither a public length nor a security counter can increase the input cap.
    if len(pdu) < 20 + trailer or pdu[0] != CLEAR:
        raise Invalid("SAMPLE record required")
    end = pdu[3]
    if not 16 <= end <= len(pdu) - 4 - trailer:
        raise Invalid("canonical header length")
    if int.from_bytes(pdu[4:6], "little") != len(pdu) - end - 4 - trailer:
        raise Invalid("canonical payload length")
    return end


def source_time(pdu):
    """Return the epoch and source reading required by this statically timed flow."""
    end = header_end(pdu, 0)
    offset = 16
    stamp = None
    while offset < end:
        if end - offset < 2:
            raise Invalid("truncated time metadata")
        tag, n = pdu[offset:offset + 2]
        offset += 2
        if n > end - offset:
            raise Invalid("invalid time metadata length")
        if tag == 5:
            if n != 12 or stamp is not None:
                raise Invalid("ambiguous source time")
            stamp = struct.unpack_from("<IQ", pdu, offset)
        offset += n
    if stamp is None or stamp[0] == 0:
        raise Invalid("unavailable source epoch or stamp")
    return stamp


def aad(sa, descriptor, header, hops):
    mutable = bytes([hops]) if sa.scope == HOP else b""
    return descriptor + header + mutable


def seal(pdu, hops, sa, counter):
    """Encrypt with an already burned counter. Public fixtures also use exact counters."""
    if not 0 <= hops <= 255 or not 0 <= counter < U64_MAX:
        raise Invalid("out-of-domain hop budget or counter")
    if len(pdu) + SECURITY_HEADER.size + TAG_BYTES + 5 > RECORD_LIMIT:
        raise Invalid("protected record capacity")
    pos = header_end(pdu, 0)
    descriptor = SECURITY_HEADER.pack(sa.scope, sa.number, counter)
    nonce = struct.pack("<IQ", sa.prefix, counter)
    header = pdu[:pos]
    cipher_and_tag = ChaCha20Poly1305(sa.key).encrypt(nonce, pdu[pos:], aad(sa, descriptor, header, hops))
    return envelope(hops, descriptor + header + cipher_and_tag)


def route_end(raw):
    hops, body = split(raw)
    if hops == 0 or len(body) < SECURITY_HEADER.size or body[0] != END:
        raise Invalid("unroutable endpoint envelope")
    record = body[SECURITY_HEADER.size:]
    pos = header_end(record, TAG_BYTES)
    if record[1] or record[2] > 3 or not all(struct.unpack_from("<5H", record, 6)):
        raise Invalid("unroutable fixed header")
    try:
        extensions(record[16:pos], transit=True)
    except Rejected as exc:
        raise Invalid("unroutable extension boundaries") from exc
    return envelope(hops - 1, body)


@dataclass
class ReplayWindow:
    """Receive state for a single authenticated direction. No trusted floor keeps ingress closed."""

    association: Association
    floor: int | None
    width: int = 8
    high: int | None = field(default=None, init=False)
    seen: int = field(default=0, init=False)

    def __post_init__(self):
        if self.floor is not None and not 0 <= self.floor <= U64_MAX:
            raise Invalid("invalid authenticated counter floor")
        if not 1 <= self.width <= 64:
            raise Invalid("unavailable replay capacity")

    def consume(self, counter):
        if self.floor is None or not self.floor <= counter < U64_MAX:
            raise Invalid("counter outside active floor")
        if self.high is None or counter > self.high:
            delta = self.width if self.high is None else counter - self.high
            shifted = 0 if delta >= self.width else self.seen << delta
            self.seen = (shifted | 1) & ((1 << self.width) - 1)
            self.high = counter
            return
        age = self.high - counter
        if age >= self.width or self.seen & (1 << age):
            raise Invalid("counter retired or already consumed")
        self.seen |= 1 << age


def open_record(raw, required, validate, sa=None, window=None, trusted=False):
    """Return verified bytes for dispatch. validate only inspects fields and cannot publish or mutate state."""
    hops, body = split(raw)
    if body[0] != required:
        raise Invalid("record does not provide this protection scope")
    if required == CLEAR:
        if not trusted:
            raise Invalid("untrusted cleartext link")
        validate(body)
        return body
    if sa is None or sa.scope != required or window is None or window.floor is None:
        raise Invalid("unavailable directional association or recovery state")
    owner = window.association
    if (owner.scope, owner.key, owner.prefix) != (sa.scope, sa.key, sa.prefix):
        raise Invalid("replay window belongs to another direction")
    if len(body) < SECURITY_HEADER.size:
        raise Invalid("incomplete security descriptor")
    _, number, counter = SECURITY_HEADER.unpack_from(body)
    if number != sa.number:
        raise Invalid("unknown association")
    record = body[SECURITY_HEADER.size:]
    pos = header_end(record, TAG_BYTES)
    descriptor = body[:SECURITY_HEADER.size]
    header = record[:pos]
    cipher = ChaCha20Poly1305(sa.key)
    try:
        tail = cipher.decrypt(struct.pack("<IQ", sa.prefix, counter), record[pos:],
                              aad(sa, descriptor, header, hops))
    except InvalidTag as exc:
        raise Invalid("authentication failed") from exc
    pdu = header + tail
    validate(pdu)  # Authenticated source, destination, schema and both generations.
    window.consume(counter)
    return pdu


@dataclass
class LeaseStore:
    """Atomic, non-rollback durable upper bound for one actual key and nonce prefix."""

    key: bytes
    prefix: int
    limit: int = 0
    writes: int = 0
    healthy: bool = True

    def reserve(self, length, fault):
        start = self.limit
        if not self.healthy or length <= 0 or not 0 <= start <= U64_MAX - length:
            raise Invalid("trusted durable interval unavailable")
        if fault == "before":
            raise Invalid("power cut before commit")
        self.limit += length
        self.writes += 1
        if fault == "after":
            raise Invalid("power cut after commit, before first use")
        return start, self.limit


class Issuer:
    """One executor owns the volatile lease. Restart discards the unused tail."""

    def __init__(self, store, length):
        if not 0 < length <= U64_MAX:
            raise Invalid("invalid lease size")
        self.store = store
        self.length = length
        self.next = 0
        self.limit = 0

    def take(self, sa, fault=None):
        if not self.store.healthy or (sa.key, sa.prefix) != (self.store.key, self.store.prefix):
            raise Invalid("unknown or unusable nonce domain")
        if self.next == self.limit:
            self.next, self.limit = self.store.reserve(self.length, fault)
        counter = self.next
        self.next += 1
        return counter

    def send(self, pdu, hops, sa):
        return seal(pdu, hops, sa, self.take(sa))
