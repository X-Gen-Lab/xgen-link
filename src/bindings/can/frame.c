/**
 * \file            frame.c
 * \brief           Canonical single-hop frame geometry and isolation proof
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/can/frame.h>

#include <stddef.h>
#include <string.h>

uint8_t xlink_transport_mtu(uint8_t mode) {
    switch (mode) {
        case XLINK_TRANSPORT_SEGMENT_CLASSIC:
        case XLINK_TRANSPORT_COMPACT:
            return XLINK_TRANSPORT_CLASSIC_MTU;
        case XLINK_TRANSPORT_SEGMENT_FD:
            return XLINK_TRANSPORT_FD_MTU;
        default:
            return 0;
    }
}

/* The driver reports bytes on the bus, not the encoded four-bit DLC. */
static uint8_t dlc_bytes(uint8_t bytes) {
    if (bytes <= 8U) {
        return bytes;
    }
    if (bytes <= 24U) {
        return (uint8_t)((bytes + 3U) & ~3U);
    }
    if (bytes <= 32U) {
        return 32U;
    }
    return bytes <= 48U ? 48U : 64U;
}

static bool known_mtu(uint8_t mtu) {
    return mtu == XLINK_TRANSPORT_CLASSIC_MTU || mtu == XLINK_TRANSPORT_FD_MTU;
}

bool xlink_transport_frame_valid(const xlink_transport_frame_t* frame,
                                 uint8_t mtu) {
    if (!frame || !known_mtu(mtu) ||
        frame->can_id > XLINK_CAN_EXTENDED_ID_MAX || frame->size > mtu ||
        (!frame->data && frame->size)) {
        return false;
    }
    uint8_t flags = XLINK_TRANSPORT_EXTENDED;
    if (mtu == XLINK_TRANSPORT_FD_MTU) {
        flags |= XLINK_TRANSPORT_FD;
    }
    return frame->flags == flags && frame->size == dlc_bytes(frame->size);
}

typedef struct {
    uint8_t payload;
    uint8_t wire;
    uint8_t flags;
} geometry_t;

/* remaining is positive. Computing from the remaining length keeps the
 * 65535-byte tail representable on targets with 16-bit int. */
static bool geometry(uint8_t mtu, uint16_t total, uint16_t offset,
                     geometry_t* out) {
    uint8_t capacity = (uint8_t)(mtu - XLINK_TRANSPORT_SEGMENT_HEADER);
    if (offset >= total || offset % capacity) {
        return false;
    }
    uint16_t remaining = total - offset;
    out->payload = remaining < capacity ? (uint8_t)remaining : capacity;
    out->wire = dlc_bytes(XLINK_TRANSPORT_SEGMENT_HEADER + out->payload);
    out->flags = offset == 0 ? XLINK_TRANSPORT_FIRST : 0U;
    if (remaining == out->payload) {
        out->flags |= XLINK_TRANSPORT_LAST;
    }
    return true;
}

xlink_status_t xlink_transport_segment_encode(uint8_t mtu, uint8_t transfer_id,
                                              const uint8_t* record,
                                              uint16_t total, uint16_t offset,
                                              uint8_t* out, uint8_t capacity,
                                              uint8_t* size, uint16_t* next) {
    geometry_t part;
    if (!known_mtu(mtu) || !record || !out || !size || !next ||
        !geometry(mtu, total, offset, &part)) {
        return XLINK_INVALID;
    }
    if (capacity < part.wire) {
        return XLINK_NO_SPACE;
    }
    uint16_t field = offset ? offset : total;
    out[0] = part.flags;
    out[1] = transfer_id;
    out[2] = (uint8_t)field;
    out[3] = (uint8_t)(field >> 8);
    memcpy(out + XLINK_TRANSPORT_SEGMENT_HEADER, record + offset, part.payload);
    uint8_t used = XLINK_TRANSPORT_SEGMENT_HEADER + part.payload;
    memset(out + used, 0, part.wire - used);
    *size = part.wire;
    *next = offset + part.payload;
    return XLINK_OK;
}

xlink_status_t
xlink_transport_segment_decode(uint8_t mtu, const uint8_t* data, uint8_t size,
                               uint16_t active_total,
                               xlink_transport_segment_t* segment) {
    if (!known_mtu(mtu) || !data || !segment) {
        return XLINK_INVALID;
    }
    if (size < XLINK_TRANSPORT_SEGMENT_HEADER || size > mtu) {
        return XLINK_CORRUPT;
    }
    bool first = (data[0] & XLINK_TRANSPORT_FIRST) != 0;
    uint16_t field = (uint16_t)(data[2] | ((uint16_t)data[3] << 8));
    uint16_t total = first ? field : active_total;
    uint16_t offset = first ? 0U : field;
    geometry_t part;
    if (!geometry(mtu, total, offset, &part) || data[0] != part.flags ||
        size != part.wire) {
        return XLINK_CORRUPT;
    }
    for (unsigned i = XLINK_TRANSPORT_SEGMENT_HEADER + part.payload; i < size;
         ++i) {
        if (data[i]) {
            return XLINK_CORRUPT;
        }
    }
    *segment = (xlink_transport_segment_t){
        .data = data + XLINK_TRANSPORT_SEGMENT_HEADER,
        .total = total,
        .offset = offset,
        .size = part.payload,
        .transfer_id = data[1],
        .first = first,
        .last = (part.flags & XLINK_TRANSPORT_LAST) != 0};
    return XLINK_OK;
}

bool xlink_transport_barrier_ready(const xlink_transport_barrier_t* barrier,
                                   uint64_t now_us, uint32_t residence_us) {
    return barrier && barrier->both_closed && barrier->queues_drained &&
           barrier->mapping_confirmed && now_us >= barrier->last_release_us &&
           now_us - barrier->last_release_us >= residence_us;
}
