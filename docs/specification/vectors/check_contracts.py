#!/usr/bin/env python3
"""Replay M0 contract examples against small, independent decision rules."""
import argparse
import json
from pathlib import Path


def sample_order(s, op, args):
    if op == "observe":
        return s["last"]
    if op == "bind":
        generation, old_frames_excluded = args
        if not old_frames_excluded or generation in (0, s["generation"]):
            return "REFUSED"
        s.update(generation=generation, last=None)
        return "BOUND"
    if op == "receive":
        generation, sequence, now, expires = args
        if generation != s["generation"]:
            return "STALE_GENERATION"
        if now >= expires:
            return "EXPIRED"
        if s["last"] is not None:
            distance = (sequence - s["last"]) % (1 << 32)
            if distance == 0:
                return "DUPLICATE"
            if distance == (1 << 31):
                return "AMBIGUOUS"
            if distance > (1 << 31):
                return "OLDER"
        s["last"] = sequence
        s["applied"] += 1
        return "APPLIED"
    raise ValueError(op)


def rpc_history(s, op, args):
    if op == "restart":
        s.update(server_generation=args[0], slot=None)
        return "RESTARTED"
    if op == "finish":
        now, value = args
        slot = s["slot"]
        if slot is None or slot["result"] is not None:
            return "NO_PENDING"
        slot.update(result=value, retain_until=now + s["hold_us"])
        return "CACHED"
    if op == "receive":
        now, generation, target_generation, tx, endpoint, payload = args
        if generation != s["client_generation"] or target_generation != s["server_generation"]:
            return "STALE_GENERATION"
        # This fixture fixes both node addresses and the requesting endpoint.
        # Never evict a handler in progress, even if it has run longer than hold_us.
        slot = s["slot"]
        if slot and slot["result"] is not None and now > slot["retain_until"]:
            slot = s["slot"] = None
        if slot:
            if slot["tx"] != tx:
                return "BACKPRESSURE"
            if slot["endpoint"] != endpoint or slot["payload"] != payload:
                return "CONFLICT"
            return "IN_PROGRESS" if slot["result"] is None else ["REPLAY", slot["result"]]
        s["slot"] = {"tx": tx, "endpoint": endpoint, "payload": payload, "result": None}
        s["dispatches"] += 1
        return "DISPATCH"
    raise ValueError(op)


def rpc_client(s, op, args):
    if op == "submit":
        if s["pending"] is not None:
            return "BUSY"
        s["pending"] = {"key": args[:4], "deadline_us": args[4]}
        return "ACCEPTED"
    if op == "cancel" or op == "timeout":
        if s["pending"] is None:
            return "NO_PENDING"
        s["pending"] = None
        s["callbacks"] += 1
        return "CANCELLED" if op == "cancel" else "TIMED_OUT"
    if op == "reply":
        # (requester generation, transaction, responder generation, service endpoint)
        if s["pending"] is None or s["pending"]["key"] != args[1:]:
            return "UNMATCHED"
        if args[0] >= s["pending"]["deadline_us"]:
            return "EXPIRED"
        s["pending"] = None
        s["callbacks"] += 1
        return "COMPLETED"
    raise ValueError(op)


def event_ack(s, op, args):
    if not s["pending"]:
        return "IGNORED"
    if op == "retry":
        return ["SEND_AGAIN", s["identity"]]
    if op == "ack":
        peer_generation, message, stage = args
        if peer_generation != s["peer_generation"] or message != s["identity"]:
            return "UNMATCHED"
        if stage != "DELIVERED":
            return "WAIT"
        s["pending"] = False
        s["callbacks"] += 1
        return "COMPLETED"
    raise ValueError(op)


def stream_credit(s, op, args):
    if op == "restart":
        s["online"] = False
        s["bytes_hex"] = s["bytes_hex"][:2 * s["committed"]]
        s["credit"] = s["committed"]
        return "CLOSED"
    if op == "resume":
        generation, transfer, content = args
        if (s["online"] or generation in (0, s["generation"]) or
                [transfer, content] != [s["transfer"], s["content"]]):
            return "REFUSED"
        s.update(generation=generation, online=True)
        return ["RESUMED", s["committed"]]
    if not s["online"]:
        return "CLOSED"
    prefix = bytes.fromhex(s["bytes_hex"])
    if op == "grant":
        limit, = args
        if not s["credit"] <= limit <= len(prefix) + s["window"]:
            return "INVALID_CREDIT"
        s["credit"] = limit
        return "CREDIT"
    if op == "checkpoint":
        offset, = args
        if not s["committed"] <= offset <= len(prefix):
            return "REFUSED"
        s["committed"] = offset
        return "COMMITTED"
    if op == "data":
        generation, offset, encoded = args
        if generation != s["generation"]:
            return "STALE_GENERATION"
        block = bytes.fromhex(encoded)
        end = offset + len(block)
        if not block:
            return "EMPTY"
        if end <= len(prefix):
            # All accepted bytes in this small vector remain available for comparison.
            return ["ACK", len(prefix)] if prefix[offset:end] == block else "CONFLICT"
        if offset != len(prefix):
            return ["EXPECT_OFFSET", len(prefix)]
        if end > s["credit"]:
            return "NO_CREDIT"
        s["bytes_hex"] = (prefix + block).hex()
        return ["ACK", end]
    raise ValueError(op)


