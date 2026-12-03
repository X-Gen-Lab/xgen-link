"""Flagship v1 packet codec. A decoded secure payload contains ciphertext and tag."""

from dataclasses import dataclass
from enum import IntEnum
import struct


class Kind(IntEnum):
    DATA = 1
    REQUEST = 2
    RESPONSE = 3
    EVENT = 4
    STREAM = 5
    ACK = 6


class WireError(ValueError):
    """The packet exceeds a limit or fails the v1 wire contract."""


HEADER = struct.Struct("<BBBBHHHHIH")
TRAILER = struct.Struct("<I")
REFERENCE = struct.Struct("<IH")
MAX_PACKET = 255 + 65535 + TRAILER.size
RELIABLE = 0x08
SECURE = 0x10
EXT_REFERENCE = 0x81
EXT_SECURITY = 0x82


def _crc_entry(value):
    for _ in range(8):
        value = (value >> 1) ^ (0x82F63B78 if value & 1 else 0)
    return value


_CRC_TABLE = tuple(_crc_entry(byte) for byte in range(256))


def crc32c(data: bytes) -> int:
    """Return reflected CRC-32C (Castagnoli), initial and final XOR all ones."""
    value = 0xFFFFFFFF
    for byte in data:
        value = _CRC_TABLE[(value ^ byte) & 0xFF] ^ (value >> 8)
    return value ^ 0xFFFFFFFF


@dataclass(frozen=True, slots=True)
class Extension:
    type: int
    value: bytes


@dataclass(frozen=True, slots=True)
class Packet:
    type: Kind
    source: int
    destination: int
    port: int
    sequence: int
    session: int
    payload: bytes = b""
    priority: int = 4
    hops: int = 16
    flags: int = 0
    extensions: tuple[Extension, ...] = ()

    @property
    def reference(self) -> tuple[int, int] | None:
        """Return the original request or message identity in validated feedback."""
        for extension in self.extensions:
            if extension.type == EXT_REFERENCE:
                return REFERENCE.unpack(extension.value)
        return None


def _uint(value, maximum):
    return isinstance(value, int) and not isinstance(value, bool) and 0 <= value <= maximum


def _validate(packet):
    if not _uint(packet.type, 255):
        raise WireError("invalid message kind")
    try:
        kind = Kind(packet.type)
    except (ValueError, TypeError) as exc:
        raise WireError("unsupported message kind") from exc
    if not all(_uint(value, maximum) for value, maximum in (
        (packet.source, 0x7fff), (packet.destination, 0xffff), (packet.port, 0xffff),
        (packet.sequence, 0xffff), (packet.session, 0xffffffff), (packet.hops, 255),
        (packet.priority, 7), (packet.flags, 255),
    )) or packet.source == 0 or packet.destination == 0 or packet.flags & ~(RELIABLE | SECURE):
        raise WireError("address, sequence, flags or priority outside wire range")
    if packet.destination >= 0x8000 and (kind not in (Kind.DATA, Kind.EVENT) or packet.flags):
        raise WireError("group delivery requires a best-effort plaintext DATA or EVENT")
    if not isinstance(packet.payload, bytes) or len(packet.payload) > 65535:
        raise WireError("payload must be bytes of length 0..65535")
    if not isinstance(packet.extensions, tuple):
        raise WireError("extensions must be an immutable tuple")
    ref_count = 0
    security_count = 0
    header_len = HEADER.size
    for index, ext in enumerate(packet.extensions):
        if (not isinstance(ext, Extension) or not _uint(ext.type, 255) or ext.type == 0 or
                not isinstance(ext.value, bytes) or len(ext.value) > 255):
            raise WireError("invalid extension type or length")
        header_len += 2 + len(ext.value)
        if ext.type == EXT_REFERENCE:
            if len(ext.value) != REFERENCE.size:
                raise WireError("invalid transaction reference length")
            ref_count += 1
        elif ext.type == EXT_SECURITY:
            if len(ext.value) != 12 or index + 1 != len(packet.extensions):
                raise WireError("invalid or misplaced security extension")
            security_count += 1
        elif ext.type >= 0x80:
            raise WireError("unknown mandatory extension")
    if header_len > 255 or ref_count != int(kind in (Kind.ACK, Kind.RESPONSE)):
        raise WireError("invalid header or transaction reference count")
    secure = bool(packet.flags & SECURE)
    if secure != bool(security_count) or (secure and len(packet.payload) < 16):
        raise WireError("invalid security descriptor or tag length")
    if kind == Kind.ACK and (packet.flags & RELIABLE or len(packet.payload) != (16 if secure else 0)):
        raise WireError("invalid ACK flags or payload length")
    return header_len


def canonical_header(packet: Packet) -> bytes:
    """Build AEAD associated data with the transmitted payload length and zero hop."""
    header_len = _validate(packet)
    header = bytearray(HEADER.pack(0x10 | packet.type, packet.flags | packet.priority, 0, header_len,
                                    packet.source, packet.destination, packet.port, packet.sequence,
                                    packet.session, len(packet.payload)))
    for ext in packet.extensions:
        header.extend((ext.type, len(ext.value)))
        header.extend(ext.value)
    return bytes(header)


def encode(packet: Packet) -> bytes:
    """Encode a complete packet, including its canonical CRC-32C."""
    body = bytearray(canonical_header(packet))
    body.extend(packet.payload)
    body.extend(TRAILER.pack(crc32c(body)))
    body[2] = packet.hops
    return bytes(body)


def decode(raw: bytes, *, max_size: int = MAX_PACKET) -> Packet:
    """Validate an entire datagram and return an immutable packet with owned bytes."""
    if len(raw) < HEADER.size + TRAILER.size or len(raw) > min(max_size, MAX_PACKET):
        raise WireError("packet length outside limits")
    version_type, flags, hops, hlen, src, dst, port, seq, sess, plen = HEADER.unpack_from(raw)
    if version_type >> 4 != 1 or hlen < HEADER.size or hlen + plen + TRAILER.size != len(raw):
        raise WireError("invalid version or frame boundary")
    body = bytearray(raw[:-TRAILER.size])
    body[2] = 0
    if crc32c(body) != TRAILER.unpack_from(raw, len(body))[0]:
        raise WireError("CRC-32C mismatch")
    try:
        kind = Kind(version_type & 15)
    except ValueError as exc:
        raise WireError("unsupported message kind") from exc
    pos = HEADER.size
    extensions = []
    while pos < hlen:
        if hlen - pos < 2:
            raise WireError("incomplete extension header")
        key, length = raw[pos:pos + 2]
        pos += 2
        if length > hlen - pos:
            raise WireError("extension exceeds header boundary")
        extensions.append(Extension(key, bytes(raw[pos:pos + length])))
        pos += length
    packet = Packet(kind, src, dst, port, seq, sess, bytes(raw[hlen:hlen + plen]),
                    flags & 7, hops, flags & ~7, tuple(extensions))
    _validate(packet)
    return packet
