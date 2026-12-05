"""Ordered, per-hop M1 segment experiment. Record contents belong to the caller."""

from dataclasses import dataclass, replace

FIRST = 1
LAST = 2
MAX_RECORD = 65535
FD_LENGTHS = (0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64)


def header_size(field_bytes):
    if field_bytes not in (1, 2):
        raise ValueError("offset/total field must be one or two bytes")
    return 2 + field_bytes


def wire_length(used, mtu):
    if mtu == 8 and 0 <= used <= 8:
        return used
    if mtu == 64 and 0 <= used <= 64:
        return next(length for length in FD_LENGTHS if length >= used)
    raise ValueError("expected a Classic (8) or FD (64) frame capacity")


def segment_at(record, mtu, transfer_id, offset, field_bytes=2):
    """The same offset always yields identical bytes, including FD tail padding."""
    prefix = header_size(field_bytes)
    if not 0 < len(record) < 1 << (8 * field_bytes) or not 0 <= transfer_id <= 255:
        raise ValueError("transfer length or ID is outside the binding")
    end = min(len(record), offset + mtu - prefix)
    if mtu not in (8, 64) or not 0 <= offset < len(record) or offset % (mtu - prefix):
        raise ValueError("invalid frame boundary")
    flags = (FIRST if offset == 0 else 0) | (LAST if end == len(record) else 0)
    field = len(record) if offset == 0 else offset
    header = bytes((flags, transfer_id)) + field.to_bytes(field_bytes, "little")
    frame = header + record[offset:end]
    return frame.ljust(wire_length(len(frame), mtu), b"\0"), end


def segment_frames(record, mtu, transfer_id, field_bytes=2):
    offset = 0
    frames = []
    while True:
        frame, offset = segment_at(record, mtu, transfer_id, offset, field_bytes)
        frames.append(frame)
        if offset == len(record):
            return frames


@dataclass
class Pending:
    record: bytes
    transfer_id: int
    deadline: int
    offset: int = 0


class Transmitter:
    """One copied mailbox; each successful handoff creates one new arbitration point."""

    def __init__(self, mtu, limits, slots, field_bytes=2):
        wire_length(header_size(field_bytes), mtu)
        self.field_bytes = field_bytes
        self.mtu = mtu
        if slots <= 0 or any(not 0 <= key < 1 << 29 or not 0 < cap < 1 << (8 * field_bytes)
                             for key, cap in limits.items()):
            raise ValueError("invalid transmit lane or capacity")
        self.limits = dict(limits)  # extended CAN ID -> maximum record bytes
        self.slots = slots
        self.active = {}
        self.expired = 0
        self.last_id = {}

    def submit(self, can_id, record, transfer_id, now, deadline):
        if (not isinstance(record, bytes) or can_id not in self.limits or
                not 0 < len(record) <= min(self.limits[can_id], MAX_RECORD) or
                not 0 <= transfer_id <= 255):
            return "INVALID"
        if now >= deadline:
            return "EXPIRED"
        if can_id in self.active or len(self.active) >= self.slots:
            return "BUSY"
        if can_id in self.last_id and transfer_id != (self.last_id[can_id] + 1) % 256:
            return "ID"
        self.active[can_id] = Pending(record, transfer_id, deadline)
        self.last_id[can_id] = transfer_id
        return "ACCEPTED"

    def step(self, now, mailbox_ready=True, blocked=()):
        for can_id in [key for key, job in self.active.items() if job.deadline <= now]:
            del self.active[can_id]
            self.expired += 1
        contenders = [can_id for can_id in self.active if can_id not in blocked]
        if not contenders:
            return None
        can_id = min(contenders)
        job = self.active[can_id]
        frame, end = segment_at(job.record, self.mtu, job.transfer_id, job.offset, self.field_bytes)
        if not mailbox_ready:
            return None
        job.offset = end
        if end == len(job.record):
            del self.active[can_id]
        return can_id, frame


