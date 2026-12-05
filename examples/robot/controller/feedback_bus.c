/**
 * \file            feedback_bus.c
 * \brief           Reserve one Classic CAN transmit context for controller
 * feedback
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "feedback_bus.h"
#include <string.h>
#include <xlink/bindings/can/tx.h>
#include <xlink/codec/compact.h>

#define DIAGNOSTIC_ID UINT32_C(0x18000201)
#define FEEDBACK_ID   UINT32_C(0x04000124)

enum { DIAGNOSTIC, FEEDBACK, LANES, GENERATION = 1 };

typedef struct {
    uint64_t now_us;
    uint8_t feedback[XLINK_COMPACT_RECORD_SIZE];
    unsigned frames;
} mailbox_t;

static uint64_t now(void* context) {
    return ((const mailbox_t*)context)->now_us;
}

static xlink_transport_offer_t copy_frame(void* context,
                                          const xlink_transport_frame_t* frame,
                                          xlink_transport_ticket_t ticket) {
    mailbox_t* bus = context;
    (void)ticket;
    if (!xlink_transport_frame_valid(frame, XLINK_TRANSPORT_CLASSIC_MTU)) {
        return XLINK_TRANSPORT_FAILED;
    }
    if (frame->can_id == FEEDBACK_ID && bus->frames == 1 &&
        frame->size == sizeof(bus->feedback)) {
        memcpy(bus->feedback, frame->data, sizeof(bus->feedback));
    } else {
        xlink_transport_segment_t part;
        if (frame->can_id != DIAGNOSTIC_ID ||
            (bus->frames != 0 && bus->frames != 2) ||
            xlink_transport_segment_decode(XLINK_TRANSPORT_CLASSIC_MTU,
                                           frame->data, frame->size, 8,
                                           &part) != XLINK_OK ||
            part.total != 8 || part.first != (bus->frames == 0) ||
            part.last != (bus->frames == 2)) {
            return XLINK_TRANSPORT_FAILED;
        }
    }
    ++bus->frames;
    return XLINK_TRANSPORT_COPIED;
}

bool robot_feedback_cycle(uint32_t sequence, const uint8_t* payload) {
    static const uint8_t diagnostic[8] = {1};
    static const xlink_transport_tx_lane_t lanes[LANES] = {
        {.can_id = DIAGNOSTIC_ID,
         .generation = GENERATION,
         .max_record = sizeof(diagnostic),
         .max_lifetime_us = 5000,
         .residence_us = 200000,
         .period_us = 20000,
         .burst = 1,
         .mode = XLINK_TRANSPORT_SEGMENT_CLASSIC},
        {.can_id = FEEDBACK_ID,
         .generation = GENERATION,
         .max_record = XLINK_COMPACT_RECORD_SIZE,
         .max_lifetime_us = 5000,
         .residence_us = 200000,
         .period_us = ROBOT_FEEDBACK_PERIOD_US,
         .burst = 1,
         .mode = XLINK_TRANSPORT_COMPACT},
    };
    uint8_t low_copy[sizeof(diagnostic)], high_copy[XLINK_COMPACT_RECORD_SIZE];
    uint8_t frame[XLINK_TRANSPORT_CLASSIC_MTU],
        compact[XLINK_COMPACT_RECORD_SIZE];
    xlink_transport_tx_slot_t slots[LANES] = {
        {.copy_data = low_copy, .copy_capacity = sizeof(low_copy)},
        {.copy_data = high_copy, .copy_capacity = sizeof(high_copy)},
    };
    mailbox_t bus = {0};
    const xlink_transport_tx_config_t config = {
        .lanes = lanes,
        .slots = slots,
        .count = LANES,
        .max_active = LANES,
        .frame_data = frame,
        .frame_capacity = sizeof(frame),
        .offer = copy_frame,
        .driver_context = &bus,
        .now = now,
        .clock_context = &bus,
    };
    xlink_transport_tx_t tx = {0};
    const xlink_transport_tx_record_t low = {.data = diagnostic,
                                             .size = sizeof(diagnostic),
                                             .deadline_us = 5000,
                                             .ownership = XLINK_TRANSPORT_COPY};
    const xlink_transport_tx_record_t high = {.data = compact,
                                              .size = sizeof(compact),
                                              .deadline_us = 5000,
                                              .ownership =
                                                  XLINK_TRANSPORT_COPY};
    size_t work;
    if (xlink_compact_encode(sequence, payload, XLINK_COMPACT_PAYLOAD_SIZE,
                             compact, sizeof(compact)) != XLINK_OK ||
        xlink_transport_tx_init(&tx, &config) != XLINK_OK ||
        xlink_transport_tx_submit(&tx, DIAGNOSTIC, GENERATION, &low) !=
            XLINK_OK ||
        xlink_transport_tx_step(&tx, 1, &work) != XLINK_OK || work != 1) {
        return false;
    }
    /* Each step offers just one frame to the synchronous mailbox. Once the
     * first diagnostic frame finishes, feedback can arbitrate independently. */
    bus.now_us += ROBOT_FRAME_US;
    if (xlink_transport_tx_submit(&tx, DIAGNOSTIC, GENERATION, &low) !=
            XLINK_BUSY ||
        xlink_transport_tx_submit(&tx, FEEDBACK, GENERATION, &high) !=
            XLINK_OK ||
        xlink_transport_tx_step(&tx, 1, &work) != XLINK_OK || work != 1) {
        return false;
    }
    bus.now_us += ROBOT_FRAME_US;
    return xlink_transport_tx_step(&tx, 1, &work) == XLINK_OK && work == 1 &&
           bus.frames == 3 && !memcmp(bus.feedback, compact, sizeof(compact)) &&
           xlink_transport_tx_stop(&tx, DIAGNOSTIC, GENERATION) == XLINK_OK &&
           xlink_transport_tx_stop(&tx, FEEDBACK, GENERATION) == XLINK_OK &&
           xlink_transport_tx_deinit(&tx) == XLINK_OK;
}
