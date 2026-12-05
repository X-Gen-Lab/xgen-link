#!/usr/bin/env python3
"""Verify a board qualification manifest and the bench records it references."""

import argparse
import csv
import hashlib
import json
import re
import struct
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

VERSION = 1
U64_MAX = (1 << 64) - 1
EVENT_COLUMNS = ("scenario", "trial", "time_us", "event", "board", "value")


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def text(value, name):
    require(isinstance(value, str) and bool(value.strip()), f"{name}: expected text")
    return value


def number(value, name, minimum=0, maximum=U64_MAX):
    require(type(value) is int and minimum <= value <= maximum, f"{name}: integer outside range")
    return value


def decimal(value, name):
    require(value.isascii() and value.isdecimal(), f"{name}: expected an unsigned decimal")
    return number(int(value), name)


def sequence(items, name):
    require(isinstance(items, list) and items, f"{name}: expected a nonempty array")
    return items


def by_name(items, key, subject):
    require(isinstance(items, list), f"{subject}: expected an array")
    result = {}
    for item in items:
        name = text(item[key], f"{subject} {key}")
        require(name not in result, f"{subject}: duplicate {name!r}")
        result[name] = item
    return result


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, f"duplicate JSON field {key!r}")
        result[key] = value
    return result


def read_json(path):
    with path.open(encoding="utf-8") as file:
        return json.load(file, object_pairs_hook=unique_object)


def digest(path):
    sha = hashlib.sha256()
    with path.open("rb") as file:
        for block in iter(lambda: file.read(65536), b""):
            sha.update(block)
    return sha.hexdigest()


class Evidence:
    def __init__(self, directory):
        self.directory = directory.resolve(strict=True)
        require(self.directory.is_dir(), "evidence location is not a directory")
        self.files = {}

    def verified(self, descriptor):
        name = text(descriptor["file"], "evidence file")
        expected = text(descriptor["sha256"], "evidence digest")
        require(re.fullmatch(r"[0-9a-f]{64}", expected), f"{name}: invalid SHA-256")
        relative = Path(name)
        require(not relative.is_absolute() and ".." not in relative.parts, f"{name}: unsafe relative path")
        path = (self.directory / relative).resolve(strict=True)
        require(path.is_relative_to(self.directory) and path.is_file() and path.stat().st_size,
                f"{name}: expected a nonempty file inside the evidence directory")
        prior = self.files.get(path)
        if prior:
            require(prior == expected, f"{name}: conflicting digests")
        else:
            require(digest(path) == expected, f"{name}: SHA-256 mismatch")
            self.files[path] = expected
        return path


@dataclass(frozen=True)
class Event:
    time_us: int
    kind: str
    board: str
    value: str


def capture_events(path, boards, bounds):
    trials = {}
    with path.open(newline="", encoding="utf-8") as file:
        reader = csv.DictReader(file, strict=True)
        require(reader.fieldnames == list(EVENT_COLUMNS), "invalid event CSV columns")
        previous = bounds[0]
        for line, row in enumerate(reader, 2):
            require(None not in row and all(v is not None for v in row.values()),
                    f"event line {line}: malformed columns")
            timestamp = decimal(row["time_us"], f"event line {line} timestamp")
            require(previous <= timestamp <= bounds[1], f"event line {line}: capture order or range")
            previous = timestamp
            board = text(row["board"], f"event line {line} board")
            require(board in boards or board == "instrument", f"event line {line}: unknown board {board!r}")
            trial = text(row["trial"], f"event line {line} trial")
            name = text(row["scenario"], f"event line {line} scenario")
            event = Event(timestamp, text(row["event"], f"event line {line} event"), board, row["value"])
            trials.setdefault(name, {}).setdefault(trial, []).append(event)
    return trials


def order(events, names):
    observed = tuple(event.kind for event in events)
    require(observed == names, f"event order or multiplicity {observed!r}, expected {names!r}")


def elapsed(first, last, error):
    return last.time_us - first.time_us + 2 * error


