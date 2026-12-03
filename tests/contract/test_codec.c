/**
 * \file            test_codec.c
 * \brief           Byte-level contracts of the standalone codec library
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/codec/canonical.h>
#include <xlink/codec/compact.h>

#include <stdio.h>
#include <string.h>

#define CHECK(e)                                                               \
    do {                                                                       \
        if (!(e)) {                                                            \
            fprintf(stderr, "%d: %s\n", __LINE__, #e);                         \
            return 1;                                                          \
        }                                                                      \
    } while (0)

/* The M0 sample envelope uses a one-hop allowance and two independent CRCs. */
static const uint8_t envelope[] = {
    0x01, 0xa1, 0x00, 0x01, 0x26, 0x04, 0x00, 0x01, 0x01, 0x02, 0x01,
    0x40, 0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x04, 0x03, 0x02, 0x01, 0x85, 0xff, 0x2d, 0x00, 0x81,
    0xaa, 0x86, 0xf3, 0x0a, 0x0a, 0xe3, 0x22};

static int canonical(void) {
    xlink_canonical_record_t view;
    CHECK(xlink_canonical_decode(envelope, sizeof(envelope), &view) ==
          XLINK_OK);
    CHECK(view.kind == XLINK_CANONICAL_SAMPLE && view.remaining_hops == 1U &&
          view.domain == 1U && view.source == 0x101U &&
          view.destination == 0x102U && view.source_endpoint == 0x40U &&
          view.destination_endpoint == 0x41U && view.source_generation == 7U &&
          view.target_generation == 9U && view.traffic_class == 1U &&
          view.identity.sequence == UINT32_C(0x01020304) &&
          view.payload == envelope + 39 && view.payload_size == 4U);
    uint8_t out[sizeof(envelope)];
    memset(out, 0xa5, sizeof(out));
    size_t written = 99U;
    CHECK(xlink_canonical_encode(&view, out, sizeof(out) - 1U, &written) ==
          XLINK_NO_SPACE);
    for (size_t i = 0; i < sizeof(out); ++i) {
        CHECK(out[i] == 0xa5U);
    }
    CHECK(written == 99U);
    CHECK(xlink_canonical_encode(&view, out, sizeof(out), &written) ==
          XLINK_OK);
    CHECK(written == sizeof(out) && !memcmp(out, envelope, sizeof(out)));
    xlink_canonical_record_t sentinel;
    memset(&sentinel, 0x55, sizeof(sentinel));
    unsigned char before[sizeof(sentinel)];
    memcpy(before, &sentinel, sizeof(before));
    for (size_t i = 0; i < sizeof(envelope); ++i) {
        CHECK(xlink_canonical_decode(envelope, i, &sentinel) == XLINK_CORRUPT);
        CHECK(!memcmp(before, &sentinel, sizeof(before)));
    }
    for (size_t i = 0; i < sizeof(out); ++i) {
        out[i] ^= 1U;
        CHECK(xlink_canonical_decode(out, sizeof(out), &sentinel) ==
              XLINK_CORRUPT);
        CHECK(!memcmp(before, &sentinel, sizeof(before)));
        out[i] ^= 1U;
    }
#if SIZE_MAX > UINT16_MAX
    static uint8_t payload[UINT16_MAX];
    static uint8_t full[sizeof(payload) + 47U];
    payload[0] = 0x12;
    payload[sizeof(payload) - 1U] = 0xfe;
    CHECK(xlink_canonical_size(view.kind, UINT16_MAX, &written) == XLINK_OK);
    CHECK(written == sizeof(full));
    view.payload = payload;
    view.payload_size = sizeof(payload);
    written = 0;
    CHECK(xlink_canonical_encode(&view, full, UINT16_MAX, &written) ==
          XLINK_NO_SPACE);
    CHECK(!written);
    CHECK(xlink_canonical_encode(&view, full, sizeof(full), &written) ==
          XLINK_OK);
    CHECK(written == sizeof(full));
    CHECK(xlink_canonical_decode(full, written, &view) == XLINK_OK);
    CHECK(view.payload_size == sizeof(payload) && view.payload == full + 39 &&
          !memcmp(view.payload, payload, sizeof(payload)));
#else
    CHECK(xlink_canonical_size(view.kind, UINT16_MAX, &written) ==
          XLINK_NO_SPACE);
    CHECK(written == sizeof(out));
#endif
    CHECK(xlink_canonical_size(view.kind, UINT16_MAX - 47U, &written) ==
              XLINK_OK &&
          written == UINT16_MAX);
    CHECK(xlink_canonical_size(0, 0, &written) == XLINK_UNSUPPORTED &&
          written == UINT16_MAX);
    return 0;
}

