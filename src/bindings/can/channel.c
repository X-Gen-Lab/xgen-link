/**
 * \file            channel.c
 * \brief           COPY admission shared by CAN adapters
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "channel_internal.h"

xlink_status_t xlink_can_submit_copy(xlink_transport_tx_t* tx, uint8_t lane,
                                     uint64_t generation, const uint8_t* data,
                                     uint16_t size, uint64_t deadline_us) {
    const xlink_transport_tx_record_t record = {.data = data,
                                                .size = size,
                                                .deadline_us = deadline_us,
                                                .ownership =
                                                    XLINK_TRANSPORT_COPY};
    return xlink_transport_tx_submit(tx, lane, generation, &record);
}