def dma_lifetime(s, op, args):
    if op == "borrow":
        if s["state"] != "ACTIVE" or s["loan"] is not None:
            return "REFUSED"
        s["loan"] = [s["generation"], args[0]]
        s["pending"] = True
        return "ACCEPTED"
    if op == "quiesce":
        s["state"] = "QUIESCING"
        return "GATE_CLOSED"
    if op == "cancel":
        if not s["pending"]:
            return "NO_PENDING"
        s["pending"] = False
        s["terminals"] += 1
        return "CANCELLED_HELD" if s["loan"] is not None else "CANCELLED"
    if op == "sibling":
        s["sibling_delivered"] += 1
        return "DELIVERED"
    if op == "sync_irq":
        s["irq_quiet"] = True
        return "SYNCED"
    if op == "driver_read":
        return "HELD" if s["loan"] == args else "NO_LOAN"
    if op == "last_access":
        if s["loan"] != args:
            return "IGNORED"
        s["loan"] = None
        s["releases"] += 1
        return "RELEASED"
    if op == "drain":
        if s["state"] != "QUIESCING" or not s["irq_quiet"] or s["loan"] is not None or s["pending"]:
            return "BUSY"
        s["state"] = "DRAINED"
        return "DRAINED"
    if op == "unbind":
        if s["state"] != "DRAINED":
            return "BUSY"
        s["state"] = "UNBOUND"
        return "UNBOUND"
    if op == "bind":
        if s["state"] != "UNBOUND" or args[0] in (0, s["generation"]):
            return "REFUSED"
        s.update(state="ACTIVE", generation=args[0], irq_quiet=False)
        return "BOUND"
    raise ValueError(op)


def pool_reserve(s, op, args):
    node, traffic = args
    if op != "take":
        raise ValueError(op)
    if s["used"][node] >= s["quotas"][node]:
        return "NODE_QUOTA"
    pool = traffic if s["free"].get(traffic, 0) else "shared"
    if s["free"][pool] == 0:
        return "FULL"
    s["used"][node] += 1
    s["free"][pool] -= 1
    return ["TAKEN", pool]


def security_lease(s, op, args):
    if op == "open":
        counter, authentic = args
        if not authentic:
            return "BAD_AUTH"
        high = s["rx_high"]
        if counter <= high:
            age = high - counter
            if age >= s["rx_width"]:
                return "TOO_OLD"
            if s["rx_bits"] & (1 << age):
                return "DUPLICATE"
            s["rx_bits"] |= 1 << age
        else:
            shift = counter - high
            mask = (1 << s["rx_width"]) - 1
            s["rx_bits"] = 1 if shift >= s["rx_width"] else ((s["rx_bits"] << shift) & mask) | 1
            s["rx_high"] = counter
        return "OPENED"
    if op == "reserve":
        count, persisted = args
        end = s["durable_end"] + count
        if not persisted or count <= 0 or end > s["limit"] or s["cursor"] != s["end"]:
            return "REFUSED"
        s.update(cursor=s["durable_end"], end=end, durable_end=end)
        return "LEASED"
    if op == "restart":
        s.update(cursor=s["durable_end"], end=s["durable_end"])
        return "RECOVERED"
    if op == "rename_key":
        s["key_id"] = args[0]
        return "SAME_KEY_MATERIAL"
    if op == "seal":
        if s["cursor"] == s["end"]:
            return "NO_NONCE"
        counter = s["cursor"]
        s["cursor"] += 1
        return ["SEALED", counter]
    raise ValueError(op)


def route_admission(s, op, args):
    if op == "offer":
        mtu, preserves_e2e, age_bound = args
        if not preserves_e2e or mtu < s["pdu_bytes"] or age_bound is None or age_bound >= s["age_limit"]:
            return "REFUSED"
        s["path_admitted"] = True
        return "ADMITTED"
    if op == "transit":
        hops, = args
        if hops == 0 or not s["path_admitted"]:
            return "NO_ROUTE"
        s["outgoing_hops"] = hops - 1
        return "QUEUED"
    if op == "submit":
        has_room, = args
        if s["outgoing_hops"] is None:
            return "EMPTY"
        if not has_room:
            return "BUSY"
        hops = s["outgoing_hops"]
        s["outgoing_hops"] = None
        return ["FORWARDED", hops]
    if op == "local":
        hops, authorized = args
        return "DELIVERED" if authorized else "DENIED"
    raise ValueError(op)


RULES = {
    "SAMPLE-ORDER": sample_order,
    "RPC-HISTORY": rpc_history,
    "RPC-CLIENT": rpc_client,
    "EVENT-ACK": event_ack,
    "STREAM-CREDIT": stream_credit,
    "LIFETIME-DMA": dma_lifetime,
    "POOL-RESERVE": pool_reserve,
    "SECURITY-LEASE": security_lease,
    "ROUTE-ADMISSION": route_admission,
}


def verify(path):
    fixtures = json.loads(path.read_text(encoding="utf-8"))
    ids = [case["id"] for case in fixtures["vectors"]]
    if fixtures["format"] != 1 or len(ids) != len(set(ids)) or set(ids) != set(RULES):
        raise ValueError("expected one trace for every M0 contract rule")
    count = 0
    for case in fixtures["vectors"]:
        state = case["initial"]
        if not case["steps"] or not case["final"]:
            raise ValueError(f"{case['id']}: missing steps or observable final state")
        for index, (op, args, expected) in enumerate(case["steps"], 1):
            if op not in case["args"] or len(args) != len(case["args"][op]):
                raise ValueError(f"{case['id']} step {index}: unknown operation or argument count")
            actual = RULES[case["id"]](state, op, args)
            if actual != expected:
                raise ValueError(f"{case['id']} step {index} {op}: expected {expected!r}, got {actual!r}")
            count += 1
        for field, expected in case["final"].items():
            if state[field] != expected:
                raise ValueError(f"{case['id']} final {field}: expected {expected!r}, got {state[field]!r}")
    print(f"{len(ids)} contract traces, {count} transitions")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", nargs="?", type=Path, default=Path(__file__).with_name("contracts.json"))
    verify(parser.parse_args().file)