/* These CRCs cover the original sample plus the exact new TLV. A valid
 * checksum cannot authorize an extra identity belonging to a different kind. */
static int extensions(void) {
    static const uint8_t mixed_tag[26] = {0x82, 24};
    static const uint8_t optional_tag[] = {7, 3, 9, 8, 7};

    static const struct {
        const uint8_t* item;
        uint8_t size;
        uint8_t crc[8];
        xlink_status_t expected;
    } cases[] = {{mixed_tag,
                  sizeof(mixed_tag),
                  {0x80, 0x27, 0xb0, 0x2f, 0xb0, 0xe0, 0xd3, 0xeb},
                  XLINK_CORRUPT},
                 {optional_tag,
                  sizeof(optional_tag),
                  {0xc0, 0xb6, 0xde, 0x18, 0xee, 0xde, 0x70, 0x55},
                  XLINK_OK}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint8_t wire[sizeof(envelope) + sizeof(mixed_tag)];
        size_t header = 1U + envelope[4];
        memcpy(wire, envelope, header);
        wire[4] += cases[i].size;
        memcpy(wire + header, cases[i].item, cases[i].size);
        uint8_t* payload = wire + header + cases[i].size;
        memcpy(payload, envelope + header, 4);
        memcpy(payload + 4, cases[i].crc, sizeof(cases[i].crc));
        xlink_canonical_record_t view = {.source = 123U};
        unsigned char before[sizeof(view)];
        memcpy(before, &view, sizeof(before));
        CHECK(xlink_canonical_decode(wire, sizeof(envelope) + cases[i].size,
                                     &view) == cases[i].expected);
        if (cases[i].expected == XLINK_OK) {
            CHECK(view.payload == payload && view.payload_size == 4 &&
                  !memcmp(view.payload, envelope + header, 4));
        } else {
            CHECK(!memcmp(before, &view, sizeof(view)));
        }
    }
    return 0;
}

static int rpc(void) {
    xlink_canonical_record_t source = {
        .kind = XLINK_CANONICAL_REQUEST,
        .traffic_class = 2,
        .domain = 1,
        .source = 2,
        .destination = 3,
        .source_endpoint = 4,
        .destination_endpoint = 5,
        .source_generation = 7,
        .target_generation = 9,
        .identity.rpc = {.message_id = UINT64_MAX,
                         .requester_generation = 7,
                         .transaction_id = UINT64_MAX - 1U}};
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t out[80];
        size_t size;
        CHECK(xlink_canonical_encode(&source, out, sizeof(out), &size) ==
              XLINK_OK);
        CHECK(size == (i == 0 ? 69U : 72U));
        xlink_canonical_record_t received;
        CHECK(xlink_canonical_decode(out, size, &received) == XLINK_OK);
        CHECK(received.kind == source.kind && !received.payload_size &&
              received.identity.rpc.message_id == UINT64_MAX &&
              received.identity.rpc.transaction_id == UINT64_MAX - 1U &&
              received.identity.rpc.requester_generation ==
                  source.identity.rpc.requester_generation);
        source.kind = XLINK_CANONICAL_RESPONSE;
        source.identity.rpc.requester_generation = source.target_generation;
    }
    return 0;
}