def access_fence(first, last, error):
    require(first.time_us + 2 * error < last.time_us,
            f"{first.kind} and {last.kind} overlap at the declared clock precision")


def board_is(event, board):
    require(event.board == board, f"{event.kind}: expected observation from {board!r}")


def verify_control(plan, events, error):
    adopted = plan["result"] == "adopt"
    require(adopted or plan["result"] == "expire", "control result must be adopt or expire")
    order(events, ("sample", "tx_submit", "bus_start", "bus_end", "rx_anchor", plan["result"]))
    source, tx, bus_start, bus_end, anchor, final = events
    for event in (source, tx):
        board_is(event, plan["source"])
    for event in (anchor, final):
        board_is(event, plan["target"])
    for event in (bus_start, bus_end):
        board_is(event, "instrument")
    require(text(source.value, "sample identity") == final.value, "sample identity changed at adoption")
    limit = number(plan["lifespan_us"], "sample lifespan", 1)
    deadline = number(plan["deadline_us"], "control deadline", 1)
    age = elapsed(source, final, error)
    require((age < limit) == adopted, f"{final.kind}: source-age upper bound {age}, lifespan {limit}")
    require(not adopted or age < deadline, f"adoption upper bound {age} reaches deadline {deadline}")
    return {"source_age_upper_us": age, "lifespan_us": limit, "deadline_us": deadline,
            "result": plan["result"]}


def verify_link(plan, events, error):
    order(events, ("cut", "detected", "response", "readmitted", "recovered"))
    cut, detected, response, readmitted, recovered = events
    board_is(cut, "instrument")
    board_is(detected, plan["monitor"])
    board_is(response, "instrument")
    board_is(readmitted, plan["router"])
    board_is(recovered, plan["monitor"])
    require(response.value == text(plan["response"], "required physical response"),
            "observed physical response differs from the product requirement")
    require(cut.value == detected.value == text(plan["primary"], "expected primary") and
            readmitted.value == recovered.value == text(plan["backup"], "permitted alternate") and
            cut.value != readmitted.value,
            "recovery used a different or unadmitted path")
    access_fence(readmitted, recovered, error)
    result = {}
    for endpoint, name in ((detected, "detection_us"), (response, "response_us"),
                           (recovered, "recovery_us")):
        duration = elapsed(cut, endpoint, error)
        limit = number(plan[name], name, 1)
        require(duration <= limit, f"{name}: upper bound {duration} exceeds {limit}")
        result[name] = {"upper_us": duration, "limit_us": limit}
    result["response"] = response.value
    result["backup"] = recovered.value
    return result


def verify_ownership(plan, events, error):
    expected = ("borrow", "stop", "irq_drained", "last_access", "release", "reuse",
                "old_completion_rejected")
    if len(events) == len(expected) and events[2].kind == "last_access":
        order(events, (*expected[:2], "last_access", "irq_drained", *expected[4:]))
        borrow, stop, last, drained, release, reuse, rejected = events
    else:
        order(events, expected)
        borrow, stop, drained, last, release, reuse, rejected = events
    for event in events:
        board_is(event, plan["board"])
    ticket = text(borrow.value, "borrow ticket")
    require(all(e.value == ticket for e in (stop, drained, last, release, rejected)),
            "old ticket changed before retirement")
    require(text(reuse.value, "new ticket") != ticket, "ticket reused across binding generations")
    access_fence(last, release, error)
    access_fence(drained, release, error)
    access_fence(release, reuse, error)
    access_fence(reuse, rejected, error)
    upper = elapsed(stop, release, error)
    limit = number(plan["drain_us"], "drain deadline", 1)
    require(upper <= limit, f"driver drain upper bound {upper} exceeds {limit}")
    return {"drain_upper_us": upper, "limit_us": limit, "released": 1}


