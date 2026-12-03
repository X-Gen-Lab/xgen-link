"""M1 static CAN allocation, binding drain and bounded SAMPLE ordering experiment."""

from dataclasses import dataclass

from segmentation import advance, distance_bound


@dataclass(frozen=True)
class Mapping:
    interface: int
    key: int
    priority: int
    publisher: int
    flow: int
    source_generation: int
    target_generation: int
    sequence_width: int = 32


def can_id(mapping, extended):
    bits = 26 if extended else 8
    if not 0 <= mapping.key < 1 << bits or not 0 <= mapping.priority < 8:
        raise ValueError("identifier is outside the selected allocation")
    return (mapping.priority << bits) | mapping.key


def arbitration_order(identifier, extended):
    """Classic data frames only; standard data wins against an extended ID of equal base."""
    if not 0 <= identifier < 1 << (29 if extended else 11):
        raise ValueError("not a CAN identifier")
    return (identifier >> 18, 1, identifier & 0x3ffff) if extended else (identifier, 0, 0)


def allocate(mappings, extended=True, occupied=()):
    """Installation is atomic; occupied contains other bus participants' (bus, IDE, ID)."""
    table = {}
    keys = set()
    assigned_flows = set()
    for item in mappings:
        identifier = can_id(item, extended)
        key = (item.interface, item.key)
        flow = (item.interface, item.flow)
        if (key in keys or flow in assigned_flows or
                (item.interface, extended, identifier) in occupied or
                min(item.source_generation, item.target_generation, item.publisher) <= 0 or
                not 0 <= item.flow < 1 << 32 or item.sequence_width not in (16, 32)):
            raise ValueError("ambiguous, unbound or occupied mapping")
        keys.add(key)
        assigned_flows.add(flow)
        table[(item.interface, extended, identifier)] = item
    return table


def receive_mapping(table, interface, identifier, *, extended=True, fd=False, rtr=False,
                    error=False, data_bytes=8, trusted=True, end_to_end=False, source_stamp=False,
                    reliable=False, cross_domain=False, source_age=False, residence_proved=False):
    mapping = table.get((interface, extended, identifier))
    if (mapping is None or not trusted or end_to_end or source_stamp or reliable or cross_domain or
            (source_age and not residence_proved) or fd or rtr or error or
            data_bytes != mapping.sequence_width // 8 + 4):
        return None
    return mapping


class SampleCursor:
    def __init__(self, width, rate_hz, burst, silence_us, residence_us, window):
        bound = distance_bound(rate_hz, burst, silence_us, residence_us)
        if width not in (16, 32) or not bound <= window < 1 << (width - 1):
            raise ValueError("no strict half-range proof for the observation window")
        self.width = width
        self.silence = silence_us
        self.window = window
        self.active = False
        self.last = None
        self.accepted_at = 0
        self.binding = None

    def close(self):
        self.active = False

    def bind(self, mapping, barrier, now):
        if (self.active or mapping.sequence_width != self.width or
                min(mapping.source_generation, mapping.target_generation) <= 0 or
                not barrier.isolated(now)):
            return False
        self.binding = mapping
        self.last = None
        self.accepted_at = now
        self.active = True
        return True

    def offer(self, sequence, now, admissible=True):
        if not self.active:
            return "UNBOUND"
        if now - self.accepted_at > self.silence:
            self.close()
            return "RESYNC"
        result = advance(self.last, sequence, self.width, self.window)
        if result == "RESYNC":
            self.close()
        if result != "NEW":
            return result
        if not admissible:
            return "REJECTED"
        self.last = sequence
        self.accepted_at = now
        return "ACCEPTED"
