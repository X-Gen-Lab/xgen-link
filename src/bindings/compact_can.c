/**
 * \file            compact_can.c
 * \brief           Classic CAN static channels carrying the original packet CRC
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/compact_can.h>

#include <string.h>

#include "../codec/wire_internal.h"

#define COMPACT_HOPS 1U
#define FRAME_PREFIX 4U

static bool valid_station(uint16_t station) {
    return station != 0U && station < XLINK_CAN_BROADCAST;
}

static bool compact_kind(uint8_t type) {
    return type == XLINK_DATA || type == XLINK_EVENT;
}

xlink_status_t
xlink_compact_can_describe(const xlink_compact_can_flow_t* f,
                           uint8_t output[XLINK_COMPACT_CAN_DESCRIPTOR_SIZE]) {
    if (f == NULL || output == NULL || f->source == 0U ||
        f->source > XLINK_UNICAST_MAX || f->destination == 0U ||
        f->destination > XLINK_UNICAST_MAX || f->source == f->destination ||
        !valid_station(f->source_station) ||
        !valid_station(f->destination_station) ||
        f->source_station == f->destination_station || f->priority > 7U ||
        !compact_kind(f->type) || f->session == 0U) {
        return XLINK_INVALID;
    }
    output[0] = XLINK_WIRE_VERSION;
    output[1] = f->priority;
    output[2] = f->type;
    output[3] = COMPACT_HOPS;
    xlink_put16(output + 4U, f->source);
    xlink_put16(output + 6U, f->destination);
    xlink_put16(output + 8U, f->port);
    xlink_put32(output + 10U, f->session);
    xlink_put16(output + 14U, f->source_station);
    xlink_put16(output + 16U, f->destination_station);
    return XLINK_OK;
}

xlink_status_t
xlink_compact_can_init(xlink_compact_can_t* binding, uint16_t local_station,
                       const xlink_compact_can_flow_t* flows, size_t count,
                       const uint8_t* peer_descriptors, size_t descriptors_size,
                       xlink_can_write_fn write, void* context) {
    if (binding == NULL || flows == NULL || peer_descriptors == NULL ||
        !valid_station(local_station) || count == 0U || count > 8U ||
        descriptors_size != count * XLINK_COMPACT_CAN_DESCRIPTOR_SIZE) {
        return XLINK_INVALID;
    }
    uint8_t used = 0U;
    for (size_t i = 0; i < count; ++i) {
        const xlink_compact_can_flow_t* flow = &flows[i];
        uint8_t descriptor[XLINK_COMPACT_CAN_DESCRIPTOR_SIZE];
        if (xlink_compact_can_describe(flow, descriptor) != XLINK_OK ||
            (flow->source_station != local_station &&
             flow->destination_station != local_station)) {
            return XLINK_INVALID;
        }
        const uint8_t mask = (uint8_t)(1U << flow->priority);
        if ((used & mask) != 0U) {
            return XLINK_INVALID;
        }
        used |= mask;
        if (memcmp(descriptor, peer_descriptors + i * sizeof(descriptor),
                   sizeof(descriptor)) != 0) {
            return XLINK_DENIED;
        }
    }
    *binding = (xlink_compact_can_t){.flows = flows,
                                     .count = count,
                                     .local_station = local_station,
                                     .write = write,
                                     .context = context};
    return XLINK_OK;
}

bool xlink_compact_can_identifier(uint32_t identifier) {
    /* Bits 25..16 hold a nonzero destination on the segmented binding. */
    return (identifier & UINT32_C(0xe3ff0000)) == 0U;
}

static const xlink_compact_can_flow_t*
find_flow(const xlink_compact_can_t* binding, uint8_t priority) {
    for (size_t i = 0; i < binding->count; ++i) {
        if (binding->flows[i].priority == priority) {
            return &binding->flows[i];
        }
    }
    return NULL;
}

