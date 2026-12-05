"""A bounded sender and serializable RPC history for one statically bound endpoint pair."""

from collections import Counter, defaultdict
from dataclasses import dataclass, replace
import struct
from typing import NamedTuple


# Milliseconds on the common clock of this deterministic link fixture.
WINDOW_TIMEOUT = 36
RETRY_INTERVAL = 12
MAX_ATTEMPTS = 3
ONE_WAY = 4
SERVICE = 1
MAX_RESIDENCE = 6  # Includes the injected response duplicate's additional two ticks.
HOLD = (MAX_ATTEMPTS - 1) * RETRY_INTERVAL + MAX_RESIDENCE
CLIENT = (0x101, 0x50)
SERVER = (0x102, 0x51)
WORD = struct.Struct("<Q")


@dataclass(frozen=True)
class Request:
    generation: int
    peer_generation: int
    tx: int
    message: int
    payload: bytes
    source: tuple = CLIENT
    destination: tuple = SERVER


@dataclass(frozen=True)
class Response:
    generation: int
    requester_generation: int
    tx: int
    message: int
    payload: bytes
    source: tuple = SERVER
    destination: tuple = CLIENT


class Record(NamedTuple):
    state: int
    generation: int
    peer_generation: int
    tx: int
    message: int
    response: int
    admitted: int
    request: bytes
    result: bytes


EMPTY, RUNNING, DONE = range(3)
# Fixed key, exact comparison material, cached result and response message identity.
ENTRY = struct.Struct("<BQQQQQI8s8s")


class Responder:
    def __init__(self, capacity, generation=9):
        self.capacity = capacity
        self.generation = generation
        self.client_generation = 7
        self.storage = bytearray(capacity * ENTRY.size)
        self.next_message = 1000
        # Observer counters are separate from the modeled protocol storage.
        self.effects = Counter()
        self.peak = 0

    def records(self):
        for offset in range(0, len(self.storage), ENTRY.size):
            yield offset, Record(*ENTRY.unpack_from(self.storage, offset))

    def response(self, record):
        return Response(record.peer_generation, record.generation, record.tx,
                        record.response, record.result)

    def accept(self, now, req):
        if ((req.source, req.destination) != (CLIENT, SERVER) or
                (req.generation, req.peer_generation) != (self.client_generation, self.generation) or
                len(req.payload) != WORD.size):
            return "WRONG_BINDING", None
        free = None
        live = 0
        for offset, record in self.records():
            if record.state == EMPTY or (record.state == DONE and now > record.admitted + HOLD):
                if free is None:
                    free = offset
                continue
            live += 1
            if (record.generation, record.tx) != (req.generation, req.tx):
                continue
            if (record.message, record.request) != (req.message, req.payload):
                return "CONFLICT", None
            if record.state == RUNNING:
                return "IN_PROGRESS", None
            return "REPLAY", self.response(record)
        if free is None:
            return "BUSY", None
        record = Record(RUNNING, req.generation, req.peer_generation, req.tx, req.message,
                        0, now, req.payload, bytes(WORD.size))
        ENTRY.pack_into(self.storage, free, *record)
        self.effects[(req.generation, req.peer_generation, req.tx)] += 1
        self.peak = max(self.peak, live + 1)
        return "ACCEPT", None

    def finish(self, now):
        responses = []
        for offset, record in self.records():
            if record.state != RUNNING or now < record.admitted + SERVICE:
                continue
            value, = WORD.unpack(record.request)
            result = WORD.pack((value + 1) % (1 << 64))
            record = record._replace(state=DONE, result=result, response=self.next_message)
            self.next_message += 1
            ENTRY.pack_into(self.storage, offset, *record)
            responses.append(self.response(record))
        return responses

    def reboot(self, generation):
        if not generation or generation == self.generation:
            raise ValueError("a trusted restart must change generation")
        self.generation = generation
        self.storage[:] = bytes(len(self.storage))
        self.next_message = 1000


@dataclass
class Pending:
    request: Request
    first: int
    deadline: int
    attempts: int = 0


