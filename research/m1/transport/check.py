"""Replay M1 transport experiments with fixed wire bytes, budgets and delivery histories."""

import json
import sys
import unittest
from dataclasses import replace
from pathlib import Path

from compact import Mapping, SampleCursor, allocate, arbitration_order, can_id, receive_mapping
from segmentation import (
    Barrier, Lane, Receiver, Transmitter, advance, distance_bound, round_trip_record, segment_frames,
)

HERE = Path(__file__).resolve().parent
M0 = HERE.parents[2] / "docs/specification/vectors"
sys.path.insert(0, str(M0))
from check_encoding import crc32c  # The upper-layer integrity rule is independent of the segmenter.

VECTORS = json.loads((HERE / "vectors.json").read_text())
M0_VECTORS = json.loads((M0 / "encoding.json").read_text())
A = Lane(0, 0x10000001, 17, 7, 3, 80, 10000, 100000, 127, 1000, 12000)
B = Lane(0, 0x08000002, 17, 7, 4, 80, 10000, 100000, 127, 1000, 12000)
MAPPING = Mapping(0, 0x123, 2, 17, 70001, 7, 9)
COLD = Barrier(True, True, True, 0, 0)


def valid_envelope(record):
    return len(record) >= 5 and int.from_bytes(record[-4:], "little") == crc32c(record[:-4])


def envelope(name):
    pdu = bytes.fromhex(next(row["pdu"] for row in M0_VECTORS["canonical"] if row["case"] == name))
    body = bytes((1,)) + pdu
    return body + crc32c(body).to_bytes(4, "little")


def lane_key(lane):
    return lane.interface, lane.can_id