@dataclass(frozen=True)
class Lane:
    """A trusted manifest supplies the implicit neighbour, binding generation and channel."""

    interface: int
    can_id: int
    peer: int
    generation: int
    channel: int
    max_record: int
    lifetime: int
    start_silence: int
    max_id_advance: int
    rate_hz: int
    residence_us: int
    burst: int = 1


@dataclass
class Assembly:
    transfer_id: int
    total: int
    deadline: int
    prefix: bytearray


def distance_bound(rate_hz, burst, silence_us, residence_us):
    """Maximum allocation distance including both reference silence and old traffic."""
    if (not all(isinstance(x, int) for x in (rate_hz, burst, silence_us, residence_us))
            or min(rate_hz, silence_us, residence_us) < 0 or burst < 1):
        raise ValueError("unknown or invalid arrival/residence evidence")
    return burst + (rate_hz * (silence_us + residence_us) + 999999) // 1000000


def advance(previous, incoming, width, limit):
    """Called only within the time/rate proof for this binding generation."""
    if width not in (8, 16, 32):
        raise ValueError("unsupported serial width")
    modulus = 1 << width
    if not 0 <= incoming < modulus or not 0 < limit < modulus // 2:
        return "INVALID"
    if previous is None:
        return "NEW"
    if not 0 <= previous < modulus:
        return "INVALID"
    distance = (incoming - previous) % modulus
    if distance == 0:
        return "DUPLICATE"
    if distance == modulus // 2:
        return "AMBIGUOUS"
    if distance > modulus // 2:
        return "OLD"
    return "NEW" if distance <= limit else "RESYNC"


@dataclass(frozen=True)
class Barrier:
    """The timer begins after the last possible release from every retained queue."""

    both_closed: bool
    queues_and_devices_drained: bool
    both_confirmed: bool
    last_release_us: int
    max_residence_us: int | None

    def isolated(self, now):
        return (self.both_closed and self.queues_and_devices_drained and self.both_confirmed and
                self.max_residence_us is not None and self.max_residence_us >= 0 and
                0 <= self.last_release_us <= now - self.max_residence_us)


