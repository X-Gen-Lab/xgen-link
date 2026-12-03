/**
 * \file            sample_internal.h
 * \brief           Fixed-width Compact write for validated spans
 * \author          X-Gen Lab
 */
#ifndef XLINK_CODEC_COMPACT_INTERNAL_H
#define XLINK_CODEC_COMPACT_INTERNAL_H

#include "../bytes.h"
#include <string.h>
#include <xlink/codec/compact.h>

/* The dedicated publisher already checks extent at its synchronous COPY port.
 * Keep this single byte layout available without another stack frame on AVR. */
static inline void xlink_compact_write(uint8_t* out, uint32_t sequence,
                                       const uint8_t* payload) {
    xlink_put32(out, sequence);
    memcpy(out + 4U, payload, XLINK_COMPACT_PAYLOAD_SIZE);
}

#endif /* XLINK_CODEC_COMPACT_INTERNAL_H */