def verify_rpc(plan, events, error):
    order(events, ("request", "effect", "first_reply", "reply_lost", "retry", "cached_reply", "completed"))
    request, effect, first, lost, retry, cached, completion = events
    for event in (request, retry, completion):
        board_is(event, plan["client"])
    for event in (effect, first, cached):
        board_is(event, plan["server"])
    board_is(lost, "instrument")
    require(text(request.value, "request identity and bytes") == retry.value == effect.value,
            "transaction identity or original request changed")
    require(text(first.value, "reply identity and bytes") == lost.value == cached.value == completion.value,
            "reply or cached result changed")
    upper = elapsed(request, completion, error)
    limit = number(plan["deadline_us"], "transaction deadline", 1)
    require(upper < limit, f"RPC delivery upper bound {upper} reaches {limit}")
    return {"completion_upper_us": upper, "deadline_us": limit, "effects": 1, "completions": 1}


def lease(event):
    fields = event.value.split(":")
    require(len(fields) == 2, f"{event.kind}: expected half-open FIRST:LIMIT")
    first, limit = [decimal(item, event.kind) for item in fields]
    require(first < limit, f"{event.kind}: empty durable range")
    return first, limit


def verify_security(plan, events, error):
    order(events, ("lease_committed", "seal", "accepted", "power_cut", "restarted",
                   "rx_closed", "restore_floor", "replay_rejected", "lease_committed",
                   "seal", "accepted", "store_error", "seal_rejected"))
    before, sent, accepted, cut, reboot, closed, floor, replay, after, resumed,         delivered, store_error, denied = events
    for event in (before, sent, after, resumed, store_error, denied):
        board_is(event, plan["sender"])
    for event in (accepted, closed, floor, replay, delivered):
        board_is(event, plan["receiver"])
    board_is(cut, "instrument")
    board_is(reboot, plan["sender"])
    access_fence(before, sent, error)
    access_fence(after, resumed, error)
    first, limit = lease(before)
    start, end = lease(after)
    original = decimal(sent.value, "first nonce counter")
    recovered = decimal(resumed.value, "recovered nonce counter")
    receive_floor = decimal(floor.value, "trusted RX floor")
    require(first <= original < limit <= start <= recovered < end, "durable nonce ranges reused or bypassed")
    require(limit <= receive_floor <= recovered, "RX reopen can admit records from the old reserve")
    require(original == decimal(accepted.value, "first accepted counter") ==
            decimal(replay.value, "rejected replay counter") and
            recovered == decimal(delivered.value, "recovery's accepted counter"),
            "receive/replay counter differs from captured seal")
    require(denied.value == "storage", "send failure did not fence the unproved store")
    return {"key_namespace": text(plan["key_namespace"], "key namespace"),
            "prefix": number(plan["prefix"], "nonce prefix", maximum=(1 << 32) - 1),
            "leases": [[first, limit], [start, end]], "rejected_replay": original,
            "resumed_counter": recovered}


CHECKS = {"control": verify_control, "link": verify_link, "ownership": verify_ownership,
          "rpc": verify_rpc, "security": verify_security}


def elf_machine(path):
    with path.open("rb") as file:
        header = file.read(64)
    require(header[:4] == b"\x7fELF" and len(header) >= 52 and
            header[4] in (1, 2) and header[5] in (1, 2) and header[6] == 1,
            f"{path.name}: invalid ELF identification")
    width = 52 if header[4] == 1 else 64
    endian = "<" if header[5] == 1 else ">"
    require(len(header) >= width and
            struct.unpack_from(endian + "H", header, 40 if width == 52 else 52)[0] == width,
            f"{path.name}: missing ELF header")
    return struct.unpack_from(endian + "H", header, 18)[0]


