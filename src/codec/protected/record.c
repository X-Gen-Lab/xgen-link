/**
 * \file            record.c
 * \brief           Independent geometry of protected Canonical envelopes
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/codec/protected.h>

#include "../bytes.h"
#include "../canonical/record_internal.h"
#include "../crc32c.h"
#include <stdbool.h>
#include <string.h>

enum {
    DESC_BYTES = 13,
    TAG_BYTES = 16,
    PREFIX_BYTES = 1 + DESC_BYTES,
    CRC_BYTES = XLINK_CANONICAL_CRC_BYTES,
    BASE = XLINK_CANONICAL_BASE_HEADER,
    HOP_BYTES = 1 + CRC_BYTES,
    STAMP = 7,
    STAMP_BYTES = 12,
    MIN_RECORD = PREFIX_BYTES + BASE + CRC_BYTES + TAG_BYTES + CRC_BYTES
};

_Static_assert(DESC_BYTES + TAG_BYTES == XLINK_PROTECTED_OVERHEAD,
               "protected overhead");
_Static_assert(2U + STAMP_BYTES == XLINK_PROTECTED_STAMP_OVERHEAD,
               "timestamp overhead");

static bool known_scope(uint8_t scope) {
    return scope == XLINK_PROTECTED_HOP || scope == XLINK_PROTECTED_END;
}

static uint64_t get64(const uint8_t* p) {
    return (uint64_t)xlink_get32(p) | ((uint64_t)xlink_get32(p + 4U) << 32U);
}

static void put64(uint8_t* p, uint64_t value) {
    xlink_put32(p, (uint32_t)value);
    xlink_put32(p + 4U, (uint32_t)(value >> 32U));
}

/* Geometry and ordering are already checked by the Canonical inspector. */
static const uint8_t* timestamp_position(const uint8_t* header) {
    const uint8_t* end = header + header[3];
    const uint8_t* p = header + BASE;
    while (p < end && (p[0] & 0x7fU) < STAMP) {
        p += 2U + p[1];
    }
    return p;
}

static bool stamp_at(const uint8_t* p, const uint8_t* end) {
    return p < end && (p[0] & 0x7fU) == STAMP;
}

static void view_spans(xlink_protected_view_t* view, const uint8_t* wire,
                       size_t size) {
    view->hop.size = size;
    view->hop.remaining_hops = wire[0];
    view->scope = wire[1];
    view->association = xlink_get32(wire + 2);
    view->counter = get64(wire + 6);
    view->header = wire + PREFIX_BYTES;
    view->header_size = view->header[3];
    view->text_size = (size_t)xlink_get16(view->header + 4) + CRC_BYTES;
    view->aad = wire + 1;
    view->aad_size = DESC_BYTES + (size_t)view->header_size;
    view->text = view->header + view->header_size;
    view->tag = view->text + view->text_size;
}

xlink_status_t xlink_protected_inspect(const uint8_t* wire, size_t size,
                                       xlink_protected_view_t* out) {
    if (!wire || !out) {
        return XLINK_INVALID;
    }
    if (size < MIN_RECORD) {
        return XLINK_CORRUPT;
    }
    if (!known_scope(wire[1]) || get64(wire + 6) == UINT64_MAX) {
        return XLINK_DENIED;
    }
    const uint8_t* header = wire + PREFIX_BYTES;
    uint8_t h = header[3];
    size_t body = size - PREFIX_BYTES - CRC_BYTES - TAG_BYTES - CRC_BYTES;
    if (h < BASE || h > body || body - h != xlink_get16(header + 4) ||
        xlink_crc32c_value(wire, size - CRC_BYTES) !=
            xlink_get32(wire + size - CRC_BYTES)) {
        return XLINK_CORRUPT;
    }
    xlink_protected_view_t fresh = {0};
    xlink_status_t status =
        xlink_canonical_header_inspect(header, h, &fresh.hop);
    if (status != XLINK_OK) {
        return status;
    }
    const uint8_t* stamp = timestamp_position(header);
    if (stamp_at(stamp, header + h)) {
        if (stamp[0] != STAMP || stamp[1] != STAMP_BYTES ||
            !xlink_get32(stamp + 2U)) {
            return XLINK_CORRUPT;
        }
        fresh.stamp.epoch = xlink_get32(stamp + 2U);
        fresh.stamp.reading_us = get64(stamp + 6U);
    }
    view_spans(&fresh, wire, size);
    *out = fresh;
    return XLINK_OK;
}

xlink_status_t xlink_protected_prepare(const uint8_t* plain, size_t plain_size,
                                       uint8_t scope, uint32_t association,
                                       uint64_t counter,
                                       const xlink_protected_stamp_t* stamp,
                                       uint8_t* out, size_t capacity,
                                       xlink_protected_view_t* view) {
    if (!plain || !out || !view || !known_scope(scope) ||
        counter == UINT64_MAX || (stamp && !stamp->epoch)) {
        return XLINK_INVALID;
    }
    xlink_protected_view_t fresh = {0};
    xlink_status_t status =
        xlink_canonical_inspect(plain, plain_size, &fresh.hop);
    if (status != XLINK_OK) {
        return status;
    }
    const uint8_t* header = plain + 1U;
    size_t h = header[3];
    const uint8_t* position = timestamp_position(header);
    if (stamp_at(position, header + h)) {
        return XLINK_INVALID;
    }
    size_t added = stamp ? XLINK_PROTECTED_STAMP_OVERHEAD : 0U;
    size_t extra = XLINK_PROTECTED_OVERHEAD + added;
    if (h + added > UINT8_MAX || capacity < extra ||
        plain_size > capacity - extra) {
        return XLINK_NO_SPACE;
    }

    out[0] = plain[0];
    out[1] = scope;
    xlink_put32(out + 2U, association);
    put64(out + 6U, counter);
    uint8_t* dst = out + PREFIX_BYTES;
    if (stamp) {
        size_t first = (size_t)(position - header);
        memcpy(dst, header, first);
        dst[3] = (uint8_t)(h + added);
        uint8_t* extension = dst + first;
        extension[0] = STAMP;
        extension[1] = STAMP_BYTES;
        xlink_put32(extension + 2U, stamp->epoch);
        put64(extension + 6U, stamp->reading_us);
        memcpy(extension + added, position, h - first);
        fresh.stamp = *stamp;
    } else {
        memcpy(dst, header, h);
    }
    size_t size = plain_size + extra;
    size_t clear_body = plain_size - HOP_BYTES - CRC_BYTES;
    size_t text_size = clear_body - h;
    uint8_t* text = dst + h + added;
    memcpy(text, header + h, text_size + CRC_BYTES);
    if (stamp) {
        xlink_put32(text + text_size,
                    xlink_crc32c_value(dst, clear_body + added));
    }
    memset(text + text_size + CRC_BYTES, 0, TAG_BYTES + CRC_BYTES);
    view_spans(&fresh, out, size);
    *view = fresh;
    return XLINK_OK;
}

xlink_status_t xlink_protected_crc(uint8_t* owned, size_t size) {
    if (!owned || size < HOP_BYTES) {
        return XLINK_INVALID;
    }
    xlink_put32(owned + size - CRC_BYTES,
                xlink_crc32c_value(owned, size - CRC_BYTES));
    return XLINK_OK;
}