/* Literal envelopes assembled independently from the Canonical field widths
 * and Castagnoli CRC. The invalid controls have valid inner and outer CRCs. */
static const uint8_t event_wire[] = {
    0x01, 0xa2, 0x00, 0x02, 0x2a, 0x03, 0x00, 0x02, 0x00, 0x03, 0x00,
    0x04, 0x00, 0x05, 0x00, 0x01, 0x00, 0x82, 0x18, 0x07, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x78,
    0x79, 0x7a, 0x88, 0x8e, 0x51, 0x82, 0x82, 0x46, 0x32, 0xae,
};

static const uint8_t ack_wire[] = {
    0x01, 0xa5, 0x00, 0x02, 0x35, 0x00, 0x00, 0x02, 0x00, 0x03, 0x00,
    0x04, 0x00, 0x05, 0x00, 0x01, 0x00, 0x82, 0x18, 0x07, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03,
    0x02, 0x01, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x85,
    0x09, 0x97, 0x96, 0x95, 0x94, 0x93, 0x92, 0x91, 0x90, 0x02, 0xe1,
    0x5c, 0x69, 0x9a, 0x03, 0x37, 0x79, 0xf8,
};

static const uint8_t stream_wire[] = {
    0x01, 0xa6, 0x00, 0x02, 0x3d, 0x02, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04,
    0x00, 0x05, 0x00, 0x01, 0x00, 0x82, 0x18, 0x07, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x09,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x86, 0x11, 0xf8, 0xf7, 0xf6,
    0xf5, 0xf4, 0xf3, 0xf2, 0xf1, 0xfd, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00,
    0x00, 0x02, 0x5a, 0xf0, 0x93, 0x6a, 0x43, 0xda, 0x1c, 0x5f, 0x3e, 0x25,
};

static const uint8_t outcome_wire[] = {
    0x01, 0xa4, 0x00, 0x02, 0x3f, 0x00, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04,
    0x00, 0x05, 0x00, 0x01, 0x00, 0x82, 0x18, 0x07, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x09,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x83, 0x10, 0x09, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
    0xf8, 0x84, 0x01, 0xff, 0xf7, 0xf4, 0x7e, 0x34, 0x1c, 0x5f, 0x3e, 0x25,
};

static const uint8_t bad_ack_stage[] = {
    0x01, 0xa5, 0x00, 0x02, 0x35, 0x00, 0x00, 0x02, 0x00, 0x03, 0x00,
    0x04, 0x00, 0x05, 0x00, 0x01, 0x00, 0x82, 0x18, 0x07, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03,
    0x02, 0x01, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x85,
    0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xdc,
    0x01, 0xe6, 0x82, 0x03, 0x37, 0x79, 0xf8,
};

static const uint8_t bad_ack_payload[] = {
    0x01, 0xa5, 0x00, 0x02, 0x35, 0x01, 0x00, 0x02, 0x00, 0x03, 0x00,
    0x04, 0x00, 0x05, 0x00, 0x01, 0x00, 0x82, 0x18, 0x07, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03,
    0x02, 0x01, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x85,
    0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x8c, 0x5d, 0xd6, 0x0a, 0x60, 0xe4, 0xc0, 0x4c,
};

static const uint8_t bad_stream_extent[] = {
    0x01, 0xa6, 0x00, 0x02, 0x3d, 0x02, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04,
    0x00, 0x05, 0x00, 0x01, 0x00, 0x82, 0x18, 0x07, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x09,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x86, 0x11, 0xf8, 0xf7, 0xf6,
    0xf5, 0xf4, 0xf3, 0xf2, 0xf1, 0xfe, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00,
    0x00, 0x02, 0x5a, 0xf0, 0x21, 0x04, 0x3d, 0x66, 0x1c, 0x5f, 0x3e, 0x25,
};

