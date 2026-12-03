/**
 * \file            test_protected_codec.c
 * \brief           Check protected envelope bytes and visibility boundaries
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/codec/protected.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

/* Frozen M1 no-stamp records and the independently protected product stamp. */
static const uint8_t clear[] = {
    0x01, 0xa1, 0x00, 0x01, 0x26, 0x04, 0x00, 0x01, 0x01, 0x02, 0x01,
    0x40, 0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x04, 0x03, 0x02, 0x01, 0x85, 0xff, 0x2d, 0x00, 0x81,
    0xaa, 0x86, 0xf3, 0x0a, 0x0a, 0xe3, 0x22};

static const uint8_t hop[] = {
    0x01, 0xd1, 0x11, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0xa1, 0x00, 0x01, 0x26, 0x04, 0x00, 0x01, 0x01, 0x02, 0x01,
    0x40, 0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x03, 0x02, 0x01, 0xf6, 0xd8, 0x36, 0x8b, 0xd8, 0x9e, 0x2b, 0xc0,
    0xb8, 0x26, 0x69, 0x79, 0xdc, 0x09, 0x34, 0x46, 0xfc, 0xd5, 0xdf, 0x5b,
    0xc6, 0x70, 0xd7, 0x81, 0x3f, 0x2f, 0x64, 0x75};

static const uint8_t end[] = {
    0x01, 0xd2, 0x13, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0xa1, 0x00, 0x01, 0x26, 0x04, 0x00, 0x01, 0x01, 0x02, 0x01,
    0x40, 0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x03, 0x02, 0x01, 0xc4, 0xfb, 0xd5, 0xbd, 0x0b, 0xc1, 0xa8, 0x96,
    0x1d, 0x8d, 0x50, 0xfc, 0x34, 0x7b, 0x12, 0xad, 0x6e, 0x7e, 0x85, 0xd9,
    0x37, 0xab, 0x65, 0x32, 0x86, 0xc6, 0xb8, 0x23};

static const uint8_t end_forwarded[] = {
    0x00, 0xd2, 0x13, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0xa1, 0x00, 0x01, 0x26, 0x04, 0x00, 0x01, 0x01, 0x02, 0x01,
    0x40, 0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x03, 0x02, 0x01, 0xc4, 0xfb, 0xd5, 0xbd, 0x0b, 0xc1, 0xa8, 0x96,
    0x1d, 0x8d, 0x50, 0xfc, 0x34, 0x7b, 0x12, 0xad, 0x6e, 0x7e, 0x85, 0xd9,
    0x37, 0xab, 0x65, 0x32, 0xbe, 0xf8, 0x30, 0x4e};

static const uint8_t timed_end[] = {
    0x01, 0xd2, 0x13, 0x00, 0x00, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0xa1, 0x00, 0x01, 0x34, 0x04, 0x00, 0x01, 0x01, 0x02, 0x01,
    0x40, 0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x03, 0x02, 0x01, 0x07, 0x0c, 0x07, 0x00, 0x00, 0x00, 0x20, 0x4e,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66, 0xb4, 0xe9, 0x90, 0xa8, 0x47,
    0x25, 0xe8, 0x5c, 0xa7, 0x65, 0x10, 0x9e, 0xd5, 0x92, 0x29, 0x53, 0x4b,
    0xc1, 0x8c, 0xcc, 0x2e, 0x0c, 0x78, 0x11, 0xd0, 0x4d, 0xa5};

