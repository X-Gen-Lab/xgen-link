"""Exercise the M1 protection and clock research profiles with fixed expectations."""

import json
from pathlib import Path
import struct
import sys
import unittest

from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305

DIRECTORY = Path(__file__).resolve().parent
M0 = DIRECTORY.parents[2] / "docs" / "specification" / "vectors"
sys.path.insert(0, str(M0))
from check_encoding import Rejected, canonical, crc32c

from protection import (
    CLEAR, END, HOP, RECORD_LIMIT, Association, Invalid, Issuer, LeaseStore,
    ReplayWindow, envelope, open_record, route_end, seal, source_time, split,
)
from time_bounds import ClockMap, NoEvidence, adopt, scheduled, t2_upper


V = json.loads((DIRECTORY / "vectors.json").read_text())
FIXTURES = json.loads((M0 / "encoding.json").read_text())
SAMPLE = bytes.fromhex(next(c["pdu"] for c in FIXTURES["canonical"] if c["case"] == "sample"))
PEERS = {(domain, node): generation for domain, node, generation in FIXTURES["active_generations"]}


def validate(pdu):
    return canonical(pdu, {}, PEERS, FIXTURES)


def association(name):
    v = V["associations"][name]
    return Association(v["scope"], v["id"], bytes.fromhex(v["key"]), v["prefix"])


def replace_in_envelope(raw, index, mask):
    hops, body = split(raw)
    modified = bytearray(body)
    modified[index] ^= mask
    return envelope(hops, modified)


