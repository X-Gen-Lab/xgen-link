/**
 * \file            compact_ffi.c
 * \brief           Fixed-width Rust boundary for the installed Compact codec
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/codec/compact.h>

_Static_assert(XLINK_COMPACT_RECORD_SIZE == 8 &&
                   XLINK_COMPACT_PAYLOAD_SIZE == 4,
               "Rust Compact sample dimensions must match the C SDK");
_Static_assert(XLINK_OK == 0 && XLINK_INVALID == 1 && XLINK_NO_SPACE == 2 &&
                   XLINK_CORRUPT == 9,
               "Rust Compact result codes must match the C SDK");

/* C enum widths vary across ABIs. Only the normalized result crosses into Rust.
 */
uint8_t xlink_rust_compact_encode(uint32_t sequence, const uint8_t* payload,
                                  uint8_t* output, size_t capacity) {
    return (uint8_t)xlink_compact_encode(
        sequence, payload, XLINK_COMPACT_PAYLOAD_SIZE, output, capacity);
}

uint8_t xlink_rust_compact_decode(const uint8_t* wire, size_t size,
                                  uint32_t* sequence, const uint8_t** payload) {
    xlink_compact_sample_t sample;
    uint8_t status = (uint8_t)xlink_compact_decode(wire, size, &sample);
    if (status == XLINK_OK) {
        *sequence = sample.sequence;
        *payload = sample.payload;
    }
    return status;
}