def resource_usage(board, evidence):
    board_name = text(board["id"], "board id")
    require(board_name != "instrument", "instrument is reserved for external acquisition")
    identification = {key: text(board[key], f"{board_name} {key}")
                      for key in ("model", "revision", "serial", "toolchain", "build_options")}
    identification["clock_hz"] = number(board["clock_hz"], f"{board_name} clock frequency", 1)
    identification["elf_machine"] = number(board["elf_machine"], f"{board_name} ELF machine", 1, 65535)
    image = evidence.verified(board["elf"])
    require(elf_machine(image) == identification["elf_machine"],
            f"{board_name}: firmware ELF architecture differs from the manifest")
    link_map = evidence.verified(board["map"])
    measurements = evidence.verified(board["resources"])
    require(len({image, link_map, measurements}) == 3,
            f"{board_name}: firmware, map and measurements must be separate files")
    identification.update({"firmware_sha256": evidence.files[image],
                           "map_sha256": evidence.files[link_map],
                           "resources_sha256": evidence.files[measurements]})
    observed = read_json(measurements)
    flash = number(observed["flash_bytes"], f"{board_name} linked flash", 1)
    flash_capacity = number(board["flash_capacity_bytes"], f"{board_name} flash capacity", 1)
    require(flash <= flash_capacity, f"{board_name}: flash limit exceeded")
    limits = by_name(sequence(board["regions"], f"{board_name} memory regions"), "name", "memory region")
    samples = by_name(observed["regions"], "name", "observed memory region")
    require(samples.keys() == limits.keys(), f"{board_name}: missing or unexpected measured regions")
    regions = {}
    for name, region in limits.items():
        total = number(region["capacity_bytes"], f"{name} capacity", 1)
        sample = samples[name]
        accounted = {key: number(sample[key], f"{name} {key}")
                     for key in ("static_bytes", "driver_extra_bytes", "peak_dynamic_bytes")}
        accounted.update({key: number(region[key], f"{name} {key}")
                          for key in ("application_reserved_bytes", "margin_bytes")})
        used = sum(accounted.values())
        reserves = by_name(region["stacks"], "owner", f"{name} stack")
        observed_stacks = by_name(sample["stacks"], "owner", f"{name} observed stack")
        require(reserves.keys() == observed_stacks.keys(), f"{name}: incomplete stack observations")
        stacks = {}
        for owner, reserve in reserves.items():
            reserved = number(reserve["reserved_bytes"], f"{owner} reserved stack", 1)
            observed_stack = number(observed_stacks[owner]["observed_bytes"], f"{owner} observed stack", 1)
            extra = number(reserve["additional_irq_bytes"], f"{owner} extra nested IRQ stack")
            maximum = observed_stack + extra
            require(maximum <= reserved, f"{name} {owner}: stack {maximum} exceeds reserve {reserved}")
            used += reserved
            stacks[owner] = {"reserved_bytes": reserved, "observed_bytes": observed_stack,
                             "additional_irq_bytes": extra}
        require(used <= total, f"{board_name}/{name}: required SRAM {used} exceeds {total}")
        regions[name] = {"capacity_bytes": total, **accounted, "stacks": stacks,
                         "committed_bytes": used, "unallocated_bytes": total - used}
    require(any(region["stacks"] for region in regions.values()), f"{board_name}: missing stack record")
    return {**identification, "flash_bytes": flash, "flash_capacity_bytes": flash_capacity, "regions": regions}