static const uint8_t bad_stream_credit[] = {
    0x01, 0xa6, 0x00, 0x02, 0x3d, 0x00, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04,
    0x00, 0x05, 0x00, 0x01, 0x00, 0x82, 0x18, 0x07, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x09,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x86, 0x11, 0xf8, 0xf7, 0xf6,
    0xf5, 0xf4, 0xf3, 0xf2, 0xf1, 0x04, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00,
    0x00, 0x03, 0x3d, 0xc7, 0x4c, 0xee, 0x52, 0x6c, 0x5a, 0x44,
};

static const uint8_t unknown_stream_operation[] = {
    0x01, 0xa6, 0x00, 0x02, 0x3d, 0x00, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04,
    0x00, 0x05, 0x00, 0x01, 0x00, 0x82, 0x18, 0x07, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x09,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x86, 0x11, 0xf8, 0xf7, 0xf6,
    0xf5, 0xf4, 0xf3, 0xf2, 0xf1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x08, 0x6d, 0x71, 0x28, 0xd9, 0x52, 0x6c, 0x5a, 0x44,
};

static int messaging_wire(void) {
    static const struct {
        const uint8_t* wire;
        size_t size;
        xlink_status_t status;
        uint8_t code;
    } cases[] = {
        {event_wire, sizeof(event_wire), XLINK_OK, 0},
        {ack_wire, sizeof(ack_wire), XLINK_OK, XLINK_CANONICAL_DELIVERED},
        {stream_wire, sizeof(stream_wire), XLINK_OK,
         XLINK_CANONICAL_STREAM_DATA},
        {outcome_wire, sizeof(outcome_wire), XLINK_OK, UINT8_MAX},
        {bad_ack_stage, sizeof(bad_ack_stage), XLINK_UNSUPPORTED, 0},
        {bad_ack_payload, sizeof(bad_ack_payload), XLINK_CORRUPT, 0},
        {bad_stream_extent, sizeof(bad_stream_extent), XLINK_CORRUPT, 0},
        {bad_stream_credit, sizeof(bad_stream_credit), XLINK_CORRUPT, 0},
        {unknown_stream_operation, sizeof(unknown_stream_operation),
         XLINK_UNSUPPORTED, 0},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        xlink_canonical_record_t r = {.code = 0xab, .source = 19};
        unsigned char before[sizeof(r)];
        memcpy(before, &r, sizeof(before));
        CHECK(xlink_canonical_decode(cases[i].wire, cases[i].size, &r) ==
              cases[i].status);
        if (cases[i].status != XLINK_OK) {
            CHECK(!memcmp(&r, before, sizeof(r)));
            continue;
        }
        CHECK(r.kind == cases[i].wire[1] && r.code == cases[i].code &&
              r.source_generation == 7 && r.target_generation == 9 &&
              r.domain == 1 && r.source == 2 && r.destination == 3 &&
              r.source_endpoint == 4 && r.destination_endpoint == 5 &&
              r.remaining_hops == 1 && r.traffic_class == 2 &&
              r.payload == cases[i].wire + 1 + cases[i].wire[4]);
        switch (r.kind) {
            case XLINK_CANONICAL_EVENT:
                CHECK(!r.identity.event.message_id && r.payload_size == 3 &&
                      !memcmp(r.payload, "xyz", 3));
                break;
            case XLINK_CANONICAL_ACK:
                CHECK(r.identity.ack.message_id ==
                          UINT64_C(0x0102030405060708) &&
                      r.identity.ack.reference == UINT64_C(0x9091929394959697));
                break;
            case XLINK_CANONICAL_STREAM:
                CHECK(r.identity.stream.message_id ==
                          UINT64_C(0x0102030405060708) &&
                      r.identity.stream.stream_id ==
                          UINT64_C(0xf1f2f3f4f5f6f7f8) &&
                      r.identity.stream.offset == UINT32_MAX - 2U &&
                      !r.identity.stream.limit && r.payload_size == 2 &&
                      r.payload[0] == 0x5aU && r.payload[1] == 0xf0U);
                break;
            case XLINK_CANONICAL_RESPONSE:
                CHECK(r.identity.rpc.requester_generation == 9 &&
                      r.identity.rpc.transaction_id ==
                          UINT64_C(0xf8f7f6f5f4f3f2f1));
                break;
        }
        uint8_t wire[80];
        size_t written = 0;
        CHECK(xlink_canonical_size(r.kind, r.payload_size, &written) ==
              XLINK_OK);
        CHECK(written == cases[i].size);
        CHECK(xlink_canonical_encode(&r, wire, sizeof(wire), &written) ==
              XLINK_OK);
        CHECK(written == cases[i].size &&
              !memcmp(wire, cases[i].wire, written));
    }
    size_t written = 93;
    CHECK(xlink_canonical_size(XLINK_CANONICAL_ACK, 1, &written) ==
              XLINK_INVALID &&
          written == 93);
    return 0;
}

