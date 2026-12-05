"""Exercise delayed driver reads against actual byte buffers with bounded submission state."""

import ctypes
from zlib import crc32


PAYLOAD = bytes(range(64))
MODES = ("COPY", "BORROW", "TRANSFER")
AVAILABLE, LENT, TRANSFERRED, FREE = range(4)


class Progress(ctypes.LittleEndianStructure):
    _pack_ = 1
    _fields_ = [("lease", ctypes.c_uint32), ("attempt", ctypes.c_uint16),
                ("pending", ctypes.c_uint8), ("driver", ctypes.c_uint8),
                ("retry", ctypes.c_uint8), ("held", ctypes.c_uint8)]


class Handle(ctypes.LittleEndianStructure):
    _pack_ = 1
    _fields_ = [("index", ctypes.c_uint16), ("epoch", ctypes.c_uint16)]


class PoolState(ctypes.LittleEndianStructure):
    _pack_ = 1
    _fields_ = [("epoch", ctypes.c_uint16), ("owner", ctypes.c_uint8)]


def require(condition, explanation):
    if not condition:
        raise ValueError(explanation)


class Lane:
    """One immutable configured mode, one outstanding operation and one driver read at a time."""

    def __init__(self, mode):
        if mode not in MODES:
            raise ValueError(mode)
        self.mode = mode
        self.op = Progress()
        # All modes use the same application allocation; the modes own different extra storage.
        self.source = bytearray(PAYLOAD)
        self.pool = None if mode == "COPY" else PoolState(1, AVAILABLE)
        self.slot = (ctypes.c_uint8 * len(PAYLOAD))() if mode == "COPY" else Handle()
        self.copy_bytes = 0
        self.releases = []
        self.callback = []
        self.reads = []

    def right(self, handle):
        return handle is None if self.pool is None else handle == (0, self.pool.epoch)

    def producer_read(self, handle):
        if not self.right(handle) or (self.pool is not None and self.pool.owner not in (AVAILABLE, LENT)):
            return None
        return bytes(self.source)

    def producer_write(self, handle, value):
        if (len(value) != len(self.source) or not self.right(handle) or
                (self.pool is not None and self.pool.owner != AVAILABLE)):
            return False
        self.source[:] = value
        return True

    def acquire_returned(self):
        if self.pool is None or self.pool.owner != FREE or self.pool.epoch == 0xffff:
            return None
        self.pool.epoch += 1
        self.pool.owner = AVAILABLE
        return 0, self.pool.epoch

    def submit(self, handle):
        if self.op.pending or self.op.held or self.op.lease == 0xffffffff or not self.right(handle):
            return None
        if self.pool is None:
            self.slot[:] = self.source
            self.copy_bytes += len(self.source)
        else:
            if self.pool.owner != AVAILABLE:
                return None
            self.slot.index, self.slot.epoch = 0, self.pool.epoch
            self.pool.owner = LENT if self.mode == "BORROW" else TRANSFERRED
        self.op.lease += 1
        self.op.attempt = 0
        self.op.pending = self.op.held = self.op.retry = 1
        return self.op.lease

    def send(self, writable, final):
        if (not writable or not self.op.pending or self.op.driver or
                not self.op.held or not self.op.retry or self.op.attempt == 0xffff):
            return None
        self.op.attempt += 1
        self.op.driver = 1
        self.op.retry = int(not final)
        return self.op.lease, self.op.attempt

    def external_bytes(self):
        expected = LENT if self.mode == "BORROW" else TRANSFERRED
        require(self.slot.index == 0 and self.slot.epoch == self.pool.epoch and
                self.pool.owner == expected, "buffer used outside its pool lease")
        return self.source

    def release_if_ready(self, now):
        if not self.op.held or self.op.driver or self.op.retry:
            return
        if self.pool is not None:
            self.external_bytes()
            self.pool.owner = AVAILABLE if self.mode == "BORROW" else FREE
        self.op.held = 0
        self.releases.append(now)  # Internal copy retired, or obligation to external owner returned.

    def last_read(self, now, ticket):
        if not self.op.driver or ticket != (self.op.lease, self.op.attempt):
            return False
        backing = self.slot if self.mode == "COPY" else self.external_bytes()
        self.reads.append((now, crc32(backing)))  # The driver touches all bytes at its last access.
        self.op.driver = 0
        self.release_if_ready(now)
        return True

    def settle(self, now, lease, outcome):
        if lease != self.op.lease or not self.op.pending:
            return False
        self.op.pending = self.op.retry = 0
        self.callback.append((now, outcome))
        self.release_if_ready(now)
        return True


def resume_writes(lane, handle, replacement):
    if lane.mode == "TRANSFER":
        require(lane.producer_read(handle) is None and not lane.producer_write(handle, replacement),
                "donor accessed a returned but unacquired pool slot")
        previous = handle
        handle = lane.acquire_returned()
        require(handle is not None and handle != previous and not lane.producer_write(previous, replacement),
                "stale transferred handle became valid again")
    require(lane.producer_write(handle, replacement), "caller could not reuse the returned bytes")
    return handle


