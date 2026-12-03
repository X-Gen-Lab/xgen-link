/**
 * \file            segments.c
 * \brief           Shared ordered single-hop segmentation for limited-MTU links
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "segments_internal.h"
#include <xlink/config.h>

#include <string.h>

#define SEGMENT_START 0x80U
#define SEGMENT_END   0x40U

size_t xlink_segment_dlc_size(size_t required) {
    if (required <= 8U) {
        return required;
    }
    if (required <= 24U) {
        return (required + 3U) & ~(size_t)3U;
    }
    if (required <= 32U) {
        return 32U;
    }
    return required <= 48U ? 48U : 64U;
}

size_t xlink_segment_write(uint8_t* frame, uint16_t frame_mtu,
                           uint8_t transfer_id, const uint8_t* packet,
                           uint16_t total, uint16_t offset) {
    size_t remaining = (size_t)total - offset;
    size_t chunk = (size_t)frame_mtu - XLINK_SEGMENT_HEADER;
    bool last = remaining <= chunk;
    if (last) {
        chunk = remaining;
    }
    uint16_t field = offset == 0U ? total : offset;
    frame[0] = (uint8_t)(transfer_id | (offset == 0U ? SEGMENT_START : 0U) |
                         (last ? SEGMENT_END : 0U));
    frame[1] = (uint8_t)field;
    frame[2] = (uint8_t)(field >> 8U);
    memcpy(frame + XLINK_SEGMENT_HEADER, packet + offset, chunk);
    return XLINK_SEGMENT_HEADER + chunk;
}

xlink_status_t xlink_record_tx_init(xlink_record_tx_t* tx, uint8_t* packet,
                                    size_t capacity, uint8_t* frame,
                                    uint16_t frame_mtu,
                                    xlink_link_write_fn write, void* context) {
    if (tx == NULL || packet == NULL || capacity == 0U || frame == NULL ||
        packet == frame || frame_mtu <= XLINK_SEGMENT_HEADER || write == NULL) {
        return XLINK_INVALID;
    }
    *tx = (xlink_record_tx_t){.packet = packet,
                              .capacity = capacity,
                              .frame = frame,
                              .frame_mtu = frame_mtu,
                              .write = write,
                              .context = context};
    return XLINK_OK;
}

xlink_status_t xlink_record_send(void* adapter, uint32_t next_hop,
                                 const uint8_t* packet, size_t size,
                                 uint8_t priority) {
    xlink_record_tx_t* tx = adapter;
    if (tx == NULL || packet == NULL || size == 0U || priority > 7U) {
        return XLINK_INVALID;
    }
    if (size > tx->capacity || size > UINT16_MAX) {
        return XLINK_NO_SPACE;
    }
#if !XLINK_HAS_FRAGMENTATION
    if (size > (size_t)tx->frame_mtu - XLINK_SEGMENT_HEADER) {
        return XLINK_UNSUPPORTED;
    }
#endif
    if (tx->size != 0U) {
        return XLINK_BUSY;
    }
    memcpy(tx->packet, packet, size);
    tx->size = (uint16_t)size;
    tx->offset = 0U;
    tx->next_hop = next_hop;
    tx->priority = priority;
    tx->transfer_id = (uint8_t)((tx->transfer_id + 1U) & XLINK_TRANSFER_MASK);
    return XLINK_OK;
}

xlink_status_t xlink_record_flush(xlink_record_tx_t* tx, size_t budget) {
    if (tx == NULL) {
        return XLINK_INVALID;
    }
    while (tx->size != 0U && budget > 0U) {
        size_t useful =
            xlink_segment_write(tx->frame, tx->frame_mtu, tx->transfer_id,
                                tx->packet, tx->size, tx->offset);
        xlink_status_t status = tx->write(tx->context, tx->next_hop, tx->frame,
                                          useful, tx->priority);
        if (status != XLINK_OK) {
            if (status != XLINK_BUSY) {
                tx->size = 0U;
            }
            return status;
        }
        tx->offset = (uint16_t)(tx->offset + (useful - XLINK_SEGMENT_HEADER));
        if (tx->offset == tx->size) {
            tx->size = 0U;
        }
        --budget;
    }
    return XLINK_OK;
}

xlink_status_t xlink_reassembly_init(xlink_reassembly_t* rx, uint16_t frame_mtu,
                                     uint16_t mtu,
                                     xlink_reassembly_slot_t* slots,
                                     size_t count, uint8_t* arena, size_t bytes,
                                     uint32_t timeout_ms) {
    if (rx == NULL || frame_mtu <= XLINK_SEGMENT_HEADER || mtu == 0U ||
        slots == NULL || count == 0U || arena == NULL ||
        count > SIZE_MAX / sizeof(*slots) || timeout_ms == 0U ||
        timeout_ms >= UINT32_C(0x80000000)) {
        return XLINK_INVALID;
    }
    if (count > bytes / mtu) {
        return XLINK_NO_SPACE;
    }
    memset(slots, 0, count * sizeof(*slots));
    *rx = (xlink_reassembly_t){.slots = slots,
                               .arena = arena,
                               .count = count,
                               .mtu = mtu,
                               .frame_mtu = frame_mtu,
                               .timeout_ms = timeout_ms};
    return XLINK_OK;
}

static xlink_status_t deliver(xlink_reassembly_t* rx, size_t index,
                              xlink_link_receive_fn receive, void* context) {
    xlink_reassembly_slot_t* slot = &rx->slots[index];
    xlink_status_t status = receive(context, slot->neighbor,
                                    rx->arena + index * rx->mtu, slot->size);
    if (status != XLINK_BUSY) {
        slot->size = 0U;
    }
    return status;
}

xlink_status_t xlink_reassembly_poll(xlink_reassembly_t* rx, uint32_t now_ms,
                                     xlink_link_receive_fn receive,
                                     void* context) {
    if (rx == NULL || receive == NULL) {
        return XLINK_INVALID;
    }
    xlink_status_t first_error = XLINK_OK;
    for (size_t i = 0; i < rx->count; ++i) {
        xlink_reassembly_slot_t* slot = &rx->slots[i];
        if (slot->size == 0U) {
            continue;
        }
        xlink_status_t status = XLINK_OK;
        if (now_ms - slot->started_ms >= rx->timeout_ms) {
            slot->size = 0U;
            status = XLINK_TIMEOUT;
        } else if (slot->offset == slot->size) {
            status = deliver(rx, i, receive, context);
        }
        if (first_error == XLINK_OK) {
            first_error = status;
        }
    }
    return first_error;
}

xlink_status_t xlink_segment_input(xlink_reassembly_t* rx, uint32_t now_ms,
                                   uint32_t key, uint32_t neighbor,
                                   const uint8_t* data, size_t size,
                                   bool padded_dlc,
                                   xlink_link_receive_fn receive,
                                   void* context) {
    if (rx == NULL || data == NULL || receive == NULL) {
        return XLINK_INVALID;
    }
    if (size <= XLINK_SEGMENT_HEADER || size > rx->frame_mtu) {
        return XLINK_CORRUPT;
    }
    uint8_t control = data[0];
    uint8_t transfer = control & XLINK_TRANSFER_MASK;
    uint16_t field = (uint16_t)(data[1] | ((uint16_t)data[2] << 8U));
    bool start = (control & SEGMENT_START) != 0U;
    bool end = (control & SEGMENT_END) != 0U;
#if !XLINK_HAS_FRAGMENTATION
    if (!start || !end) {
        return XLINK_UNSUPPORTED;
    }
#endif
    size_t free_index = rx->count;
    size_t index = rx->count;
    for (size_t i = 0; i < rx->count; ++i) {
        xlink_reassembly_slot_t* slot = &rx->slots[i];
        if (slot->size != 0U && now_ms - slot->started_ms >= rx->timeout_ms) {
            slot->size = 0U;
        }
        if (slot->size == 0U && free_index == rx->count) {
            free_index = i;
        }
        if (slot->size != 0U && slot->key == key &&
            slot->transfer_id == transfer) {
            index = i;
        }
    }
    if (start) {
        if (field == 0U || field > rx->mtu) {
            return field == 0U ? XLINK_CORRUPT : XLINK_NO_SPACE;
        }
        if (index != rx->count) {
            return XLINK_DUPLICATE;
        }
        if (free_index == rx->count) {
            return XLINK_BUSY;
        }
        index = free_index;
    } else if (index == rx->count) {
        return XLINK_NOT_FOUND;
    }
    xlink_reassembly_slot_t* slot = &rx->slots[index];
    uint16_t offset = start ? 0U : slot->offset;
    if (!start && (offset != field || offset == slot->size)) {
        return XLINK_CORRUPT;
    }
    uint16_t total = start ? field : slot->size;
    size_t remaining = (size_t)total - offset;
    size_t chunk = (size_t)rx->frame_mtu - XLINK_SEGMENT_HEADER;
    if (end != (remaining <= chunk)) {
        return XLINK_CORRUPT;
    }
    if (end) {
        chunk = remaining;
    }
    size_t useful = XLINK_SEGMENT_HEADER + chunk;
    if (size != (padded_dlc ? xlink_segment_dlc_size(useful) : useful)) {
        return XLINK_CORRUPT;
    }
    for (size_t i = useful; i < size; ++i) {
        if (data[i] != 0U) {
            return XLINK_CORRUPT;
        }
    }
    /* Commit only after length, offset, total size and padding agree. */
    if (start) {
        *slot = (xlink_reassembly_slot_t){.key = key,
                                          .neighbor = neighbor,
                                          .transfer_id = transfer,
                                          .size = total,
                                          .started_ms = now_ms};
    }
    memcpy(rx->arena + index * rx->mtu + offset, data + XLINK_SEGMENT_HEADER,
           chunk);
    slot->offset = (uint16_t)(offset + chunk);
    if (end) {
        xlink_status_t status = deliver(rx, index, receive, context);
        /* The final record has been copied even when local admission waits.
         * Reporting BUSY here would make a synchronous peer send it twice. */
        return status == XLINK_BUSY ? XLINK_OK : status;
    }
    return XLINK_OK;
}

xlink_status_t xlink_record_input(xlink_reassembly_t* rx, uint32_t now_ms,
                                  uint32_t neighbor, const uint8_t* record,
                                  size_t size, xlink_link_receive_fn receive,
                                  void* context) {
    return xlink_segment_input(rx, now_ms, neighbor, neighbor, record, size,
                               false, receive, context);
}