static int stream_controls(void) {
    static const struct {
        uint8_t op;
        uint32_t offset;
        uint32_t limit;
        uint16_t bytes;
        xlink_status_t status;
    } cases[] = {{XLINK_CANONICAL_STREAM_OPEN, 4, 8, 0, XLINK_OK},
                 {XLINK_CANONICAL_STREAM_OPEN, 4, 3, 0, XLINK_INVALID},
                 {XLINK_CANONICAL_STREAM_ACK, 5, 8, 0, XLINK_OK},
                 {XLINK_CANONICAL_STREAM_FIN, 8, 0, 0, XLINK_OK},
                 {XLINK_CANONICAL_STREAM_FIN, 8, 8, 0, XLINK_INVALID},
                 {XLINK_CANONICAL_STREAM_FIN_ACK, 8, 0, 0, XLINK_OK},
                 {XLINK_CANONICAL_STREAM_ABORT, 0, 0, 0, XLINK_OK},
                 {XLINK_CANONICAL_STREAM_PROBE, 0, 0, 0, XLINK_OK},
                 {XLINK_CANONICAL_STREAM_PROBE, 0, 0, 1, XLINK_INVALID},
                 {XLINK_CANONICAL_STREAM_PROBE, 1, 0, 0, XLINK_INVALID},
                 {XLINK_CANONICAL_STREAM_DATA, 0, 0, 0, XLINK_INVALID},
                 {XLINK_CANONICAL_STREAM_DATA, 0, 6, 1, XLINK_INVALID},
                 {XLINK_CANONICAL_STREAM_DATA, UINT32_MAX, 0, 1, XLINK_INVALID},
                 {0, 0, 0, 0, XLINK_UNSUPPORTED}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint8_t byte = 1;
        xlink_canonical_record_t r = {
            .kind = XLINK_CANONICAL_STREAM,
            .code = cases[i].op,
            .domain = 1,
            .source = 1,
            .destination = 2,
            .source_endpoint = 3,
            .destination_endpoint = 4,
            .source_generation = 5,
            .target_generation = 6,
            .payload = &byte,
            .payload_size = cases[i].bytes,
            .identity.stream = {.offset = cases[i].offset,
                                .limit = cases[i].limit}};
        uint8_t wire[80];
        memset(wire, 0x72, sizeof(wire));
        size_t written = 95;
        CHECK(xlink_canonical_encode(&r, wire, sizeof(wire), &written) ==
              cases[i].status);
        if (cases[i].status == XLINK_OK) {
            CHECK(written == 70);
            xlink_canonical_record_t decoded;
            CHECK(xlink_canonical_decode(wire, written, &decoded) == XLINK_OK);
            CHECK(decoded.code == r.code &&
                  decoded.identity.stream.offset == r.identity.stream.offset &&
                  decoded.identity.stream.limit == r.identity.stream.limit);
        } else {
            CHECK(written == 95);
            for (size_t j = 0; j < sizeof(wire); ++j) {
                CHECK(wire[j] == 0x72);
            }
        }
    }
    return 0;
}

