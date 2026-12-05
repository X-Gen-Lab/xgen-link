/**
 * \file            messaging.c
 * \brief           Bridge Canonical records to trusted static CAN lanes
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/can/messaging.h>

#include "channel_internal.h"

xlink_status_t xlink_messaging_can_send(void* context,
                                        const xlink_canonical_record_t* record,
                                        uint64_t deadline_us) {
    const xlink_messaging_can_tx_t* port = context;
    if (!port || !record || !port->tx || !port->now || !port->scratch ||
        !port->generation || !port->max_residence_us) {
        return XLINK_INVALID;
    }
    xlink_status_t status = xlink_can_trusted_only(port->requirements);
    if (status != XLINK_OK) {
        return status;
    }
    status = xlink_can_clip_deadline(port->now(port->clock_context),
                                     port->max_residence_us, &deadline_us);
    if (status != XLINK_OK) {
        return status;
    }
    size_t size;
    status =
        xlink_canonical_encode(record, port->scratch, port->capacity, &size);
    if (status != XLINK_OK) {
        return status;
    }
    return xlink_can_submit_copy(port->tx, port->lane, port->generation,
                                 port->scratch, (uint16_t)size, deadline_us);
}

xlink_status_t
xlink_messaging_can_accept(void* context,
                           const xlink_transport_rx_record_t* record) {
    const xlink_messaging_can_rx_t* port = context;
    if (!port || !record || !port->accept || !port->now || !port->lane) {
        return XLINK_INVALID;
    }
    xlink_status_t status = xlink_can_trusted_only(port->requirements);
    if (status != XLINK_OK) {
        return status;
    }
    if (!xlink_can_rx_on_lane(record, port->lane, port->interface_id) ||
        record->generation != port->generation || !port->generation ||
        record->size > port->lane->max_record) {
        return XLINK_DENIED;
    }
    if (!xlink_can_segmented(port->lane->mode)) {
        return XLINK_UNSUPPORTED;
    }
    uint64_t now = port->now(port->clock_context);
    if (now < record->started_us) {
        return XLINK_INVALID;
    }
    if (now >= record->deadline_us) {
        return XLINK_TIMEOUT;
    }
    xlink_canonical_record_t decoded;
    status = xlink_canonical_decode(record->data, record->size, &decoded);
    return status == XLINK_OK ? port->accept(port->context, &decoded, now)
                              : status;
}
