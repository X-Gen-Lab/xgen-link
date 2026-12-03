/**
 * \file            transport_schedule.c
 * \brief           Schedule two channels on one modeled CAN mailbox
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <inttypes.h>
#include <stdio.h>
#include <xlink/transport_budget.h>
#include <xlink/transport_tx.h>

enum { BACKGROUND, CONTROL, CHANNELS, FRAME_US = 160 };

#define CONTROL_ID    UINT32_C(0x08000123)
#define BACKGROUND_ID UINT32_C(0x18000201)

typedef struct {
    uint64_t now;
    unsigned counts[CHANNELS];
    char order[33];
} bus_t;

static uint64_t clock_us(void* context) {
    return ((const bus_t*)context)->now;
}

static xlink_transport_offer_t copy_frame(void* context,
                                          const xlink_transport_frame_t* frame,
                                          xlink_transport_ticket_t ticket) {
    (void)ticket;
    bus_t* bus = context;
    unsigned lane = frame->can_id == CONTROL_ID ? CONTROL : BACKGROUND;
    unsigned i = bus->counts[BACKGROUND] + bus->counts[CONTROL];
    if (i >= sizeof(bus->order) - 1U ||
        !xlink_transport_frame_valid(frame, XLINK_TRANSPORT_CLASSIC_MTU)) {
        return XLINK_TRANSPORT_FAILED;
    }
    bus->order[i] = lane == CONTROL ? 'C' : 'B';
    ++bus->counts[lane];
    return XLINK_TRANSPORT_COPIED;
}

static bool run(uint8_t contexts, unsigned expected_control_us) {
    /* Two opaque single-hop records with the sizes of the M1 sample and reply.
     * One owner step that hands off a frame opens the next modeled boundary. */
    static const uint8_t background[74] = {1}, control[51] = {2};
    static const xlink_transport_tx_lane_t lanes[CHANNELS] = {
        {.can_id = BACKGROUND_ID,
         .generation = 1,
         .max_record = sizeof(background),
         .max_lifetime_us = 10000,
         .residence_us = 12000,
         .period_us = 10000,
         .burst = 1,
         .mode = XLINK_TRANSPORT_SEGMENT_CLASSIC},
        {.can_id = CONTROL_ID,
         .generation = 1,
         .max_record = sizeof(control),
         .max_lifetime_us = 10000,
         .residence_us = 12000,
         .period_us = 10000,
         .burst = 1,
         .mode = XLINK_TRANSPORT_SEGMENT_CLASSIC},
    };
    uint8_t background_copy[sizeof(background)], control_copy[sizeof(control)],
        frame[XLINK_TRANSPORT_CLASSIC_MTU];
    xlink_transport_tx_slot_t slots[CHANNELS] = {
        {.copy_data = background_copy,
         .copy_capacity = sizeof(background_copy)},
        {.copy_data = control_copy, .copy_capacity = sizeof(control_copy)},
    };
    bus_t bus = {0};
    const xlink_transport_tx_config_t config = {
        .lanes = lanes,
        .slots = slots,
        .count = CHANNELS,
        .max_active = contexts,
        .frame_data = frame,
        .frame_capacity = sizeof(frame),
        .now = clock_us,
        .clock_context = &bus,
        .offer = copy_frame,
        .driver_context = &bus,
    };
    xlink_transport_tx_t tx = {0};
    const xlink_transport_tx_record_t low = {.data = background,
                                             .size = sizeof(background),
                                             .deadline_us = 10000,
                                             .ownership = XLINK_TRANSPORT_COPY};
    const xlink_transport_tx_record_t high = {.data = control,
                                              .size = sizeof(control),
                                              .deadline_us = 10000,
                                              .ownership =
                                                  XLINK_TRANSPORT_COPY};
    if (xlink_transport_tx_init(&tx, &config) != XLINK_OK ||
        xlink_transport_tx_submit(&tx, BACKGROUND, 1, &low) != XLINK_OK) {
        return false;
    }
    bool accepted = false;
    uint64_t control_us = 0;
    for (unsigned opportunity = 0; opportunity < 80; ++opportunity) {
        if (!accepted && bus.now >= FRAME_US) {
            xlink_status_t status =
                xlink_transport_tx_submit(&tx, CONTROL, 1, &high);
            if (status != XLINK_OK && status != XLINK_BUSY) {
                return false;
            }
            accepted = status == XLINK_OK;
        }
        unsigned before = bus.counts[BACKGROUND] + bus.counts[CONTROL];
        size_t worked;
        if (xlink_transport_tx_step(&tx, 1, &worked) != XLINK_OK || !worked) {
            break;
        }
        if (before != bus.counts[BACKGROUND] + bus.counts[CONTROL]) {
            bus.now += FRAME_US;
            if (bus.counts[CONTROL] == 13 && !control_us) {
                control_us = bus.now - FRAME_US;
            }
        }
    }
    for (unsigned i = 0; i < CHANNELS; ++i) {
        if (xlink_transport_tx_stop(&tx, (uint8_t)i, 1) != XLINK_OK) {
            return false;
        }
    }
    if (xlink_transport_tx_deinit(&tx) != XLINK_OK ||
        bus.counts[BACKGROUND] != 19 || bus.counts[CONTROL] != 13 ||
        control_us != expected_control_us) {
        return false;
    }
    printf("contexts=%u frames=%s control_latency_us=%" PRIu64 "\n",
           (unsigned)contexts, bus.order, control_us);
    return true;
}

int main(void) {
    if (!run(1, 4960) || !run(2, 2080)) {
        return 1;
    }
    /* A separate one-frame Compact flow has a 5 ms source-to-adoption limit. */
    const xlink_transport_demand_t compact = {.frame_us = 160,
                                              .frame_count = 1,
                                              .period_us = 10000,
                                              .deadline_us = 5000};
    const xlink_transport_bounds_t bounds = {.lower_frame_us = 160,
                                             .committed_frames = 1,
                                             .other_us =
                                                 300 + 200 + 400 + 1000};
    const xlink_transport_interference_t status = {
        .cost_us = 160, .period_us = 20000, .burst = 1};
    xlink_transport_response_t response;
    if (xlink_transport_admit(&compact, &bounds, &status, 1, &response) !=
        XLINK_OK) {
        return 2;
    }
    printf("compact channel_us=%" PRIu32 " adoption_us=%" PRIu32
           " slack_us=%" PRIu32 "\n",
           response.channel_us, response.total_us, response.slack_us);
    return 0;
}
