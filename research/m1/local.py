"""Bounded, deferred COPY representation for the six statically bound M1 operations."""

from copy import deepcopy


IDENTITY = {
    "SAMPLE": ("sequence",),
    "REQUEST": ("message_id", "requester_generation", "transaction_id"),
    "RESPONSE": ("message_id", "requester_generation", "transaction_id", "outcome"),
}


class LocalSlot:
    """One owner and one preallocated payload. Time is in the executor's monotonic domain."""

    def __init__(self, records):
        self._bindings = {}
        for name, message in records.items():
            variables = IDENTITY[message["kind"]]
            binding = {k: deepcopy(v) for k, v in message.items() if k not in (*variables, "payload")}
            self._bindings[name] = binding, len(bytes.fromhex(message["payload"]))
        self.payload = bytearray(max(size for _, size in self._bindings.values()))
        self.pending = None

    def submit(self, name, message, data, now, expires):
        entry = self._bindings.get(name)
        if entry is None:
            return "binding"
        binding, size = entry
        if now >= expires:
            return "expired"
        if len(data) != size or any(message.get(k) != v for k, v in binding.items()):
            return "binding"
        kind = binding["kind"]
        fields = {key: message.get(key) for key in IDENTITY[kind]}
        bits = 32 if kind == "SAMPLE" else 64
        if any(type(value) is not int or not 0 <= value < (1 << bits) for value in fields.values()):
            return "identity"
        if kind in ("REQUEST", "RESPONSE"):
            requester = "source_generation" if kind == "REQUEST" else "target_generation"
            if fields["requester_generation"] != binding[requester] or fields.get("outcome", 0) != 0:
                return "identity"
        if self.pending is not None:
            return "busy"
        self.payload[:size] = data
        self.pending = (binding, size, fields, expires)
        return "queued"

    def poll(self, now):
        if self.pending is None:
            return None
        binding, size, fields, expires = self.pending
        self.pending = None
        if now >= expires:
            return None
        return {**deepcopy(binding), **fields, "payload": self.payload[:size].hex(" ")}
