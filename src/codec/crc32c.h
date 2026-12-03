/**
 * \file            crc32c.h
 * \brief           Table-free Castagnoli checksum for bounded byte spans
 * \author          X-Gen Lab
 */
#ifndef XLINK_CRC32C_INTERNAL_H
#define XLINK_CRC32C_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

/** \brief           Advance the reflected Castagnoli accumulator without a
 * lookup table. */
static inline uint32_t xlink_crc32c_update(uint32_t crc, const uint8_t* bytes,
                                           size_t count) {
    while (count != 0U) {
        crc ^= *bytes++;
        for (uint8_t bit = 0; bit < 8U; ++bit) {
            uint32_t mask = (uint32_t)0U - (crc & 1U);
            crc = (crc >> 1U) ^ (UINT32_C(0x82f63b78) & mask);
        }
        --count;
    }
    return crc;
}

static inline uint32_t xlink_crc32c_value(const uint8_t* bytes, size_t count) {
    return ~xlink_crc32c_update(UINT32_MAX, bytes, count);
}

#endif /* XLINK_CRC32C_INTERNAL_H */