class Receiver:
    """One ordered transfer per static lane. The upper layer can independently apply integrity."""

    def __init__(self, mtu, lanes, slots, integrity=lambda record: True, field_bytes=2):
        self.prefix = header_size(field_bytes)
        wire_length(self.prefix, mtu)
        self.mtu = mtu
        self.lanes = {(lane.interface, lane.can_id): lane for lane in lanes}
        if (len(self.lanes) != len(lanes) or slots <= 0 or
                len({(lane.interface, lane.peer, lane.generation, lane.channel)
                     for lane in lanes}) != len(lanes)):
            raise ValueError("ambiguous or empty capacity")
        for lane in lanes:
            if (not 0 <= lane.can_id < 1 << 29 or lane.generation <= 0 or
                    not 0 < lane.max_record < 1 << (8 * field_bytes) or
                    not 0 < lane.lifetime <= lane.start_silence or
                    not distance_bound(lane.rate_hz, lane.burst, lane.start_silence,
                                       lane.residence_us) <= lane.max_id_advance < 128):
                raise ValueError("invalid lane contract")
        self.slots = slots
        self.integrity = integrity
        self.active = {}
        self.last_start = {}
        self.closed = set()
        self.peak_slots = 0
        self.peak_reserved = 0
        self.peak_received = 0

    def close(self, key):
        if key not in self.lanes:
            return False
        self.active.pop(key, None)
        self.closed.add(key)
        return True

    def rebind(self, key, generation, barrier, now):
        if key not in self.closed or generation <= 0 or not barrier.isolated(now):
            return False
        updated = replace(self.lanes[key], generation=generation)
        for other_key, lane in self.lanes.items():
            if (other_key != key and lane.interface == updated.interface and lane.peer == updated.peer
                    and lane.channel == updated.channel and lane.generation == generation):
                return False
        self.lanes[key] = updated
        self.last_start.pop(key, None)
        self.closed.remove(key)
        return True

    def expire(self, now):
        expired = [key for key, job in self.active.items() if now >= job.deadline]
        for key in expired:
            del self.active[key]
        return len(expired)

    def service(self, key, now, accept):
        job = self.active.get(key)
        if job is None:
            return "IDLE"
        if now >= job.deadline:
            del self.active[key]
            return "EXPIRED"
        if len(job.prefix) != job.total:
            return "PARTIAL"
        if not accept(self.lanes[key], bytes(job.prefix)):
            return "UPPER_BUSY"
        del self.active[key]
        return "DELIVERED"

    def feed(self, interface, can_id, frame, now, accept):
        key = (interface, can_id)
        lane = self.lanes.get(key)
        if lane is None or len(frame) < self.prefix or len(frame) > self.mtu:
            return "INVALID"
        if key in self.closed:
            return "UNBOUND"
        flags, transfer_id = frame[:2]
        field = int.from_bytes(frame[2:self.prefix], "little")
        first = bool(flags & FIRST)
        self.expire(now)
        job = self.active.get(key)
        same = job is not None and job.transfer_id == transfer_id
        if not first and not same:
            return "UNKNOWN"
        total = field if first else job.total
        offset = 0 if first else field
        capacity = self.mtu - self.prefix
        n = min(capacity, total - offset)
        valid = (not flags & ~(FIRST | LAST) and 0 < total <= lane.max_record and
                 0 <= offset < total and (offset == 0) == first and offset % capacity == 0 and
                 bool(flags & LAST) == (offset + n == total) and
                 len(frame) == wire_length(self.prefix + n, self.mtu) and
                 not any(frame[self.prefix + n:]))
        if not valid or (same and total != job.total):
            if same:
                del self.active[key]
            return "INVALID"
        if not same:
            previous, seen = self.last_start.get(key, (None, now))
            if now - seen > lane.start_silence:
                self.close(key)
                return "RESYNC"
            decision = advance(previous, transfer_id, 8, lane.max_id_advance)
            if decision != "NEW":
                if decision == "RESYNC":
                    self.close(key)
                return decision
            if job is not None or len(self.active) >= self.slots:
                return "BUSY"
            job = Assembly(transfer_id, total, now + lane.lifetime, bytearray())
            self.active[key] = job
            self.last_start[key] = (transfer_id, now)
            self.peak_slots = max(self.peak_slots, len(self.active))
            self.peak_reserved = max(self.peak_reserved,
                                     sum(item.total for item in self.active.values()))
        part = frame[self.prefix:self.prefix + n]
        if offset < len(job.prefix) and job.prefix[offset:offset + n] == part:
            return "DUPLICATE"
        if offset != len(job.prefix):
            del self.active[key]
            return "CONFLICT"
        job.prefix.extend(part)
        self.peak_received = max(self.peak_received, sum(len(item.prefix) for item in self.active.values()))
        if len(job.prefix) == total and not self.integrity(job.prefix):
            del self.active[key]
            return "INTEGRITY"
        return self.service(key, now, accept)


def round_trip_record(record: bytes, mtu: int, field_bytes: int = 2) -> tuple[bytes, int]:
    """Send and reassemble one opaque record; verify all bytes at the caller's layer."""
    lifetime = len(record) + 1
    header_size(field_bytes)
    limit = (1 << (8 * field_bytes)) - 1
    lane = Lane(0, 1, 1, 1, 0, limit, lifetime, lifetime, 1, 0, 0)
    tx = Transmitter(mtu, {lane.can_id: lane.max_record}, 1, field_bytes)
    rx = Receiver(mtu, [lane], 1, field_bytes=field_bytes)
    out = []

    def accept(binding, data):
        out.append(data)
        return True

    if tx.submit(lane.can_id, record, 0, 0, lifetime) != "ACCEPTED":
        raise ValueError("invalid record for the segment binding")
    frames = 0
    while tx.active:
        can_id, frame = tx.step(frames)
        result = rx.feed(lane.interface, can_id, frame, frames, accept)
        if result not in ("PARTIAL", "DELIVERED"):
            raise ValueError(result)
        frames += 1
    if len(out) != 1 or rx.active:
        raise ValueError("missing completion or unreleased assembly")
    return out[0], frames
