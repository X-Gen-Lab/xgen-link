"""Sign XLI1 firmware and transfer durable sequential blocks over management RPC."""

from dataclasses import dataclass
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile

MANIFEST = struct.Struct("<4sIII32s")
CHECKPOINT = struct.Struct("<BIII")
TRAILER = MANIFEST.size + 64
ED25519_DER_PREFIX = bytes.fromhex("302a300506032b6570032100")
DEVICE_INFO = 0x0001
BEGIN, WRITE, PROGRESS, FINISH, ACTIVATE = range(0x0041, 0x0046)
EMPTY, WRITING, VERIFIED, SELECTED, ABORTED = range(5)


def _u32(value, label):
    if type(value) is not int or not 0 <= value <= 0xffffffff:
        raise ValueError(f"{label} must fit uint32")
    return value


def _openssl(args):
    result = subprocess.run(["openssl", *args], capture_output=True)
    if result.returncode:
        raise ValueError(f"OpenSSL operation failed: {result.stderr.decode(errors='replace').strip()}")
    return result.stdout


def _public_der(key, private):
    opts = [] if private else ["-pubin"]
    public = _openssl(["pkey", *opts, "-in", str(key), "-pubout", "-outform", "DER"])
    if len(public) != 44 or not public.startswith(ED25519_DER_PREFIX):
        raise ValueError("the signing algorithm must be Ed25519")
    return public


def sign_image(source, output, private_key, *, target, version):
    """Atomically write payload, 48-byte manifest and 64-byte Ed25519 signature."""
    _u32(target, "target")
    _u32(version, "version")
    source, output, key = map(Path, (source, output, private_key))
    if output.resolve() in (source.resolve(), key.resolve()):
        raise ValueError("output must differ from the source image and private key")
    _public_der(key, private=True)
    temporary = None
    try:
        with source.open("rb") as src, tempfile.NamedTemporaryFile(
                mode="wb", dir=output.parent, prefix=".xli-", delete=False) as dst:
            temporary = Path(dst.name)
            digest = hashlib.sha256()
            size = 0
            while block := src.read(65536):
                size += len(block)
                if size > 0xffffffff - TRAILER:
                    raise ValueError("image exceeds the update size field")
                digest.update(block)
                dst.write(block)
            if size == 0:
                raise ValueError("image payload is empty")
            metadata = MANIFEST.pack(b"XLI1", target, version, size, digest.digest())
            with tempfile.TemporaryDirectory() as tmp:
                manifest = Path(tmp, "manifest")
                manifest.write_bytes(metadata)
                signature = _openssl(["pkeyutl", "-sign", "-rawin", "-inkey", str(key), "-in", str(manifest)])
            if len(signature) != 64:
                raise ValueError("invalid Ed25519 signature size")
            dst.write(metadata + signature)
            dst.flush()
            os.fsync(dst.fileno())
        os.replace(temporary, output)
        temporary = None
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def inspect_image(stream, public_key=None):
    """Verify manifest shape and digest; optionally verify the signing key as well."""
    size = stream.seek(0, os.SEEK_END)
    if not TRAILER < size <= 0xffffffff:
        raise ValueError("invalid signed image size")
    stream.seek(-TRAILER, os.SEEK_END)
    metadata, signature = stream.read(MANIFEST.size), stream.read(64)
    if len(metadata) != MANIFEST.size or len(signature) != 64:
        raise ValueError("truncated image trailer")
    magic, target, version, count, expected = MANIFEST.unpack(metadata)
    if magic != b"XLI1" or count != size - TRAILER:
        raise ValueError("invalid XLI1 manifest")
    stream.seek(0)
    digest = hashlib.sha256()
    remaining = count
    while remaining:
        block = stream.read(min(remaining, 65536))
        if not block:
            raise ValueError("truncated image payload")
        digest.update(block)
        remaining -= len(block)
    if digest.digest() != expected:
        raise ValueError("image digest mismatch")
    if public_key:
        _public_der(public_key, private=False)
        with tempfile.TemporaryDirectory() as tmp:
            manifest = Path(tmp, "manifest")
            sig = Path(tmp, "signature")
            manifest.write_bytes(metadata)
            sig.write_bytes(signature)
            _openssl(["pkeyutl", "-verify", "-pubin", "-inkey", str(public_key), "-rawin",
                      "-in", str(manifest), "-sigfile", str(sig)])
    stream.seek(0)
    return {"target": target, "version": version, "payload_bytes": count, "image_bytes": size,
            "sha256": digest.hexdigest()}


