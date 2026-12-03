/**
 * \file            crc32c.h
 * \brief           Table-free Castagnoli checksum for bounded byte spans
 * \author          X-Gen Lab
 */
#ifndef XLINK_CRC32C_INTERNAL_H
#define XLINK_CRC32C_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

/** \brief           Check a complete CRC32C span without a lookup table. */
static inline uint32_t xlink_crc32c_value(const uint8_t* bytes, size_t count) {
    uint32_t crc = UINT32_MAX;
    while (count != 0U) {
        crc ^= *bytes++;
        for (uint8_t bit = 0; bit < 8U; ++bit) {
            uint32_t mask = (uint32_t)0U - (crc & 1U);
            crc = (crc >> 1U) ^ (UINT32_C(0x82f63b78) & mask);
        }
        --count;
    }
    return ~crc;
}

#endif /* XLINK_CRC32C_INTERNAL_H */
