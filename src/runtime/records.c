/**
 * \file            records.c
 * \brief           Bridge an authorized Canonical path to bounded record COPY
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/runtime/records.h>

xlink_status_t xlink_runtime_record_send(void* context,
                                         const xlink_canonical_record_t* record,
                                         uint64_t deadline_us) {
    xlink_runtime_record_tx_t* tx = context;
    if (!tx || !tx->now || !tx->submit || !tx->scratch || !tx->capacity ||
        !tx->residence_us || !record) {
        return XLINK_INVALID;
    }
    if (tx->calling) {
        return XLINK_BUSY;
    }
    tx->calling = true;
    const uint64_t now = tx->now(tx->clock_context);
    xlink_status_t result = XLINK_TIMEOUT;
    if (now < deadline_us) {
        if (deadline_us - now > tx->residence_us) {
            deadline_us = now + tx->residence_us;
        }
        size_t written;
        result =
            xlink_canonical_encode(record, tx->scratch, tx->capacity, &written);
        if (result == XLINK_OK) {
            const uint64_t submit_at = tx->now(tx->clock_context);
            const xlink_record_t out = {tx->scratch, (uint16_t)written, now,
                                        deadline_us};
            if (submit_at < now) {
                result = XLINK_INVALID;
            } else {
                result = submit_at < deadline_us
                             ? tx->submit(tx->context, &out, submit_at)
                             : XLINK_TIMEOUT;
            }
        }
    }
    tx->calling = false;
    return result;
}

static xlink_status_t offer(xlink_runtime_record_rx_t* rx,
                            const xlink_record_t* wire) {
    const uint64_t now = rx->now(rx->clock_context);
    if (wire->first_us > now || wire->deadline_us <= wire->first_us) {
        return XLINK_INVALID;
    }
    if (now >= wire->deadline_us) {
        return XLINK_TIMEOUT;
    }
    xlink_canonical_record_t record;
    xlink_status_t status =
        xlink_canonical_decode(wire->data, wire->size, &record);
    if (status != XLINK_OK) {
        return status;
    }
    uint64_t expires = 0;
    status = rx->authorize(rx->context, &record, wire->first_us, now, &expires);
    if (status != XLINK_OK) {
        return status;
    }
    if (expires && record.kind != XLINK_CANONICAL_SAMPLE) {
        return XLINK_INVALID;
    }
    const uint64_t use_at = rx->now(rx->clock_context);
    if (use_at < now) {
        return XLINK_INVALID;
    }
    if (use_at >= wire->deadline_us || (expires && expires <= use_at)) {
        return XLINK_TIMEOUT;
    }
    if (expires > wire->deadline_us) {
        expires = wire->deadline_us;
    }
    return xlink_ingress(rx->runtime, &record, wire->first_us,
                         expires ? &expires : NULL);
}

xlink_status_t xlink_runtime_record_accept(void* context,
                                           const xlink_record_t* record) {
    xlink_runtime_record_rx_t* rx = context;
    if (!rx || !rx->runtime || !rx->now || !rx->authorize || !record ||
        !record->data || !record->size) {
        return XLINK_INVALID;
    }
    if (rx->calling) {
        return XLINK_BUSY;
    }
    rx->calling = true;
    const xlink_status_t status = offer(rx, record);
    rx->calling = false;
    return status;
}
