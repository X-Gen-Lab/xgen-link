/**
 * \file            can.c
 * \brief           Bridge Canonical records to trusted static CAN lanes
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/messaging/can.h>

static xlink_status_t trust(uint8_t requirements) {
    if (!(requirements & XLINK_TRANSPORT_TRUSTED_LINK)) {
        return XLINK_DENIED;
    }
    return requirements == XLINK_TRANSPORT_TRUSTED_LINK ? XLINK_OK
                                                        : XLINK_UNSUPPORTED;
}

xlink_status_t xlink_messaging_can_send(void* context,
                                        const xlink_canonical_record_t* record,
                                        uint64_t deadline_us) {
    const xlink_messaging_can_tx_t* port = context;
    if (!port || !record || !port->tx || !port->now || !port->scratch ||
        !port->generation || !port->max_residence_us) {
        return XLINK_INVALID;
    }
    xlink_status_t status = trust(port->requirements);
    if (status != XLINK_OK) {
        return status;
    }
    uint64_t now = port->now(port->clock_context);
    if (now >= deadline_us) {
        return XLINK_TIMEOUT;
    }
    if (deadline_us - now > port->max_residence_us) {
        deadline_us = now + port->max_residence_us;
    }
    size_t size;
    status =
        xlink_canonical_encode(record, port->scratch, port->capacity, &size);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_transport_tx_record_t queued = {.data = port->scratch,
                                                .size = (uint16_t)size,
                                                .deadline_us = deadline_us,
                                                .ownership =
                                                    XLINK_TRANSPORT_COPY};
    return xlink_transport_tx_submit(port->tx, port->lane, port->generation,
                                     &queued);
}

xlink_status_t
xlink_messaging_can_accept(void* context,
                           const xlink_transport_rx_record_t* record) {
    const xlink_messaging_can_rx_t* port = context;
    if (!port || !record || !port->accept || !port->now || !port->lane) {
        return XLINK_INVALID;
    }
    xlink_status_t status = trust(port->requirements);
    if (status != XLINK_OK) {
        return status;
    }
    if (record->lane != port->lane ||
        record->interface_id != port->interface_id ||
        record->generation != port->generation || !port->generation ||
        record->size > port->lane->max_record) {
        return XLINK_DENIED;
    }
    if (port->lane->mode != XLINK_TRANSPORT_SEGMENT_CLASSIC &&
        port->lane->mode != XLINK_TRANSPORT_SEGMENT_FD) {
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
