/**
 * \file            compact_internal.h
 * \brief           Fixed eight-byte velocity SAMPLE encoding
 * \author          X-Gen Lab
 */
#ifndef XLINK_COMPACT_INTERNAL_H
#define XLINK_COMPACT_INTERNAL_H

#include "../codec/bytes.h"
#include <string.h>

static inline void xlink_transport_compact_write(uint8_t out[8],
                                                 uint32_t sequence,
                                                 const uint8_t payload[4]) {
    xlink_put32(out, sequence);
    memcpy(out + 4, payload, 4);
}

#endif /* XLINK_COMPACT_INTERNAL_H */