xlink_status_t xlink_compact_can_send(void* adapter, uint32_t next_hop,
                                      const uint8_t* packet, size_t size,
                                      uint8_t priority) {
    const xlink_compact_can_t* binding = adapter;
    if (binding == NULL || packet == NULL || priority > 7U || next_hop == 0U ||
        next_hop >= XLINK_CAN_BROADCAST) {
        return XLINK_INVALID;
    }
    xlink_msg_t message;
    xlink_status_t status = xlink_wire_decode(packet, size, &message);
    if (status != XLINK_OK) {
        return status;
    }
    if (message.priority != priority) {
        return XLINK_INVALID;
    }
    if (!compact_kind(message.type) || message.flags != 0U ||
        message.extensions_len != 0U || message.hops != COMPACT_HOPS ||
        message.destination > XLINK_UNICAST_MAX || binding->write == NULL) {
        return XLINK_UNSUPPORTED;
    }
    const xlink_compact_can_flow_t* flow = find_flow(binding, priority);
    if (flow == NULL || flow->source_station != binding->local_station ||
        next_hop != flow->destination_station || message.type != flow->type ||
        message.source != flow->source ||
        message.destination != flow->destination ||
        message.port != flow->port || message.session != flow->session) {
        return XLINK_NOT_FOUND;
    }
    if (message.payload_len > XLINK_COMPACT_CAN_MAX_PAYLOAD) {
        return XLINK_NO_SPACE;
    }
    const uint8_t* crc = packet + size - XLINK_WIRE_CRC_SIZE;
    xlink_can_frame_t frame = {
        .identifier = ((uint32_t)priority << 26U) | xlink_get16(crc),
        .size = (uint8_t)(FRAME_PREFIX + message.payload_len),
        .fd = false};
    xlink_put16(frame.data, message.sequence);
    memcpy(frame.data + 2U, crc + 2U, 2U);
    memcpy(frame.data + FRAME_PREFIX, message.payload, message.payload_len);
    return binding->write(binding->context, &frame);
}

xlink_status_t xlink_compact_can_input(const xlink_compact_can_t* binding,
                                       const xlink_can_frame_t* frame,
                                       xlink_link_receive_fn receive,
                                       void* context) {
    if (binding == NULL || frame == NULL || receive == NULL) {
        return XLINK_INVALID;
    }
    if (!xlink_compact_can_identifier(frame->identifier)) {
        return XLINK_NOT_FOUND;
    }
    if (frame->fd || frame->size < FRAME_PREFIX || frame->size > 8U) {
        return XLINK_CORRUPT;
    }
    const uint8_t priority = (uint8_t)(frame->identifier >> 26U);
    const xlink_compact_can_flow_t* flow = find_flow(binding, priority);
    if (flow == NULL || flow->destination_station != binding->local_station) {
        return XLINK_NOT_FOUND;
    }
    uint8_t packet[XLINK_WIRE_HEADER_SIZE + XLINK_COMPACT_CAN_MAX_PAYLOAD +
                   XLINK_WIRE_CRC_SIZE];
    xlink_msg_t message = {
        .type = flow->type,
        .source = flow->source,
        .destination = flow->destination,
        .port = flow->port,
        .session = flow->session,
        .priority = priority,
        .sequence = xlink_get16(frame->data),
        .payload_len = (uint16_t)(frame->size - FRAME_PREFIX),
    };
    xlink_wire_header(&message, COMPACT_HOPS, packet);
    memcpy(packet + XLINK_WIRE_HEADER_SIZE, frame->data + FRAME_PREFIX,
           message.payload_len);
    uint8_t* crc = packet + XLINK_WIRE_HEADER_SIZE + message.payload_len;
    /* Restore both sender-provided halves before asking the normal decoder to
     * validate end-to-end integrity of the expanded fields and bytes. */
    xlink_put16(crc, (uint16_t)frame->identifier);
    memcpy(crc + 2U, frame->data + 2U, 2U);
    size_t size =
        XLINK_WIRE_HEADER_SIZE + message.payload_len + XLINK_WIRE_CRC_SIZE;
    xlink_status_t status = xlink_wire_decode(packet, size, &message);
    if (status != XLINK_OK) {
        return status;
    }
    return receive(context, flow->source_station, packet, size);
}