def qualify(manifest, directory, allow_fixture=False):
    plan = read_json(manifest)
    require(number(plan["format"], "manifest format") == VERSION, "unsupported manifest format")
    mode = plan["mode"]
    require(mode == ("fixture" if allow_fixture else "physical"),
            "fixture evidence is reserved for the self-test and fixture mode")
    deployment = text(plan["deployment"], "deployment")
    commit = text(plan["revision"], "firmware source revision")
    require(re.fullmatch(r"[0-9a-f]{40}", commit), "expected a full Git commit")
    evidence = Evidence(directory)
    capture = plan["capture"]
    capture_details = {key: text(capture[key], f"capture {key}")
                       for key in ("instrument", "clock_reference", "load")}
    raw = evidence.verified(capture["raw"])
    calibration = evidence.verified(capture["calibration"])
    first = number(capture["first_us"], "capture start")
    last = number(capture["last_us"], "capture end", first + 1)
    uncertainty = number(capture["max_event_error_us"], "capture error")
    resources = {}
    for board in sequence(plan["boards"], "boards"):
        board_id = text(board["id"], "board id")
        require(board_id not in resources, f"duplicate board {board_id}")
        resources[board_id] = resource_usage(board, evidence)
    csv_path = evidence.verified(capture["events"])
    require(len({raw, calibration, csv_path}) == 3,
            "raw capture, calibration and event projection must be separate files")
    trials = capture_events(csv_path, resources, (first, last))
    scenarios = {}
    namespaces = {}
    for scenario in sequence(plan["scenarios"], "scenarios"):
        name = text(scenario["id"], "scenario id")
        require(name not in scenarios, f"duplicate scenario {name}")
        kind = text(scenario["kind"], f"{name} kind")
        require(kind in CHECKS, f"unknown scenario kind {kind!r}")
        runs = trials.pop(name, {})
        require(len(runs) >= number(scenario["min_trials"], f"{name} minimum trials", 1),
                f"{name}: missing recorded trials")
        results = {}
        for trial, events in runs.items():
            try:
                outcome = CHECKS[kind](scenario, events, uncertainty)
                if kind == "security":
                    namespace = (outcome["key_namespace"], outcome["prefix"])
                    ranges = namespaces.setdefault(namespace, [])
                    for start, stop in outcome["leases"]:
                        require(not any(start < hi and lo < stop for lo, hi in ranges),
                                "overlapping durable reservations in one nonce namespace")
                        ranges.append((start, stop))
                results[trial] = outcome
            except (KeyError, ValueError) as error:
                raise ValueError(f"{name}/{trial}: {error}") from error
        scenarios[name] = {"kind": kind, "trials": results}
    require(not trials, f"undeclared scenarios in acquisition: {sorted(trials)}")
    capture_details.update(first_us=first, last_us=last, max_event_error_us=uncertainty)
    capture_details.update(raw_sha256=evidence.files[raw], calibration_sha256=evidence.files[calibration],
                           events_sha256=evidence.files[csv_path])
    evidence_kind = "fixture-verified" if allow_fixture else "physical-evidence-accepted"
    report = {"format": VERSION, "mode": mode, "deployment": deployment, "revision": commit,
              "result": evidence_kind, "manifest_sha256": digest(manifest), "capture": capture_details,
              "resources": resources, "scenarios": scenarios,
              "artifacts": {path.relative_to(evidence.directory).as_posix(): hash_
                            for path, hash_ in sorted(evidence.files.items())}}
    return report, evidence.files


def write_report(path, report):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent, prefix=".xlink-hil-") as scratch:
        temporary = Path(scratch) / path.name
        temporary.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        temporary.replace(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path, nargs="?")
    parser.add_argument("--evidence", type=Path, help="directory containing the captured artifacts")
    parser.add_argument("--output", type=Path, help="qualification report to write on success")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--fixture", action="store_true", help="verify a synthetic fixture as fixture evidence")
    modes.add_argument("--self-test", action="store_true", help="run the synthetic positive and negative evidence cases")
    args = parser.parse_args()
    try:
        if args.self_test:
            require(args.manifest is None and args.evidence is None and args.output is None,
                    "self-test uses its own temporary evidence")
            from self_test import self_test
            self_test()
            return
        require(args.manifest is not None and args.evidence is not None and args.output is not None,
                "a manifest, --evidence and --output are required")
        report, protected = qualify(args.manifest, args.evidence, args.fixture)
        require(args.output.resolve() not in {args.manifest.resolve(), *protected},
                "report cannot overwrite input or captured evidence")
        write_report(args.output, report)
        print(f"Verified {report['mode']} observations for {len(report['scenarios'])} scenarios: {args.output}")
    except (ValueError, OSError, KeyError, TypeError, csv.Error) as error:
        sys.exit(f"qualification: {error}")


if __name__ == "__main__":
    main()
