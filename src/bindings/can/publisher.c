/**
 * \file            publisher.c
 * \brief           Synchronous Compact transmission for a single fixed Flow
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/can/publisher.h>

#include "../../codec/compact/sample_internal.h"
#include "channel_internal.h"

xlink_status_t
xlink_transport_compact_publish(const xlink_transport_compact_publisher_t* port,
                                const xlink_can_compact_message_t* sample) {
    if (!port || !sample || !port->copy ||
        port->can_id > XLINK_CAN_EXTENDED_ID_MAX || !port->source_generation ||
        !port->target_generation || !sample->data ||
        sample->size != XLINK_COMPACT_PAYLOAD_SIZE) {
        return XLINK_INVALID;
    }
    if (port->source_generation != sample->source_generation ||
        port->target_generation != sample->target_generation) {
        return XLINK_DENIED;
    }
    xlink_status_t status = xlink_can_trusted_only(port->requirements);
    if (status != XLINK_OK) {
        return status;
    }
    uint8_t wire[XLINK_COMPACT_RECORD_SIZE];
    xlink_compact_write(wire, sample->sequence, sample->data);
    const xlink_transport_frame_t frame = {
        .can_id = port->can_id,
        .data = wire,
        .size = sizeof(wire),
        .flags = XLINK_TRANSPORT_EXTENDED,
    };
    return port->copy(port->context, &frame);
}
