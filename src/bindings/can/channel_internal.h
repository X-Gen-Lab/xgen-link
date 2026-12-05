/**
 * \file            channel_internal.h
 * \brief           Common static CAN channel admission
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_BINDINGS_CAN_CHANNEL_INTERNAL_H
#define XLINK_BINDINGS_CAN_CHANNEL_INTERNAL_H

#include <xlink/base/requirements.h>
#include <xlink/bindings/can/rx.h>
#include <xlink/bindings/can/tx.h>

static inline xlink_status_t xlink_can_trusted_only(uint8_t requirements) {
    if (!(requirements & XLINK_TRANSPORT_TRUSTED_LINK)) {
        return XLINK_DENIED;
    }
    return requirements == XLINK_TRANSPORT_TRUSTED_LINK ? XLINK_OK
                                                        : XLINK_UNSUPPORTED;
}

static inline bool xlink_can_segmented(uint8_t mode) {
    return mode == XLINK_TRANSPORT_SEGMENT_CLASSIC ||
           mode == XLINK_TRANSPORT_SEGMENT_FD;
}

static inline bool
xlink_can_rx_on_lane(const xlink_transport_rx_record_t* record,
                     const xlink_transport_rx_lane_t* lane, uint16_t id) {
    return record->lane == lane && record->interface_id == id;
}

/* The exclusive deadline can only shorten. Comparing by subtraction keeps
 * the clipped value representable even near the top of the clock domain. */
static inline xlink_status_t xlink_can_clip_deadline(uint64_t now_us,
                                                     uint32_t residence_us,
                                                     uint64_t* deadline_us) {
    if (now_us >= *deadline_us) {
        return XLINK_TIMEOUT;
    }
    if (*deadline_us - now_us > residence_us) {
        *deadline_us = now_us + residence_us;
    }
    return XLINK_OK;
}

xlink_status_t xlink_can_submit_copy(xlink_transport_tx_t* tx, uint8_t lane,
                                     uint64_t generation, const uint8_t* data,
                                     uint16_t size, uint64_t deadline_us);

#endif /* XLINK_BINDINGS_CAN_CHANNEL_INTERNAL_H */
