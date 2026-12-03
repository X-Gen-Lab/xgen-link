/**
 * \file            sample.c
 * \brief           Encode and borrow a Compact sample without runtime state
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/codec/compact.h>

#include "sample_internal.h"

xlink_status_t xlink_compact_encode(uint32_t sequence, const uint8_t* payload,
                                    size_t payload_size, uint8_t* out,
                                    size_t capacity) {
    if (!out || !payload || payload_size != XLINK_COMPACT_PAYLOAD_SIZE) {
        return XLINK_INVALID;
    }
    if (capacity < XLINK_COMPACT_RECORD_SIZE) {
        return XLINK_NO_SPACE;
    }
    xlink_compact_write(out, sequence, payload);
    return XLINK_OK;
}

xlink_status_t xlink_compact_decode(const uint8_t* wire, size_t size,
                                    xlink_compact_sample_t* out) {
    if (!wire || !out) {
        return XLINK_INVALID;
    }
    if (size != XLINK_COMPACT_RECORD_SIZE) {
        return XLINK_CORRUPT;
    }
    *out = (xlink_compact_sample_t){.sequence = xlink_get32(wire),
                                    .payload = wire + 4U};
    return XLINK_OK;
}
