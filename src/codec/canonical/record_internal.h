/**
 * \file            record_internal.h
 * \brief           Canonical header geometry shared with protected envelopes
 * \author          X-Gen Lab
 */
#ifndef XLINK_CANONICAL_RECORD_INTERNAL_H
#define XLINK_CANONICAL_RECORD_INTERNAL_H

#include <xlink/codec/canonical.h>

enum { XLINK_CANONICAL_BASE_HEADER = 16, XLINK_CANONICAL_CRC_BYTES = 4 };

/* Read bounded visible metadata without asserting the integrity of any CRC. */
xlink_status_t xlink_canonical_header_inspect(const uint8_t* header,
                                              size_t header_size,
                                              xlink_canonical_hop_t* out);

#endif /* XLINK_CANONICAL_RECORD_INTERNAL_H */
