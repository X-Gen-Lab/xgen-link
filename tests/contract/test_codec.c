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
    static const uint8_t optional_tag[] = {5, 3, 9, 8, 7};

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
                  {0xa1, 0x6c, 0x4f, 0xf5, 0xee, 0xde, 0x70, 0x55},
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

int main(void) {
    return canonical() || extensions() || rpc() || compact();
}
