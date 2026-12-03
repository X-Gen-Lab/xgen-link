/**
 * \file            bytes.h
 * \brief           Unaligned little-endian reads and writes for validated byte
 * spans \author          X-Gen Lab
 */
#ifndef XLINK_BYTES_H
#define XLINK_BYTES_H

#include <stdint.h>

/** \brief           Use byte access on potentially unaligned Wire input. */
static inline uint16_t xlink_get16(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8U));
}

/** \brief           Widen before shifting on targets with a 16-bit int. */
static inline uint32_t xlink_get32(const uint8_t* p) {
    return (uint32_t)xlink_get16(p) | ((uint32_t)xlink_get16(p + 2U) << 16U);
}

/** \brief           Write a fixed-width little-endian field to a checked span.
 */
static inline void xlink_put16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8U);
}

/** \brief           Encode both words independently of native alignment. */
static inline void xlink_put32(uint8_t* p, uint32_t v) {
    xlink_put16(p, (uint16_t)v);
    xlink_put16(p + 2U, (uint16_t)(v >> 16U));
}

#endif /* XLINK_BYTES_H */