class BindingExperiments(unittest.TestCase):
    def setUp(self):
        self.accepted = []

    def accept(self, lane, record):
        self.accepted.append((lane, record))
        return True

    def test_fixed_segment_bytes_and_dlc(self):
        witness = VECTORS["format_witness"]
        raw = bytes.fromhex(witness["record"])
        for mtu, name in [(8, "classic"), (64, "fd")]:
            expect = [bytes.fromhex(value) for value in witness[name]]
            self.assertEqual(segment_frames(raw, mtu, witness["transfer_id"]), expect)
            rx = Receiver(mtu, [A], 1)
            statuses = [rx.feed(*lane_key(A), frame, i, self.accept) for i, frame in enumerate(expect)]
            self.assertEqual(statuses, ["PARTIAL"] * (len(expect) - 1) + ["DELIVERED"])
            self.assertEqual(self.accepted.pop(), (A, raw))

        fd = bytearray(bytes.fromhex(witness["fd"][0]))
        rx = Receiver(64, [A], 1)
        for bad in (fd[:-1], fd[:4], fd + bytes(4), fd[:-1] + b"\x01"):
            self.assertEqual(rx.feed(*lane_key(A), bad, 0, self.accept), "INVALID")
        self.assertEqual(rx.last_start, {})

    def test_reference_packets_and_physical_data_lengths(self):
        self.assertEqual(envelope("sample"), bytes.fromhex(M0_VECTORS["hop"][0]["ingress"]))
        for case in VECTORS["geometry"]:
            raw = envelope(case["pdu"])
            self.assertEqual(len(raw), case["envelope_bytes"])
            for mtu, bus in [(8, "classic"), (64, "fd")]:
                frames = segment_frames(raw, mtu, 0x2a)
                self.assertEqual(len(frames), case[bus + "_frames"])
                self.assertEqual(sum(map(len, frames)), case[bus + "_data_bytes"])
                self.assertEqual(round_trip_record(raw, mtu), (raw, len(frames)))

    def test_short_field_comparison_and_maximum_record(self):
        for case in VECTORS["short_field_comparison"]:
            raw = envelope(case["pdu"])
            for mtu, label in ((8, "classic"), (64, "fd")):
                frames = segment_frames(raw, mtu, 42, field_bytes=1)
                self.assertEqual(len(frames), case[label + "_frames"])
                self.assertEqual(sum(map(len, frames)), case[label + "_data_bytes"])
                self.assertEqual(round_trip_record(raw, mtu, 1), (raw, len(frames)))
        self.assertEqual(round_trip_record(bytes(255), 8, 1), (bytes(255), 51))
        self.assertEqual(round_trip_record(bytes(256), 8), (bytes(256), 64))
        with self.assertRaises(ValueError):
            round_trip_record(bytes(256), 8, 1)

    def test_capacity_and_all_fd_dlc_boundaries(self):
        for size in (*range(1, 130), 254, 255, 256, 257, 65534, 65535):
            data = bytes(range(256)) * (size // 256) + bytes(range(size % 256))
            for mtu in (8, 64):
                self.assertEqual(round_trip_record(data, mtu), (data, (size + mtu - 5) // (mtu - 4)))
        for data, mtu in ((b"", 8), (b"x" * 65536, 64), (b"x", 12)):
            with self.assertRaises(ValueError):
                round_trip_record(data, mtu)

    def test_interleaving_at_every_copied_frame_boundary(self):
        cfg = VECTORS["interleaving"]
        raw = {A.can_id: envelope(cfg["background_record"]), B.can_id: envelope(cfg["control_record"])}
        for slots, label in [(1, "single"), (2, "multiple")]:
            now = peak_jobs = peak_bytes = 0
            delivered = []
            pending_control = True
            order = []
            tx = Transmitter(8, {x.can_id: x.max_record for x in (A, B)}, slots)
            rx = Receiver(8, [A, B], slots, valid_envelope)
            self.assertEqual(tx.submit(A.can_id, raw[A.can_id], 42, 0, cfg["deadline_us"]), "ACCEPTED")

            def accept(lane, data):
                self.assertEqual(data, raw[lane.can_id])
                delivered.append(("A" if lane == A else "B", now))
                return True

            for _ in range(32):
                if now >= cfg["control_release_us"] and pending_control:
                    pending_control = tx.submit(B.can_id, raw[B.can_id], 42, now, cfg["deadline_us"]) == "BUSY"
                peak_jobs = max(peak_jobs, len(tx.active))
                peak_bytes = max(peak_bytes, sum(len(job.record) for job in tx.active.values()))
                identifier, frame = tx.step(now)
                order.append(identifier)
                now += cfg["frame_time_us"]
                self.assertIn(rx.feed(0, identifier, frame, now, accept), ("PARTIAL", "DELIVERED"))
            self.assertEqual(tx.active, {})
            self.assertEqual(rx.active, {})
            self.assertFalse(pending_control)
            end = dict(delivered)["B"]
            observed = {
                "delivered": [name for name, _ in delivered], "control_complete_us": end,
                "control_latency_us": end - cfg["control_release_us"], "tx_peak_count": peak_jobs,
                "tx_peak_bytes": peak_bytes, "rx_peak_count": rx.peak_slots,
                "rx_peak_reserved_bytes": rx.peak_reserved, "rx_peak_received_bytes": rx.peak_received,
            }
            self.assertEqual(observed, cfg[label])
            prefix = 19 if slots == 1 else 1
            self.assertEqual(order, [A.can_id] * prefix + [B.can_id] * 13 + [A.can_id] * (19 - prefix))

    def test_driver_busy_and_original_deadline(self):
        tx = Transmitter(8, {A.can_id: 80, B.can_id: 80}, 2)
        for record, tid, deadline, expected in [(b"", 2, 3, "INVALID"), (b"1", 256, 3, "INVALID"),
                                                (bytes(81), 2, 3, "INVALID"), (b"1", 2, 0, "EXPIRED")]:
            self.assertEqual(tx.submit(A.can_id, record, tid, 0, deadline), expected)
        for invalid in ({1 << 29: 80}, {-1: 80}, {42: 65536}, {42: 0}):
            with self.assertRaises(ValueError):
                Transmitter(8, invalid, 1)
        first = segment_frames(b"abcdef", 8, 17)[0]
        self.assertEqual(tx.submit(A.can_id, b"abcdef", 17, 0, 4), "ACCEPTED")
        for now in range(2):
            self.assertIsNone(tx.step(now, mailbox_ready=False))
            self.assertEqual(tx.active[A.can_id].offset, 0)
        self.assertEqual(tx.submit(B.can_id, b"z", 17, 2, 4), "ACCEPTED")
        self.assertEqual(tx.step(2, blocked=(A.can_id,)), (B.can_id, bytes.fromhex("03 11 01 00 7a")))
        self.assertEqual(tx.step(3), (A.can_id, first))
        self.assertIsNone(tx.step(4))
        self.assertEqual((tx.expired, tx.active), (1, {}))
        self.assertEqual(tx.submit(A.can_id, b"x", 17, 5, 8), "ID")
        self.assertEqual(tx.submit(A.can_id, b"x", 19, 5, 8), "ID")
        self.assertEqual(tx.submit(A.can_id, b"x", 18, 5, 8), "ACCEPTED")
        fresh = Transmitter(8, {A.can_id: 1}, 1)
        self.assertEqual(fresh.submit(A.can_id, b"x", 255, 0, 1), "ACCEPTED")
        fresh.step(0)
        self.assertEqual(fresh.submit(A.can_id, b"y", 0, 1, 2), "ACCEPTED")

    def test_duplicates_gaps_and_upper_backpressure(self):
        raw = b"abcdefghi"
        head, middle, tail = segment_frames(raw, 8, 42)
        key = lane_key(A)
        lane = replace(A, lifetime=10)
        rx = Receiver(8, [lane], 1)
        busy = lambda binding, data: False
        for now, frame, result in ((0, head, "PARTIAL"), (1, head, "DUPLICATE"), (2, middle, "PARTIAL"),
                                   (3, middle, "DUPLICATE"), (4, tail, "UPPER_BUSY"), (5, tail, "DUPLICATE")):
            self.assertEqual(rx.feed(*key, frame, now, busy), result)
            self.assertEqual(rx.active[key].deadline, 10)
        self.assertEqual(rx.service(key, 9, busy), "UPPER_BUSY")
        self.assertEqual(rx.service(key, 10, self.accept), "EXPIRED")
        self.assertEqual(rx.service(key, 11, self.accept), "IDLE")
        self.assertEqual(rx.feed(*key, head, 12, self.accept), "DUPLICATE")
        self.assertEqual(self.accepted, [])
        for i, frame in enumerate(segment_frames(raw, 8, 43)):
            result = rx.feed(*key, frame, 13 + i, busy)
        self.assertEqual(result, "UPPER_BUSY")
        self.assertEqual(rx.service(key, 16, self.accept), "DELIVERED")
        self.assertEqual(rx.service(key, 16, self.accept), "IDLE")
        self.assertEqual(self.accepted, [(lane, raw)])
        self.assertEqual(rx.active, {})

    def test_lost_tail_capacity_and_conflicting_fragments(self):
        key = lane_key(A)
        rx = Receiver(8, [replace(A, lifetime=10), B], 1)
        head, middle, tail = segment_frames(b"abcdefghi", 8, 42)
        self.assertEqual(rx.feed(*key, middle, 0, self.accept), "UNKNOWN")
        self.assertEqual(rx.feed(*key, head, 0, self.accept), "PARTIAL")
        self.assertEqual(rx.feed(*lane_key(B), head, 1, self.accept), "BUSY")
        self.assertNotIn(lane_key(B), rx.last_start)
        self.assertEqual(rx.feed(*key, middle, 4, self.accept), "PARTIAL")
        self.assertEqual(rx.expire(9), 0)
        self.assertEqual(rx.expire(10), 1)
        self.assertEqual(rx.feed(*key, tail, 11, self.accept), "UNKNOWN")
        self.assertEqual(rx.feed(*lane_key(B), head, 12, self.accept), "PARTIAL")
        self.assertEqual(rx.feed(*lane_key(B), tail, 13, self.accept), "CONFLICT")
        for invalid_frame, status in ((head[:-1] + b"!", "CONFLICT"), (b"\x01\x2a\x0a\x00abcd", "INVALID"),
                                      (bytes([2, 42, 12, 0, 9]), "INVALID"),
                                      (bytes([4, 42, 4, 0, 9]), "INVALID"),
                                      (bytes([0, 42, 0, 0]) + b"abcd", "INVALID"),
                                      (bytes([0, 42, 5, 0]) + b"abcd", "INVALID")):
            other = Receiver(8, [A], 1)
            self.assertEqual(other.feed(*key, head, 0, self.accept), "PARTIAL")
            self.assertEqual(other.feed(*key, invalid_frame, 1, self.accept), status)
            self.assertFalse(other.active)
        for first in (b"\x03\x01\x00\x00", b"\x01\x01\x51\x00abcd", b"\xff\x01", b"\x01\x01\x04\x00abcd"):
            self.assertEqual(rx.feed(*key, first, 14, self.accept), "INVALID")
        self.assertEqual(self.accepted, [])

    def test_stale_frames_wrap_and_generation_reuse(self):
        rx = Receiver(8, [A], 1)
        key = lane_key(A)
        frame = lambda tid: segment_frames(b"old", 8, tid)[0]
        for now, tid, result in ((0, 255, "DELIVERED"), (1, 0, "DELIVERED"), (2, 255, "OLD"),
                                 (3, 128, "AMBIGUOUS"), (4, 0, "DUPLICATE")):
            self.assertEqual(rx.feed(*key, frame(tid), now, self.accept), result)
        self.assertEqual(rx.feed(*key, frame(1), 100002, self.accept), "RESYNC")
        self.assertEqual(rx.feed(*key, frame(0), 100003, self.accept), "UNBOUND")
        self.assertFalse(rx.rebind(key, 8, Barrier(True, False, True, 100002, 1), 100004))
        self.assertFalse(rx.rebind(key, 8, Barrier(True, True, True, 100002, 5), 100006))
        self.assertTrue(rx.rebind(key, 8, Barrier(True, True, True, 100002, 5), 100007))
        self.assertEqual(rx.feed(*key, frame(0), 100008, self.accept), "DELIVERED")
        self.assertEqual([lane.generation for lane, _ in self.accepted], [7, 7, 8])
        with self.assertRaises(ValueError):
            Receiver(8, [replace(A, start_silence=115000, residence_us=12000)], 1)

    def test_rebind_manifest_conflict_is_atomic(self):
        old = replace(A, can_id=B.can_id, generation=8)
        rx = Receiver(8, [A, old], 2)
        key = lane_key(A)
        unknown = (9, A.can_id)
        self.assertFalse(rx.close(unknown))
        self.assertFalse(rx.rebind(unknown, 3, COLD, 0))
        self.assertTrue(rx.close(key))
        self.assertFalse(rx.rebind(key, 8, COLD, 0))
        self.assertEqual(rx.lanes[key], A)
        self.assertIn(key, rx.closed)
        self.assertNotIn(lane_key(old), rx.closed)
        self.assertTrue(rx.rebind(key, 9, COLD, 0))

    def test_partial_loss_isolated_by_interface_peer_channel_and_integrity(self):
        peer = replace(B, peer=18, channel=A.channel)
        other_bus = replace(A, interface=1)
        rx = Receiver(8, [A, peer, other_bus], 3, valid_envelope)
        key = lane_key(A)
        original = envelope("sample")
        pieces = segment_frames(original, 8, 2)
        self.assertEqual(rx.feed(9, A.can_id, pieces[0], 0, self.accept), "INVALID")
        for lane in [A, other_bus, peer]:
            self.assertEqual(rx.feed(*lane_key(lane), pieces[0], 0, self.accept), "PARTIAL")
        for i, piece in enumerate(pieces[1:], 1):
            bad = piece[:-1] + bytes([piece[-1] ^ 1]) if i == 1 else piece
            for lane, data in ((A, bad), (other_bus, piece), (peer, piece)):
                result = rx.feed(*lane_key(lane), data, i, self.accept)
                if i == len(pieces) - 1:
                    self.assertEqual(result, "INTEGRITY" if lane == A else "DELIVERED")
        self.assertEqual(self.accepted, [(other_bus, original), (peer, original)])
        self.assertFalse(rx.active)
        self.assertEqual(rx.peak_slots, 3)
        for lanes in ([A, replace(A, peer=99)], [A, replace(A, can_id=B.can_id)]):
            with self.assertRaises(ValueError):
                Receiver(8, lanes, 2)

    def test_allocations_arbitration_and_unavailable_guarantees(self):
        first = MAPPING
        table = allocate([first, replace(first, interface=1, publisher=18)])
        wire_id = can_id(first, True)
        self.assertEqual(wire_id, 0x08000123)
        self.assertEqual(receive_mapping(table, 0, wire_id), first)
        self.assertEqual(receive_mapping(table, 1, wire_id).publisher, 18)
        self.assertIsNone(receive_mapping(table, 0, wire_id ^ (1 << 26)))
        for change in ({"fd": True}, {"error": True}, {"rtr": True}, {"extended": False},
                       {"data_bytes": 7}, {"end_to_end": True}, {"source_stamp": True},
                       {"reliable": True}, {"cross_domain": True}, {"source_age": True}, {"trusted": False}):
            self.assertIsNone(receive_mapping(table, 0, wire_id, **change))
        self.assertEqual(receive_mapping(table, 0, wire_id, source_age=True, residence_proved=True), first)
        for mappings in ([first, replace(first, publisher=18)], [first, replace(first, priority=1, flow=42)],
                         [first, replace(first, key=1)], [replace(first, target_generation=0)]):
            with self.assertRaises(ValueError):
                allocate(mappings)
        with self.assertRaises(ValueError):
            allocate([first], occupied={(0, True, wire_id)})
        rows = [replace(first, key=i, flow=i) for i in range(257)]
        self.assertEqual(len(allocate(rows, True)), 257)
        self.assertEqual(len(allocate(rows[:256], False)), 256)
        with self.assertRaises(ValueError):
            allocate(rows, False)
        for extended, maximum in ((True, 1 << 26), (False, 1 << 8)):
            self.assertEqual(can_id(replace(first, key=maximum - 1, priority=7), extended), maximum * 8 - 1)
            with self.assertRaises(ValueError):
                can_id(replace(first, key=maximum), extended)
        expected = [(int(v["id"], 16), v["extended"]) for v in VECTORS["arbitration"]]
        self.assertEqual(sorted(reversed(expected), key=lambda row: arbitration_order(*row)), expected)

    def test_short_compact_payloads_and_standard_id_alternative(self):
        application = bytes.fromhex("85 ff 2d 00")
        for width, literal in ((16, "04 03 85 ff 2d 00"), (32, "04 03 00 00 85 ff 2d 00")):
            mapping = replace(MAPPING, key=0x23, sequence_width=width)
            table = allocate([mapping], extended=False)
            size = width // 8
            frame = (0x304).to_bytes(size, "little") + application
            self.assertEqual(frame, bytes.fromhex(literal))
            self.assertEqual(can_id(mapping, False), 0x223)
            recovered = receive_mapping(table, 0, 0x223, extended=False, data_bytes=len(frame))
            self.assertEqual(recovered, mapping)
            self.assertEqual((int.from_bytes(frame[:size], "little"), frame[size:]), (0x304, application))
            self.assertIsNone(receive_mapping(table, 0, 0x223, extended=False, data_bytes=6 if width == 32 else 8))
            self.assertIsNone(receive_mapping(table, 0, 0x223, extended=True, data_bytes=len(frame)))
        with self.assertRaises(OverflowError):
            (0x01020304).to_bytes(2, "little")

    def test_sample_range_proofs_at_exact_bounds(self):
        for row in VECTORS["sample_bounds"]:
            args = (row["hz"], row["burst"], row["silence_us"], row["residence_us"])
            self.assertEqual(distance_bound(*args), row["bound"])
            for width in (16, 32):
                window = min((1 << (width - 1)) - 1, row["bound"])
                if row["w" + str(width)]:
                    cursor = SampleCursor(width, *args, window)
                    self.assertTrue(cursor.bind(replace(MAPPING, sequence_width=width), COLD, 0))
                else:
                    with self.assertRaises(ValueError):
                        SampleCursor(width, *args, window)
        for args in ((1, 0, 0, 0), (1, 1, 0, None), (1, 1, -1, 0)):
            with self.assertRaises(ValueError):
                distance_bound(*args)

    def test_sample_watermark_and_rebind(self):
        for width in (16, 32):
            cursor = SampleCursor(width, 100, 1, 10000000, 200000, 1024)
            self.assertTrue(cursor.bind(replace(MAPPING, sequence_width=width), COLD, 0))
            full = 1 << width
            for now, seq, admissible, expected in (
                (0, full - 1, True, "ACCEPTED"), (1, 0, True, "ACCEPTED"), (2, 0, True, "DUPLICATE"),
                (3, full // 2, True, "AMBIGUOUS"), (4, full - 1, True, "OLD"), (5, 1, False, "REJECTED"),
                (6, 1, True, "ACCEPTED"), (7, 1026, True, "RESYNC"), (8, 2, True, "UNBOUND"),
            ):
                self.assertEqual(cursor.offer(seq, now, admissible), expected)
            self.assertEqual(cursor.last, 1)
            new = replace(MAPPING, source_generation=8, sequence_width=width)
            for bad in (Barrier(False, True, True, 8, 2), Barrier(True, False, True, 8, 2),
                        Barrier(True, True, False, 8, 2), Barrier(True, True, True, 8, None),
                        Barrier(True, True, True, 8, 3)):
                self.assertFalse(cursor.bind(new, bad, 10))
            self.assertTrue(cursor.bind(new, Barrier(True, True, True, 8, 2), 10))
            self.assertEqual(cursor.offer(0, 10), "ACCEPTED")
            self.assertEqual(cursor.offer(1, 10000011), "RESYNC")
            self.assertEqual(cursor.offer(1, 10000012), "UNBOUND")
        self.assertEqual(advance(1, 10, 16, 32768), "INVALID")


if __name__ == "__main__":
    unittest.main(verbosity=2)