class ProtectionExperiment(unittest.TestCase):
    def test_standard_known_answer(self):
        v = V["rfc8439_section_2_8_2"]
        aead = ChaCha20Poly1305(bytes.fromhex(v["key"]))
        nonce, aad = bytes.fromhex(v["nonce"]), bytes.fromhex(v["aad"])
        sealed = bytes.fromhex(v["ciphertext"] + v["tag"])
        self.assertEqual(aead.encrypt(nonce, v["text"].encode("ascii"), aad), sealed)
        self.assertEqual(aead.decrypt(nonce, sealed, aad), v["text"].encode("ascii"))

    def test_three_representations_and_relay(self):
        plain = envelope(1, SAMPLE)
        self.assertEqual(plain, bytes.fromhex(V["expected_records"]["clear"]))
        self.assertEqual(open_record(plain, CLEAR, validate, trusted=True), SAMPLE)
        with self.assertRaises(Invalid):
            open_record(plain, CLEAR, validate, trusted=False)
        before, after, end = (association(k) for k in ("hop_first", "hop_second", "end"))
        for profile, sa in (("hop", before), ("end", end)):
            raw = seal(SAMPLE, 1, sa, 10)
            self.assertEqual(raw, bytes.fromhex(V["expected_records"][profile]))
            self.assertEqual(open_record(raw, sa.scope, validate, sa, ReplayWindow(sa, 0)), SAMPLE)
        endpoint_record = bytes.fromhex(V["expected_records"]["end"])
        switched = route_end(endpoint_record)
        self.assertEqual(switched, bytes.fromhex(V["expected_records"]["end_forwarded"]))
        self.assertEqual(split(switched)[1], split(endpoint_record)[1])
        self.assertEqual(open_record(switched, END, validate, end, ReplayWindow(end, 0)), SAMPLE)
        with self.assertRaises(Invalid):
            route_end(switched)
        with self.assertRaises(Invalid):
            route_end(replace_in_envelope(endpoint_record, 13 + 17, 0x80))
        with self.assertRaises(Invalid):
            open_record(route_end(replace_in_envelope(endpoint_record, 13 + 6, 1)),
                        END, validate, end, ReplayWindow(end, 0))

        first = bytes.fromhex(V["expected_records"]["hop"])
        hops, body = split(first)
        with self.assertRaises(Invalid):
            open_record(envelope(hops - 1, body), HOP, validate, before, ReplayWindow(before, 0))
        verified = open_record(first, HOP, validate, before, ReplayWindow(before, 0))
        second = seal(verified, hops - 1, after, 0)
        self.assertEqual(second, bytes.fromhex(V["expected_records"]["hop_resealed"]))
        self.assertEqual(open_record(second, HOP, validate, after, ReplayWindow(after, 0)), SAMPLE)
        for wrong in (plain, first, second):
            with self.assertRaises(Invalid):
                open_record(wrong, END, validate, end, ReplayWindow(end, 0), trusted=True)

    def test_bounds_identity_and_replay_order(self):
        sa = association("end")
        window = ReplayWindow(sa, 0)
        first = seal(SAMPLE, 1, sa, 10)
        self.assertEqual(open_record(first, END, validate, sa, window), SAMPLE)
        high = seal(SAMPLE, 1, sa, 50)
        # Mutate the scope, SA, counter, source, destination, both generations,
        # payload or tag, then repair the link CRC to exercise the endpoint.
        for index in (0, 1, 5, 13 + 6, 13 + 8, 13 + 18, 13 + 26, 13 + 38, -1):
            with self.subTest(index=index), self.assertRaises(Invalid):
                open_record(replace_in_envelope(high, index, 1), END, validate, sa, window)
            self.assertEqual((window.high, window.seen), (10, 1))

        for offset in (6, 8, 10, 12, 18, 26):
            body = bytearray(SAMPLE[:-4])
            body[offset] ^= 1
            wrong = bytes(body) + struct.pack("<I", crc32c(body))
            with self.subTest(offset=offset), self.assertRaises(Rejected):
                open_record(seal(wrong, 1, sa, 100 + offset), END, validate, sa, window)
            self.assertEqual((window.high, window.seen), (10, 1))
        for wrong in (b"", first[:20], first[:-1], first + bytes(RECORD_LIMIT), envelope(1, b"\xd2")):
            with self.assertRaises(Invalid):
                open_record(wrong, END, validate, sa, window)
        for counter, allowed in ((9, True), (9, False), (2, False), (3, True), (50, True), (10, False)):
            record = seal(SAMPLE, 1, sa, counter)
            if allowed:
                self.assertEqual(open_record(record, END, validate, sa, window), SAMPLE)
            else:
                with self.assertRaises(Invalid):
                    open_record(record, END, validate, sa, window)

    def test_delivery_after_authentication_and_replay(self):
        sa = association("end")
        tx = Issuer(LeaseStore(sa.key, sa.prefix), 8)
        receiver = ReplayWindow(sa, 0)
        raw = tx.send(SAMPLE, 1, sa)
        applied = []
        for candidate in (replace_in_envelope(raw, -1, 2), raw, raw):
            try:
                applied.append(open_record(candidate, END, validate, sa, receiver))
            except Invalid:
                pass
        self.assertEqual(applied, [SAMPLE])
        wrong_number = Association(END, sa.number + 1, sa.key, sa.prefix)
        wrong_prefix = Association(END, sa.number, sa.key, sa.prefix + 1)
        wrong_secret = Association(END, sa.number, bytes(reversed(sa.key)), sa.prefix)
        for other in (wrong_number, wrong_prefix, wrong_secret):
            window = ReplayWindow(other, 0)
            with self.assertRaises(Invalid):
                open_record(raw, END, validate, other, window)
            self.assertIsNone(window.high)
        with self.assertRaises(Invalid):
            open_record(raw, END, validate, sa, ReplayWindow(wrong_prefix, 0))

    def test_authenticated_time_at_adoption(self):
        sa = association("end")
        timed_record = bytes.fromhex(V["expected_records"]["timed_end"])
        clock = ClockMap(V["exchange"], "directed")
        window = ReplayWindow(sa, 0)

        def require_stamp(pdu):
            validate(pdu)
            source_time(pdu)

        with self.assertRaises(Invalid):
            open_record(seal(SAMPLE, 1, sa, 10), END, require_stamp, sa, window)
        with self.assertRaises(Invalid):
            open_record(replace_in_envelope(timed_record, 13 + 38 + 2 + 4, 1),
                        END, require_stamp, sa, window)
        self.assertIsNone(window.high)
        pdu = open_record(timed_record, END, require_stamp, sa, window)
        epoch, source = source_time(pdu)
        self.assertEqual((epoch, source, len(timed_record)), (7, 20000, 94))
        self.assertEqual(validate(pdu), validate(SAMPLE))
        with self.assertRaises(NoEvidence):
            ClockMap(V["exchange"] | {"epoch": 8}, "directed").age(source, 26850, epoch, "locked", None, 0)
        for adopted_at, accepted in ((26850, True), (26900, False)):
            age = clock.age(source, adopted_at, epoch, "locked", None, 0)
            self.assertEqual(adopt(age[1], 5000), accepted)

    def test_counter_commit_and_recovery(self):
        sa = association("end")
        store = LeaseStore(sa.key, sa.prefix)
        tx = Issuer(store, 8)
        for fault, expected_limit in (("before", 0), ("after", 8)):
            with self.assertRaises(Invalid):
                tx.take(sa, fault=fault)
            self.assertEqual(store.limit, expected_limit)
            tx = Issuer(store, 8)
        self.assertEqual([tx.take(sa), tx.take(sa)], [8, 9])
        self.assertEqual(tx.take(sa), 10)  # Driver cancellation burns this nonce.
        tx = Issuer(store, 8)
        alias = Association(sa.scope, sa.number + 1, sa.key, sa.prefix)
        self.assertEqual(tx.take(alias), 16)
        with self.assertRaises(Invalid):
            tx.take(association("hop_first"))
        near_end = LeaseStore(sa.key, sa.prefix, limit=(1 << 64) - 8)
        with self.assertRaises(Invalid):
            Issuer(near_end, 8).take(sa)
        self.assertEqual(near_end.writes, 0)
        unusable = LeaseStore(sa.key, sa.prefix, healthy=False)
        with self.assertRaises(Invalid):
            Issuer(unusable, 1).take(sa)

        # RX reboots with ingress closed. Peer stops sending, discards its lease
        # and attests its durable limit. The replacement issue starts there.
        closed = ReplayWindow(sa, None)
        retired = seal(SAMPLE, 1, sa, 16)
        with self.assertRaises(Invalid):
            open_record(retired, END, validate, sa, closed)
        resumed = ReplayWindow(sa, store.limit)
        tx = Issuer(store, 8)
        with self.assertRaises(Invalid):
            open_record(retired, END, validate, sa, resumed)
        current = tx.take(sa)
        self.assertEqual(current, 24)
        self.assertEqual(open_record(seal(SAMPLE, 1, sa, current), END, validate, sa, resumed), SAMPLE)

    def test_charged_bytes_and_writes(self):
        for profile, expected in V["record_budget"].items():
            raw = bytes.fromhex(V["expected_records"][profile])
            self.assertEqual([len(raw), RECORD_LIMIT - len(raw), RECORD_LIMIT - len(raw) + 4], expected)
        for row in V["lease_workload"]:
            sa = association("end")
            store = LeaseStore(sa.key, sa.prefix)
            tx = Issuer(store, row["lease"])
            for expected in range(row["operations"]):
                self.assertEqual(tx.take(sa), expected)
            self.assertEqual([store.writes, store.limit], [row["writes"], row["persisted_limit"]])