@dataclass(frozen=True)
class Progress:
    phase: int
    id: int
    total: int
    committed: int

    @classmethod
    def decode(cls, data):
        if len(data) != CHECKPOINT.size:
            raise ValueError("invalid progress payload")
        phase, ident, total, committed = CHECKPOINT.unpack(data)
        if phase not in (EMPTY, WRITING, VERIFIED, SELECTED, ABORTED) or committed > total:
            raise ValueError("invalid node checkpoint")
        if phase == EMPTY and (ident or total or committed):
            raise ValueError("invalid empty checkpoint")
        if phase != EMPTY and (not ident or not total):
            raise ValueError("invalid transfer identity or size")
        if phase in (VERIFIED, SELECTED) and committed != total:
            raise ValueError("verified checkpoint with incomplete bytes")
        return cls(phase, ident, total, committed)


def transfer_image(client, destination, path, transfer_id, *, chunk=512, activate=False,
                   public_key=None, peer_payload=None, timeout=1.0, retries=2):
    """Resume an operation ID bound by the caller to these exact image bytes."""
    ident = _u32(transfer_id, "transfer ID")
    if not ident or type(chunk) is not int or chunk <= 0:
        raise ValueError("transfer ID and chunk length must be positive")
    def call(port, payload=b""):
        return client.request(destination, port, payload, timeout=timeout, retries=retries)

    def action(port, payload):
        if call(port, payload):
            raise ValueError("unexpected service response payload")

    def progress():
        return Progress.decode(call(PROGRESS))

    id_bytes = struct.pack("<I", ident)
    with Path(path).open("rb") as stream:
        image = inspect_image(stream, public_key)
        total = image["image_bytes"]
        if peer_payload is None:
            info = call(DEVICE_INFO)
            if len(info) != 36 or info[34] != 1:
                raise ValueError("invalid device capability record")
            if not struct.unpack_from("<I", info, 18)[0] & 0x80:
                raise ValueError("device does not advertise OTA")
            peer_payload = struct.unpack_from("<H", info, 26)[0]
        if type(peer_payload) is not int or not 8 < peer_payload <= 65535:
            raise ValueError("peer payload budget cannot carry an update chunk")
        chunk = min(chunk, client.max_request_payload - 8, peer_payload - 8)
        if chunk <= 0:
            raise ValueError("link MTU cannot carry an update chunk")
        current = progress()
        if current.id != ident and current.phase in (WRITING, VERIFIED):
            raise ValueError("a different update is in progress")
        if current.id == ident and (current.total != total or current.phase == ABORTED):
            raise ValueError("operation ID is bound to another image size or an aborted update")
        if current.id != ident:
            action(BEGIN, struct.pack("<II", ident, total))
            current = progress()
        if current.id != ident or current.total != total or current.phase not in (WRITING, VERIFIED, SELECTED):
            raise ValueError("device checkpoint does not match the requested update")
        if current.phase == WRITING:
            offset = current.committed
            stream.seek(offset)
            while offset < total:
                block = stream.read(min(chunk, total - offset))
                if not block:
                    raise ValueError("image changed during transfer")
                action(WRITE, struct.pack("<II", ident, offset) + block)
                offset += len(block)
            action(FINISH, id_bytes)
            current = progress()
        if current.id != ident or current.total != total or current.phase not in (VERIFIED, SELECTED):
            raise ValueError("device has not verified the complete image")
        if activate and current.phase == VERIFIED:
            action(ACTIVATE, id_bytes)
            current = progress()
            if current.id != ident or current.total != total or current.phase != SELECTED:
                raise ValueError("boot selection has not been checkpointed")
        return current