static int compact(void) {
    static const uint8_t expected[] = {4, 3, 2, 1, 0x85, 0xff, 0x2d, 0};
    uint8_t out[8] = {0};
    xlink_compact_sample_t sample = {.sequence = 99, .payload = NULL};
    CHECK(xlink_compact_decode(expected, 7, &sample) == XLINK_CORRUPT);
    CHECK(xlink_compact_decode(expected, 9, &sample) == XLINK_CORRUPT);
    CHECK(sample.sequence == 99 && !sample.payload);
    CHECK(xlink_compact_decode(expected, sizeof(expected), &sample) ==
          XLINK_OK);
    CHECK(sample.sequence == UINT32_C(0x01020304) &&
          sample.payload == expected + 4);
    CHECK(xlink_compact_encode(sample.sequence, sample.payload, 3, out,
                               sizeof(out)) == XLINK_INVALID);
    CHECK(xlink_compact_encode(sample.sequence, sample.payload, 4, out, 7) ==
          XLINK_NO_SPACE);
    for (size_t i = 0; i < sizeof(out); ++i) {
        CHECK(!out[i]);
    }
    CHECK(xlink_compact_encode(sample.sequence, sample.payload, 4, out,
                               sizeof(out)) == XLINK_OK);
    CHECK(!memcmp(out, expected, sizeof(out)));
    return 0;
}

/* Literal CRCs and envelopes come from the independent M0 encoding oracle. */
static int forwarding(void) {
    static const uint8_t critical[] = {
        0x01, 0xa1, 0x00, 0x01, 0x29, 0x04, 0x00, 0x01, 0x01, 0x02, 0x01,
        0x40, 0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x04, 0x03, 0x02, 0x01, 0x91, 0x01, 0xbe, 0x85, 0xff,
        0x2d, 0x00, 0x28, 0xa6, 0x7d, 0x97, 0x82, 0x46, 0x32, 0xae};
    static const uint8_t forwarded_crc[] = {0xcb, 0xb0, 0xce, 0x4f};
    uint8_t copy[sizeof(critical)];
    memcpy(copy, critical, sizeof(copy));
    xlink_canonical_hop_t hop;
    CHECK(xlink_canonical_inspect(critical, sizeof(critical), &hop) ==
          XLINK_OK);
    CHECK(hop.domain == 1U && hop.source == 0x101U &&
          hop.destination == 0x102U && hop.source_endpoint == 0x40U &&
          hop.destination_endpoint == 0x41U && hop.remaining_hops == 1U &&
          hop.kind == XLINK_CANONICAL_SAMPLE && hop.traffic_class == 1U &&
          hop.size == sizeof(copy) && hop.source_generation == 7U &&
          hop.target_generation == 9U && hop.serial == UINT32_C(0x01020304));
    xlink_canonical_record_t record;
    CHECK(xlink_canonical_decode(critical, sizeof(critical), &record) ==
          XLINK_UNSUPPORTED);
    CHECK(xlink_canonical_forward(copy, sizeof(copy) - 1U, &hop) ==
          XLINK_INVALID);
    CHECK(!memcmp(copy, critical, sizeof(copy)));
    CHECK(xlink_canonical_forward(copy, sizeof(copy), &hop) == XLINK_OK);
    CHECK(!copy[0] && !memcmp(copy + 1U, critical + 1U, sizeof(copy) - 5U));
    CHECK(!memcmp(copy + sizeof(copy) - 4U, forwarded_crc,
                  sizeof(forwarded_crc)));
    CHECK(xlink_canonical_forward(copy, sizeof(copy), &hop) == XLINK_INVALID);
    CHECK(xlink_canonical_inspect(copy, sizeof(copy), &hop) == XLINK_OK);
    CHECK(!hop.remaining_hops);
    CHECK(xlink_canonical_forward(copy, sizeof(copy), &hop) == XLINK_DENIED);
    CHECK(!memcmp(copy + sizeof(copy) - 4U, forwarded_crc,
                  sizeof(forwarded_crc)));

    uint8_t before[sizeof(hop)];
    memcpy(before, &hop, sizeof(before));
    for (size_t i = 0; i < sizeof(copy); ++i) {
        copy[i] ^= 1U;
        CHECK(xlink_canonical_inspect(copy, sizeof(copy), &hop) ==
              XLINK_CORRUPT);
        CHECK(!memcmp(before, &hop, sizeof(before)));
        copy[i] ^= 1U;
    }
    /* Changes to both CRCs cannot hide a truncated TLV. */
    static const uint8_t bad_tlv_crc[] = {0x41, 0x28, 0x20, 0xa9,
                                          0xec, 0x2d, 0x23, 0x05};
    static const uint8_t bad_tlv[] = {
        0x00, 0xa1, 0x00, 0x01, 0x2a, 0x04, 0x00, 0x01, 0x01, 0x02, 0x01, 0x40,
        0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04,
        0x03, 0x02, 0x01, 0xff, 0xfa, 0xd5, 0x5d, 0x85, 0xff, 0x2d, 0x00};
    uint8_t malformed[sizeof(bad_tlv) + sizeof(bad_tlv_crc)];
    memcpy(malformed, bad_tlv, sizeof(bad_tlv));
    memcpy(malformed + sizeof(bad_tlv), bad_tlv_crc, sizeof(bad_tlv_crc));
    CHECK(xlink_canonical_inspect(malformed, sizeof(malformed), &hop) ==
          XLINK_CORRUPT);
    CHECK(!memcmp(before, &hop, sizeof(before)));
    return 0;
}