def trial(mode, order):
    lane = Lane(mode)
    handle = None if mode == "COPY" else (0, 1)
    require(not lane.producer_write(handle, PAYLOAD[:-1]), "the fixed buffer was resized")
    first = lane.submit(handle)
    require(first == 1 and lane.submit(handle) is None and not lane.callback and not lane.releases,
            "a repeated submission changed ownership or accepted an extra operation")
    changed = bytes([0xaa]) * len(PAYLOAD)
    writable = lane.producer_write(handle, changed)
    require(writable == (mode == "COPY"), "original became writable at the wrong boundary")
    require((lane.producer_read(handle) is None) == (mode == "TRANSFER"),
            "transfer donor retained read access or borrower lost immutable access")
    if lane.pool is not None:
        require(lane.pool.owner == (LENT if mode == "BORROW" else TRANSFERRED),
                "incorrect owner after acceptance")
    require(lane.send(False, False) is None and lane.op.attempt == 0, "busy spent an attempt")
    ticket = lane.send(True, order != "retry")
    require(ticket == (first, 1) and lane.send(True, True) is None, "duplicate handoff")
    if order == "cancel_first":
        require(lane.settle(3, first, "CANCELLED"), "missing cancellation")
        require(not lane.releases and lane.submit(handle) is None, "reused descriptor during DMA")
        require(lane.producer_write(handle, changed) == writable, "cancel revoked driver storage")
        require(lane.last_read(9, ticket), "missing final DMA read")
        handle = resume_writes(lane, handle, changed)
    elif order == "read_first":
        require(lane.last_read(3, ticket), "missing final DMA read")
        handle = resume_writes(lane, handle, changed)
        require(lane.submit(handle) is None, "byte reuse and operation completion were coupled")
        require(lane.settle(9, first, "COMPLETE"), "completion lost after return")
    elif order == "retry":
        require(lane.last_read(3, ticket), "missing first DMA read")
        require(not lane.releases and lane.producer_write(handle, changed) == writable,
                "retry reservation released the bytes early")
        require(lane.send(False, True) is None and lane.op.attempt == 1, "busy consumed retry")
        final = lane.send(True, True)
        require(final == (first, 2) and not lane.last_read(9, ticket), "stale DMA settled retry")
        require(lane.last_read(10, final), "retry did not drain")
        handle = resume_writes(lane, handle, changed)
        require(lane.settle(12, first, "COMPLETE"), "missing operation result")
    else:
        raise ValueError(order)
    require(not lane.settle(13, first, "CANCELLED") and not lane.last_read(13, ticket),
            "duplicate callback or release")
    require(len(lane.callback) == len(lane.releases) == 1, "operation or bytes settled twice")
    require(all(digest == 0x100ece8c for _, digest in lane.reads), "driver saw reused original")
    uptime = {"settled_ms": lane.callback[0][0], "read_ms": [t for t, _ in lane.reads],
              "internal_release_ms": lane.releases[0], "copy_bytes": lane.copy_bytes,
              "caller_reuse_ms": 0 if mode == "COPY" else lane.releases[0]}
    # Reuse the same physical slot with fresh bytes; the old driver and operation
    # tickets must be harmless even while the new driver has a live reference.
    replacement = bytes(reversed(PAYLOAD))
    require(lane.producer_write(handle, replacement), "caller could not obtain returned storage")
    second = lane.submit(handle)
    current = lane.send(True, True)
    require(second == 2 and not lane.last_read(15, ticket) and not lane.settle(15, first, "COMPLETE"),
            "an earlier lease affected the newly occupied slot")
    require(lane.last_read(16, current) and lane.reads[-1][1] == crc32(replacement),
            "new buffer was not stable until the final driver read")
    require(lane.settle(17, second, "COMPLETE") and len(lane.releases) == len(lane.callback) == 2,
            "failed to drain the second lease")
    return uptime


def probe_ownership():
    ref_bytes = ctypes.sizeof(Handle) + ctypes.sizeof(PoolState)
    result = {"common_bytes": ctypes.sizeof(Progress), "copy_extra_bytes": len(PAYLOAD),
              "borrow_extra_bytes": ref_bytes, "transfer_extra_bytes": ref_bytes}
    for order in ("cancel_first", "read_first", "retry"):
        runs = [trial(mode, order) for mode in MODES]
        shared = {}
        for key in ("settled_ms", "read_ms", "internal_release_ms"):
            require(all(r[key] == runs[0][key] for r in runs), f"mode changed {order}/{key}")
            shared[key] = runs[0][key]
        result[order] = dict(shared, caller_reuse_ms=[r["caller_reuse_ms"] for r in runs],
                             copy_bytes=[r["copy_bytes"] for r in runs])
    return result
