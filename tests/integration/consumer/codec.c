/**
 * \file            codec.c
 * \brief           Consume pure record codecs from standalone C or C++
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdint.h>
#include <string.h>
#include <xlink/codec/canonical.h>
#include <xlink/codec/compact.h>

int main(void) {
    const uint8_t payload[] = {0x85, 0xff, 0x2d, 0};
    size_t record_size = 0;
    if (xlink_canonical_size(XLINK_CANONICAL_SAMPLE, sizeof(payload),
                             &record_size) != XLINK_OK ||
        record_size != 51) {
        return 1;
    }
    uint8_t bytes[8];
    if (xlink_compact_encode(UINT32_C(0x01020304), payload, sizeof(payload),
                             bytes, sizeof(bytes)) != XLINK_OK ||
        bytes[0] != 4 || bytes[3] != 1) {
        return 2;
    }
    xlink_compact_sample_t sample;
    return xlink_compact_decode(bytes, sizeof(bytes), &sample) == XLINK_OK &&
                   sample.sequence == UINT32_C(0x01020304) &&
                   sample.payload == bytes + 4 &&
                   memcmp(sample.payload, payload, sizeof(payload)) == 0
               ? 0
               : 3;
}