static int groups(void) {
    static const uint8_t group_sample[] = {
        0x01, 0xa7, 0x00, 0x01, 0x26, 0x04, 0x00, 0x01, 0x01, 0x32, 0x51,
        0x40, 0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x04, 0x03, 0x02, 0x01, 0x85, 0xff, 0x2d, 0x00, 0x88,
        0xad, 0x3e, 0xb3, 0x0a, 0x0a, 0xe3, 0x22};
    static const uint8_t group_event[] = {
        0x03, 0xa8, 0x00, 0x02, 0x2a, 0x01, 0x00, 0x07, 0x00, 0x09, 0x00,
        0x0a, 0x00, 0x0b, 0x00, 0x0c, 0x00, 0x82, 0x18, 0x02, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
        0xff, 0xff, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x11,
        0xaf, 0xd1, 0x27, 0xd8, 0x99, 0x9f, 0xfa, 0x0c};
    const uint8_t* records[] = {group_sample, group_event};
    const size_t sizes[] = {sizeof(group_sample), sizeof(group_event)};
    const uint8_t kinds[] = {XLINK_CANONICAL_GROUP_SAMPLE,
                             XLINK_CANONICAL_GROUP_EVENT};
    const uint64_t serials[] = {UINT32_C(0x01020304), UINT64_MAX};
    for (unsigned i = 0; i < 2U; ++i) {
        xlink_canonical_record_t record;
        xlink_canonical_hop_t hop;
        CHECK(xlink_canonical_decode(records[i], sizes[i], &record) ==
              XLINK_OK);
        CHECK(xlink_canonical_inspect(records[i], sizes[i], &hop) == XLINK_OK);
        CHECK(record.kind == kinds[i] && hop.kind == kinds[i] &&
              record.destination == hop.destination &&
              record.source_generation == hop.source_generation &&
              record.target_generation == hop.target_generation &&
              hop.serial == serials[i]);
        CHECK((i == 0U ? record.identity.sequence
                       : record.identity.event.message_id) == serials[i]);
        uint8_t out[sizeof(group_event)];
        size_t written;
        CHECK(xlink_canonical_encode(&record, out, sizeof(out), &written) ==
              XLINK_OK);
        CHECK(written == sizes[i] && !memcmp(out, records[i], written));
    }
    return 0;
}

int main(void) {
    return canonical() || extensions() || rpc() || messaging_wire() ||
           stream_controls() || compact() || forwarding() || groups();
}
