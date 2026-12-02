/**
 * \file            link_crc.h
 * \brief           CRC-16/CCITT-FALSE for mutable, single-hop envelopes
 * \author          X-Gen Lab
 */
#ifndef XLINK_LINK_CRC_H
#define XLINK_LINK_CRC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static inline uint16_t link_crc16(const uint8_t* bytes, size_t size) {
    uint16_t crc = UINT16_C(0xffff);
    for (size_t i = 0; i < size; ++i) {
        crc ^= (uint16_t)((uint16_t)bytes[i] << 8U);
        for (unsigned bit = 0; bit < 8U; ++bit) {
            bool high = (crc & UINT16_C(0x8000)) != 0U;
            crc = (uint16_t)(crc << 1U);
            if (high) {
                crc ^= UINT16_C(0x1021);
            }
        }
    }
    return crc;
}
#endif /* XLINK_LINK_CRC_H */
