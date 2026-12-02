/**
 * \file            test_wire.c
 * \brief           Independent flagship packet vectors and format boundaries
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink/wire.h"

#include <stdio.h>
#include <string.h>

#define CHECK(test)                                                            \
    do {                                                                       \
        if (!(test)) {                                                         \
            fprintf(stderr, "wire:%d: %s\n", __LINE__, #test);                 \
            return 1;                                                          \
        }                                                                      \
    } while (0)

static int check_golden(void) {
    static const uint8_t expected[] = {
        0x11, 0x0b, 0x07, 0x12, 0x34, 0x12, 0x02, 0x00, 0xcd,
        0xab, 0x02, 0x01, 0x04, 0x03, 0x02, 0x01, 0x03, 0x00,
        0x41, 0x00, 0x42, 0xa9, 0x33, 0xb3, 0x7c,
    };
    static const uint8_t payload[] = {0x41, 0x00, 0x42};
    xlink_msg_t message = {.source = 0x1234U,
                           .destination = 2U,
                           .port = 0xabcdU,
                           .session = UINT32_C(0x01020304),
                           .type = XLINK_DATA,
                           .hops = 7,
                           .priority = 3,
                           .flags = XLINK_F_RELIABLE,
                           .sequence = 0x0102U,
                           .payload = payload,
                           .payload_len = sizeof(payload)};
    uint8_t frame[sizeof(expected)];
    size_t length = 101U;
    CHECK(xlink_crc32c((const uint8_t*)"123456789", 9U) ==
          UINT32_C(0xe3069283));
    CHECK(xlink_wire_measure(&message, &length) == XLINK_OK &&
          length == sizeof(frame));
    CHECK(xlink_wire_encode(&message, frame, sizeof(frame), &length) ==
          XLINK_OK);
    CHECK(memcmp(expected, frame, sizeof(frame)) == 0);
    CHECK(xlink_wire_encode(&message, frame, sizeof(frame) - 1U, &length) ==
          XLINK_NO_SPACE);
    for (size_t cut = 0; cut < sizeof(frame); ++cut) {
        CHECK(xlink_wire_decode(frame, cut, &message) != XLINK_OK);
        CHECK(message.source == 0x1234U);
    }
    frame[2] = 0;
    CHECK(xlink_wire_decode(frame, sizeof(frame), &message) == XLINK_OK);
    CHECK(message.hops == 0 && message.priority == 3 &&
          message.payload_len == 3);
    CHECK(message.payload == frame + XLINK_WIRE_HEADER_SIZE);
    frame[18] ^= 1U;
    CHECK(xlink_wire_decode(frame, sizeof(frame), &message) == XLINK_CORRUPT);
    return 0;
}

static int check_extensions(void) {
    uint8_t tlvs[32] = {0x5e, 0, 0x5e, 0};
    const uint8_t payload[] = {0};
    xlink_msg_t message = {.source = 1,
                           .destination = 2,
                           .type = XLINK_DATA,
                           .extensions = tlvs,
                           .extensions_len = 4,
                           .payload = payload,
                           .payload_len = 1};
    size_t bytes = 0;
    CHECK(xlink_wire_measure(&message, &bytes) == XLINK_OK && bytes == 27U);
    message.extensions_len = 3;
    CHECK(xlink_wire_measure(&message, &bytes) != XLINK_OK && bytes == 27U);
    message.extensions_len = 4;
    tlvs[2] = 0x89;
    CHECK(xlink_wire_measure(&message, &bytes) == XLINK_UNSUPPORTED);
    message.type = XLINK_RESPONSE;
    message.extensions_len = 0;
    CHECK(xlink_wire_measure(&message, &bytes) != XLINK_OK);
    xlink_wire_reference(tlvs, UINT32_C(0x10203040), UINT16_C(0xabcd));
    message.extensions_len = XLINK_REFERENCE_SIZE;
    CHECK(xlink_wire_measure(&message, &bytes) == XLINK_OK);
    uint32_t session;
    uint16_t sequence;
    CHECK(xlink_wire_get_reference(&message, &session, &sequence) == XLINK_OK);
    CHECK(session == UINT32_C(0x10203040) && sequence == UINT16_C(0xabcd));
    memcpy(tlvs + XLINK_REFERENCE_SIZE, tlvs, XLINK_REFERENCE_SIZE);
    message.extensions_len *= 2U;
    CHECK(xlink_wire_measure(&message, &bytes) != XLINK_OK);
    message.extensions_len = XLINK_REFERENCE_SIZE;
    message.type = XLINK_ACK;
    CHECK(xlink_wire_measure(&message, &bytes) != XLINK_OK);
    message.payload_len = 0;
    CHECK(xlink_wire_measure(&message, &bytes) == XLINK_OK);
    message.flags = XLINK_F_RELIABLE;
    CHECK(xlink_wire_measure(&message, &bytes) != XLINK_OK);
    return 0;
}

static int check_limits(void) {
    xlink_msg_t message = {
        .source = 0x7fff, .destination = 0xffff, .type = XLINK_EVENT};
    size_t bytes;
    CHECK(xlink_wire_measure(&message, &bytes) == XLINK_OK);
    message.flags = XLINK_F_RELIABLE;
    CHECK(xlink_wire_measure(&message, &bytes) != XLINK_OK);
    message.flags = 0;
    message.source = 0x8000;
    CHECK(xlink_wire_measure(&message, &bytes) != XLINK_OK);
    message.source = 1;
    message.destination = 1;
    uint8_t extensions[238] = {0x01, 235};
    message.extensions = extensions;
    message.extensions_len = 237;
    CHECK(xlink_wire_measure(&message, &bytes) == XLINK_OK && bytes == 259U);
    message.extensions_len++;
    CHECK(xlink_wire_measure(&message, &bytes) != XLINK_OK);
    message.extensions_len = 0;
    message.flags = XLINK_F_SECURE;
    CHECK(xlink_wire_measure(&message, &bytes) != XLINK_OK);
    return 0;
}

int main(void) {
    return check_golden() || check_extensions() || check_limits();
}
