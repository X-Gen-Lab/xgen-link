/**
 * \file            codec.c
 * \brief           Execute the release codec against the fixed corpus on a
 * target ABI \author          X-Gen Lab \version         3.0.0 \date 2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "wire_cases.h"
#include <string.h>
#include <xlink/codec/canonical.h>
#include <xlink/codec/compact.h>

/* The Linux emulator enters a freestanding image. These memory primitives let
 * the production codecs run without any cross sysroot or host C library. */
void* memcpy(void* out, const void* in, size_t size) {
    uint8_t* target = out;
    const uint8_t* source = in;
    for (size_t i = 0; i < size; ++i) {
        target[i] = source[i];
    }
    return out;
}

void* memset(void* out, int value, size_t size) {
    uint8_t* target = out;
    for (size_t i = 0; i < size; ++i) {
        target[i] = (uint8_t)value;
    }
    return out;
}

int memcmp(const void* left, const void* right, size_t size) {
    const uint8_t* a = left;
    const uint8_t* b = right;
    for (size_t i = 0; i < size; ++i) {
        if (a[i] != b[i]) {
            return (int)a[i] - (int)b[i];
        }
    }
    return 0;
}

int xlink_abi_contract(void) {
    uint16_t order = 0x0102;
    if (*(const uint8_t*)&order != TARGET_FIRST_BYTE) {
        return 1;
    }
    xlink_canonical_record_t record;
    uint8_t encoded[sizeof(reply_wire)];
    size_t written;
    if (xlink_canonical_decode(sample_wire, sizeof(sample_wire), &record) !=
            XLINK_OK ||
        record.domain != 1 || record.source != 257 ||
        record.destination != 258 || record.source_generation != 7 ||
        record.target_generation != 9 || record.payload_size != 4 ||
        record.identity.sequence != UINT32_C(0x01020304) ||
        xlink_canonical_encode(&record, encoded, sizeof(encoded), &written) !=
            XLINK_OK ||
        written != sizeof(sample_wire) ||
        memcmp(encoded, sample_wire, written) != 0) {
        return 2;
    }
    xlink_compact_sample_t compact;
    if (xlink_compact_decode(compact_wire, sizeof(compact_wire), &compact) !=
            XLINK_OK ||
        compact.sequence != record.identity.sequence ||
        memcmp(compact.payload, record.payload, record.payload_size) != 0 ||
        xlink_compact_encode(compact.sequence, compact.payload, 4, encoded,
                             sizeof(encoded)) != XLINK_OK ||
        memcmp(encoded, compact_wire, sizeof(compact_wire)) != 0) {
        return 3;
    }
    if (xlink_canonical_decode(reply_wire, sizeof(reply_wire), &record) !=
            XLINK_OK ||
        record.kind != XLINK_CANONICAL_RESPONSE ||
        record.identity.rpc.requester_generation != 7 ||
        record.identity.rpc.transaction_id != 64 ||
        xlink_canonical_encode(&record, encoded, sizeof(encoded), &written) !=
            XLINK_OK ||
        written != sizeof(reply_wire) || memcmp(encoded, reply_wire, written)) {
        return 4;
    }
    encoded[written - 1U] ^= 1U;
    return xlink_canonical_decode(encoded, written, &record) == XLINK_CORRUPT
               ? 0
               : 5;
}
