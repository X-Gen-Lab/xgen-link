/**
 * \file            can.c
 * \brief           Ordered CAN/CAN FD segmentation and bounded reassembly
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings.h>
#include <xlink/config.h>

#include <string.h>

#include "segments_internal.h"

static bool can_port_valid(uint16_t local, uint8_t channel,
                           uint8_t frame_size) {
    return local > 0U && local < XLINK_CAN_BROADCAST && channel <= 63U &&
           (frame_size == 8U || frame_size == 64U);
}

static uint16_t can_source(uint32_t id) {
    return (uint16_t)((id >> 6U) & 1023U);
}

xlink_status_t xlink_can_tx_init(xlink_can_tx_t* tx, uint16_t local,
                                 uint8_t channel, uint8_t frame_size,
                                 uint8_t* storage, size_t capacity,
                                 xlink_can_write_fn write, void* context) {
    if (tx == NULL || !can_port_valid(local, channel, frame_size) ||
        storage == NULL || capacity == 0U || write == NULL) {
        return XLINK_INVALID;
    }
    *tx = (xlink_can_tx_t){.local = local,
                           .channel = channel,
                           .frame_size = frame_size,
                           .storage = storage,
                           .capacity = capacity,
                           .write = write,
                           .context = context};
    return XLINK_OK;
}

xlink_status_t xlink_can_send(void* adapter, uint32_t next_hop,
                              const uint8_t* packet, size_t size,
                              uint8_t priority) {
    xlink_can_tx_t* tx = adapter;
    if (tx == NULL || packet == NULL || size == 0U || priority > 7U ||
        next_hop == 0U || next_hop > XLINK_CAN_BROADCAST) {
        return XLINK_INVALID;
    }
    if (size > tx->capacity || size > UINT16_MAX) {
        return XLINK_NO_SPACE;
    }
#if !XLINK_HAS_FRAGMENTATION
    if (size > (size_t)tx->frame_size - XLINK_SEGMENT_HEADER) {
        return XLINK_UNSUPPORTED;
    }
#endif
    if (tx->size != 0U) {
        return XLINK_BUSY;
    }
    memcpy(tx->storage, packet, size);
    tx->size = (uint16_t)size;
    tx->offset = 0U;
    tx->destination = (uint16_t)next_hop;
    tx->priority = priority;
    tx->transfer_id = (uint8_t)((tx->transfer_id + 1U) & XLINK_TRANSFER_MASK);
    return XLINK_OK;
}

xlink_status_t xlink_can_flush(xlink_can_tx_t* tx, size_t budget) {
    if (tx == NULL) {
        return XLINK_INVALID;
    }
    while (tx->size != 0U && budget > 0U) {
        xlink_can_frame_t frame = {
            .identifier = ((uint32_t)tx->priority << 26U) |
                          ((uint32_t)tx->destination << 16U) |
                          ((uint32_t)tx->local << 6U) | tx->channel,
            .fd = tx->frame_size == 64U};
        size_t useful =
            xlink_segment_write(frame.data, tx->frame_size, tx->transfer_id,
                                tx->storage, tx->size, tx->offset);
        frame.size = (uint8_t)xlink_segment_dlc_size(useful);
        xlink_status_t status = tx->write(tx->context, &frame);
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

xlink_status_t xlink_can_rx_init(xlink_can_rx_t* rx, uint16_t local,
                                 uint8_t channel, uint8_t frame_size,
                                 uint16_t mtu, xlink_reassembly_slot_t* slots,
                                 size_t count, uint8_t* arena,
                                 size_t arena_size, uint32_t timeout_ms) {
    if (rx == NULL || !can_port_valid(local, channel, frame_size)) {
        return XLINK_INVALID;
    }
    xlink_status_t status =
        xlink_reassembly_init(&rx->assembly, frame_size, mtu, slots, count,
                              arena, arena_size, timeout_ms);
    if (status == XLINK_OK) {
        rx->local = local;
        rx->channel = channel;
    }
    return status;
}

xlink_status_t xlink_can_maintain(xlink_can_rx_t* rx, uint32_t now_ms,
                                  xlink_link_receive_fn receive,
                                  void* context) {
    return rx == NULL
               ? XLINK_INVALID
               : xlink_reassembly_poll(&rx->assembly, now_ms, receive, context);
}

xlink_status_t xlink_can_input(xlink_can_rx_t* rx, uint32_t now_ms,
                               const xlink_can_frame_t* frame,
                               xlink_link_receive_fn receive, void* context) {
    if (rx == NULL || frame == NULL || receive == NULL) {
        return XLINK_INVALID;
    }
    uint32_t id = frame->identifier;
    uint32_t destination = (id >> 16U) & 1023U;
    if (id > UINT32_C(0x1fffffff) || can_source(id) == 0U ||
        can_source(id) == XLINK_CAN_BROADCAST ||
        frame->fd != (rx->assembly.frame_mtu == 64U)) {
        return XLINK_CORRUPT;
    }
    if ((id & 63U) != rx->channel ||
        (destination != rx->local && destination != XLINK_CAN_BROADCAST)) {
        return XLINK_NOT_FOUND;
    }
    return xlink_segment_input(&rx->assembly, now_ms, id, can_source(id),
                               frame->data, frame->size, true, receive,
                               context);
}