static int compare(const uint8_t* fixture, size_t size, uint8_t scope,
                   uint32_t id, uint64_t counter,
                   const xlink_protected_stamp_t* stamp) {
    uint8_t output[sizeof(timed_end)];
    xlink_protected_view_t decoded, prepared;
    CHECK(xlink_protected_inspect(fixture, size, &decoded) == XLINK_OK);
    CHECK(decoded.scope == scope && decoded.counter == counter &&
          decoded.association == id && decoded.hop.size == size &&
          decoded.hop.source == 0x101 && decoded.hop.destination == 0x102 &&
          decoded.hop.source_generation == 7 &&
          decoded.hop.target_generation == 9 &&
          decoded.hop.source_endpoint == 0x40 &&
          decoded.hop.destination_endpoint == 0x41 &&
          decoded.hop.serial == UINT32_C(0x01020304));
    CHECK(decoded.stamp.epoch == (stamp ? stamp->epoch : 0U) &&
          decoded.stamp.reading_us == (stamp ? stamp->reading_us : 0U));
    CHECK(xlink_protected_prepare(clear, sizeof(clear), scope, id, counter,
                                  stamp, output, sizeof(output),
                                  &prepared) == XLINK_OK);
    CHECK(prepared.hop.size == size && prepared.aad == output + 1 &&
          prepared.text == output + (decoded.text - fixture) &&
          prepared.tag == output + (decoded.tag - fixture) &&
          prepared.aad_size == decoded.aad_size &&
          prepared.header_size == decoded.header_size &&
          prepared.text_size == decoded.text_size);
    CHECK(memcmp(output, fixture, (size_t)(decoded.text - fixture)) == 0);
    CHECK(prepared.text_size == 8U &&
          memcmp(prepared.text, clear + 1 + clear[4], 4U) == 0);

    /* Restore the complete plaintext using the prepared view. The 0x07
     * stamp stays in the plain header so the inner checksum stays identical. */
    size_t restored = size - XLINK_PROTECTED_OVERHEAD;
    uint8_t plain[sizeof(timed_end)];
    plain[0] = prepared.hop.remaining_hops;
    memcpy(plain + 1, prepared.header,
           (size_t)prepared.header_size + prepared.text_size);
    CHECK(xlink_protected_crc(plain, restored) == XLINK_OK);
    xlink_canonical_record_t sample;
    CHECK(xlink_canonical_decode(plain, restored, &sample) == XLINK_OK &&
          sample.payload_size == 4U &&
          memcmp(sample.payload, clear + 1 + clear[4], 4U) == 0);

    if (stamp) {
        CHECK(xlink_protected_prepare(plain, restored, scope, id, counter,
                                      stamp, output, sizeof(output),
                                      &prepared) == XLINK_INVALID);
    }
    /* The cipher owns text and tag. Geometry independently matches known
     * output after those spans are replaced by the provider's result. */
    size_t text_offset = (size_t)(decoded.text - fixture);
    memcpy(output + text_offset, decoded.text, decoded.text_size + 16U);
    CHECK(xlink_protected_crc(output, size) == XLINK_OK &&
          memcmp(output, fixture, size) == 0);
    return 0;
}

int main(void) {
    const xlink_protected_stamp_t stamp = {.epoch = 7, .reading_us = 20000};
    CHECK(compare(hop, sizeof(hop), XLINK_PROTECTED_HOP, 17, 10, NULL) == 0);
    CHECK(compare(end, sizeof(end), XLINK_PROTECTED_END, 19, 10, NULL) == 0);
    CHECK(compare(timed_end, sizeof(timed_end), XLINK_PROTECTED_END, 19, 11,
                  &stamp) == 0);
    uint8_t copy[sizeof(timed_end) + 1U];
    memset(copy, 0x5a, sizeof(copy));
    xlink_protected_view_t view = {.counter = 20};
    CHECK(xlink_protected_prepare(clear, sizeof(clear), XLINK_PROTECTED_END, 19,
                                  10, &stamp, copy, sizeof(timed_end) - 1U,
                                  &view) == XLINK_NO_SPACE);
    CHECK(copy[0] == 0x5a && copy[sizeof(copy) - 1U] == 0x5a &&
          view.counter == 20);
    CHECK(xlink_protected_prepare(clear, sizeof(clear), XLINK_PROTECTED_END, 19,
                                  UINT64_MAX, NULL, copy, sizeof(copy),
                                  &view) == XLINK_INVALID);
    for (size_t i = 0; i < sizeof(timed_end); ++i) {
        CHECK(xlink_protected_inspect(timed_end, i, &view) != XLINK_OK &&
              view.counter == 20);
    }
    memcpy(copy, timed_end, sizeof(timed_end));
    CHECK(xlink_protected_crc(copy, sizeof(copy)) == XLINK_OK);
    CHECK(xlink_protected_inspect(copy, sizeof(copy), &view) == XLINK_CORRUPT &&
          view.counter == 20);
    memcpy(copy, timed_end, sizeof(timed_end));
    copy[54] = 0;
    CHECK(xlink_protected_crc(copy, sizeof(timed_end)) == XLINK_OK);
    CHECK(xlink_protected_inspect(copy, sizeof(timed_end), &view) ==
              XLINK_CORRUPT &&
          view.counter == 20);
    memcpy(copy, end, sizeof(end));
    CHECK(xlink_protected_inspect(copy, sizeof(end), &view) == XLINK_OK);
    CHECK(xlink_canonical_forward(copy, sizeof(end), &view.hop) == XLINK_OK &&
          memcmp(end_forwarded, copy, sizeof(end)) == 0);
    CHECK(xlink_protected_inspect(copy, sizeof(end), &view) == XLINK_OK &&
          xlink_canonical_forward(copy, sizeof(end), &view.hop) ==
              XLINK_DENIED);
    return 0;
}