class ClockExperiment(unittest.TestCase):
    def test_mapping_ages(self):
        for case in V["clock_cases"]:
            with self.subTest(case=case["name"]):
                capture = V["exchange"] | case.get("exchange", {})
                try:
                    clock = ClockMap(capture, case["mode"])
                    if "interval" in case:
                        self.assertEqual([clock.lower, clock.upper], case["interval"])
                    span = clock.age(case["sample"], case["now"], case.get("epoch", capture["epoch"]),
                                     case.get("quality", "locked"), case.get("hold_us"), case.get("reading_error", 0))
                    result = [*span, adopt(span[1], case.get("limit", 5000))]
                except NoEvidence:
                    result = "no_evidence"
                self.assertEqual(result, case["expect"])

    def test_directed_envelope_covers_physical_cases(self):
        fixture = V["exchange"]
        # Independent forward model. Every observed set of four stamps must
        # contain the true offset at the calibration instant in both profiles.
        for delay_f in range(700, 901, 10):
            for delay_r in range(100, 301, 10):
                for error_f, error_r in ((0, 0), (-5, 5), (5, -5)):
                    t1, offset, dwell = 10000, 2000, 20
                    t2 = t1 + delay_f + offset
                    t3 = t2 + dwell
                    t4 = t1 + delay_f + dwell + delay_r
                    capture = fixture | {"stamps": [t1, t2 + error_f, t3 + error_r, t4],
                                         "pair_error": 5}
                    for mode in ("rtt", "directed"):
                        clock = ClockMap(capture, mode)
                        self.assertLessEqual(clock.lower, offset)
                        self.assertGreaterEqual(clock.upper, offset)

    def test_path_and_gate(self):
        for prefix, anchor, now, error, limit, expected in V["t2"]:
            with self.subTest(prefix=prefix, anchor=anchor, now=now):
                try:
                    upper = t2_upper(prefix, anchor, now, error)
                    outcome = [upper, adopt(upper, limit)]
                except NoEvidence:
                    outcome = "no_evidence"
                self.assertEqual(outcome, expected)
        for case in V["gates"]:
            capture = V["exchange"] | case.get("exchange", {})
            with self.subTest(gate=case["name"]):
                try:
                    clock = ClockMap(capture, case["mode"])
                    outcome = list(scheduled(clock, case["start"], case["width"], case["check_at"],
                                             case["frame"], case.get("quality", "locked"),
                                             case.get("hold_us")))
                except NoEvidence:
                    outcome = "no_evidence"
                self.assertEqual(outcome, case["expect"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