class Initiator:
    def __init__(self, window, *, contiguous=True):
        self.window = window
        self.contiguous = contiguous
        self.generation = 7
        self.peer_generation = 9
        self.next_tx = 0
        self.pending = {}
        self.callbacks = []  # Observer of terminal notifications.

    def span(self):
        return self.next_tx - min(self.pending) if self.pending else 0

    def can_submit(self):
        return len(self.pending) < self.window and (not self.contiguous or self.span() < self.window)

    def submit(self, now):
        if not self.can_submit():
            return "FULL", None
        tx = self.next_tx
        self.next_tx += 1
        req = Request(self.generation, self.peer_generation, tx, 100 + tx, WORD.pack(tx))
        self.pending[tx] = Pending(req, now, now + WINDOW_TIMEOUT)
        return "ACCEPT", req

    def terminal(self, now, tx, outcome):
        if tx not in self.pending:
            return "UNMATCHED"
        del self.pending[tx]
        self.callbacks.append((now, tx, outcome))
        return outcome

    def receive(self, now, reply):
        item = self.pending.get(reply.tx)
        if (item is None or (reply.source, reply.destination) != (SERVER, CLIENT) or
                (reply.generation, reply.requester_generation) !=
                (item.request.peer_generation, item.request.generation) or
                len(reply.payload) != WORD.size):
            return "UNMATCHED"
        if now >= item.deadline:
            return "EXPIRED"
        return self.terminal(now, reply.tx, "COMPLETE")

    def expire(self, now):
        for tx, item in list(self.pending.items()):
            if now >= item.deadline:
                self.terminal(now, tx, "TIMEOUT")

    def retry_due(self, now):
        for item in self.pending.values():
            since_first = now - item.first
            if (0 < item.attempts < MAX_ATTEMPTS and
                    item.attempts * RETRY_INTERVAL <= since_first <=
                    (MAX_ATTEMPTS - 1) * RETRY_INTERVAL):
                return item
        return None

    def rebind(self, now, generation):
        if not generation or generation == self.peer_generation:
            raise ValueError("a trusted peer restart must change generation")
        for tx in list(self.pending):
            self.terminal(now, tx, "PEER_RESTART")
        self.peer_generation = generation


def require(condition, explanation):
    if not condition:
        raise ValueError(explanation)


def batch(window, losses, *, contiguous=True, transactions=8, history=8):
    server = Responder(history)
    client = Initiator(window, contiguous=contiguous)
    incoming = defaultdict(list)
    returning = defaultdict(list)
    first = []
    sent = Counter()
    replies = Counter()
    ignored = 0
    peak = span_peak = 0
    busy = []
    # The harness owns the in-flight link queues. There is one transmission
    # opportunity in each direction per tick. A busy TX leaves the sender ready.
    for now in range(200):
        due = server.finish(now)
        for request in incoming.pop(now, []):
            stage, replay = server.accept(now, request)
            if replay:
                due.append(replay)
            if stage == "BUSY":
                busy.append(now)
            require(stage in ("ACCEPT", "REPLAY", "BUSY"), f"unexpected admission {stage} at {now}")
        if due:
            require(len(due) == 1, "fixture exceeded its single reverse-link opportunity")
            reply = due[0]
            replies[reply.tx] += 1
            if not (losses and reply.tx == 5 and replies[5] == 1):
                returning[now + ONE_WAY].append(reply)
                if losses and reply.tx == 2 and replies[2] == 1:
                    returning[now + ONE_WAY + 2].append(reply)
        for reply in returning.pop(now, []):
            require(reply.payload == WORD.pack(reply.tx + 1), "delivered result bytes changed")
            stage = client.receive(now, reply)
            if stage == "UNMATCHED":
                ignored += 1
            else:
                require(stage == "COMPLETE", f"unexpected feedback {stage} at {now}")
        client.expire(now)
        item = client.retry_due(now)
        if item is None and client.next_tx < transactions and client.can_submit():
            _, req = client.submit(now)
            item = client.pending[req.tx]
            first.append(now)
        if item:
            item.attempts += 1
            req = item.request
            sent[req.tx] += 1
            if not (losses and req.tx == 1 and item.attempts == 1):
                incoming[now + ONE_WAY].append(req)
        peak = max(peak, len(client.pending))
        span_peak = max(span_peak, client.span())
        if client.next_tx == transactions and not client.pending and not incoming and not returning:
            break
    else:
        raise ValueError("batch did not finish before the experiment bound")
    require(len(client.callbacks) == transactions and all(c[2] == "COMPLETE" for c in client.callbacks),
            "one successful terminal callback per accepted operation required")
    require(sorted(c[1] for c in client.callbacks) == list(range(transactions)), "wrong transaction settled")
    require(list(server.effects.values()) == [1] * transactions, "operation executed repeatedly or lost")
    return {"first_ms": first, "done_ms": [c[0] for c in sorted(client.callbacks, key=lambda c: c[1])],
            "requests": sent.total(), "responses": replies.total(), "duplicates_ignored": ignored,
            "side_effects": server.effects.total(), "history_peak": server.peak, "pending_peak": peak,
            "span_peak": span_peak, "busy_at_ms": busy}


