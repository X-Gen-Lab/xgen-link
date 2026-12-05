/**
 * \file            widths.c
 * \brief           Check generated signed, unsigned and array codecs
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink_schema.h"
#include <string.h>

int main(void) {
    const xlink_schema_numbers_t a = {
        .tiny = INT8_MIN,
        .signed32 = INT32_MIN,
        .large = INT64_MIN,
        .array16 = {UINT16_C(0xabcd), UINT16_C(0x1234)},
        .wide = UINT64_C(0xff00112233445566),
    };
    const uint8_t expected[] = {
        0x80, 0,    0,    0,    0x80, 0,    0,    0,    0,
        0,    0,    0,    0x80, 0xcd, 0xab, 0x34, 0x12, 0x66,
        0x55, 0x44, 0x33, 0x22, 0x11, 0,    0xff,
    };
    uint8_t wire[XLINK_SCHEMA_NUMBERS_BYTES];
    memset(wire, 0x5a, sizeof(wire));
    if (xlink_schema_numbers_encode(wire, sizeof(wire) - 1U, &a) !=
            XLINK_NO_SPACE ||
        wire[0] != 0x5a ||
        xlink_schema_numbers_encode(wire, sizeof(wire), &a) != XLINK_OK ||
        memcmp(wire, expected, sizeof(wire)) != 0) {
        return 1;
    }
    xlink_schema_numbers_t b = {.tiny = 17};
    if (xlink_schema_numbers_decode(wire, sizeof(wire) - 1U, &b) !=
            XLINK_CORRUPT ||
        b.tiny != 17 ||
        xlink_schema_numbers_decode(wire, sizeof(wire), &b) != XLINK_OK ||
        b.tiny != a.tiny || b.signed32 != a.signed32 || b.large != a.large ||
        b.array16[0] != a.array16[0] || b.array16[1] != a.array16[1] ||
        b.wide != a.wide) {
        return 2;
    }
    return 0;
}