def boundaries():
    server = Responder(1)
    client = Initiator(1)
    _, a = client.submit(0)
    b = replace(a, tx=a.tx + 1, message=a.message + 1, payload=WORD.pack(1))
    outcomes = [server.accept(0, a)[0], server.accept(0, a)[0],
                server.accept(0, replace(a, payload=WORD.pack(99)))[0],
                server.accept(HOLD + 1, b)[0]]
    # An unfinished handler survives its retention horizon. Start a fresh
    # experiment clock to exercise the exact boundary for a completed record.
    completed = Responder(1)
    completed.accept(0, a)
    old_reply, = completed.finish(SERVICE)
    stage, replay = completed.accept(HOLD, a)
    require(replay == old_reply, "replay changed result or responder message identity")
    outcomes += [stage, completed.accept(HOLD, b)[0], completed.accept(HOLD + 1, b)[0]]
    completed.reboot(10)
    client.rebind(HOLD + 2, 10)
    outcomes += [client.callbacks[-1][2], completed.accept(HOLD + 3, a)[0]]
    # A rebooted client may reuse tx=0. A returning pre-restart response
    # must not settle it, even when the same two endpoint addresses are used.
    fresh = Initiator(1)
    fresh.generation = 8
    fresh.peer_generation = completed.generation
    completed.client_generation = fresh.generation
    _, new = fresh.submit(HOLD + 3)
    require(new.tx == a.tx, "generation isolation fixture must reuse the numeric ID")
    require(completed.accept(HOLD + 3, new)[0] == "ACCEPT", "new generation failed admission")
    new_reply, = completed.finish(HOLD + 4)
    for forged in (replace(new_reply, requester_generation=7), replace(new_reply, generation=9),
                   replace(new_reply, source=(0x103, 0x51)), replace(new_reply, destination=SERVER)):
        require(fresh.receive(HOLD + 4, forged) == "UNMATCHED", "wrong feedback settled")
    outcomes += [fresh.receive(HOLD + 4, old_reply), fresh.receive(HOLD + 5, new_reply),
                 fresh.receive(HOLD + 6, new_reply)]
    require(len(client.callbacks) == len(fresh.callbacks) == 1, "restart callback duplication")
    return outcomes


def terminal_edges():
    server = Responder(3)
    client = Initiator(1)
    _, req = client.submit(0)
    outcomes = [client.submit(0)[0]]
    server.accept(0, req)
    reply, = server.finish(1)
    outcomes += [client.terminal(2, req.tx, "CANCELLED"), client.receive(3, reply)]
    _, other = client.submit(3)
    require(other.tx == 1, "a full submission consumed an ID")
    server.accept(3, other)
    later, = server.finish(4)
    deadline = 3 + WINDOW_TIMEOUT
    outcomes += [client.receive(deadline, later)]
    client.expire(deadline)
    outcomes += [client.callbacks[-1][2], client.terminal(deadline + 1, other.tx, "CANCELLED")]
    require(len(client.callbacks) == 2 and server.effects.total() == 2,
            "cancel or timeout changed the number of terminal callbacks or remote effects")
    # A continually lost transaction spends exactly three accepted TX credits.
    single = Initiator(1)
    _, req = single.submit(0)
    retained = single.pending[req.tx]
    retained.attempts = 1
    attempt_times = [0]
    for now in range(1, WINDOW_TIMEOUT + 2):
        if single.retry_due(now):
            retained.attempts += 1
            attempt_times.append(now)
        single.expire(now)
    require(attempt_times == [0, 12, 24] and single.callbacks == [(36, req.tx, "TIMEOUT")],
            "unbounded retry or completion")
    return outcomes


def probe_rpc():
    return {"clean_w1": batch(1, False), "clean_w4": batch(4, False),
            "clean_credit4": batch(4, False, contiguous=False),
            "loss_w1": batch(1, True), "loss_w4": batch(4, True),
            "loss_credit4": batch(4, True, contiguous=False),
            "pressure": batch(1, False, transactions=2, history=1),
            "history_bytes_per_slot": ENTRY.size, "bounds": boundaries(), "terminal": terminal_edges()}
