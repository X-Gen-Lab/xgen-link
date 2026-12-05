/**
 * \file            contract.c
 * \brief           Verify the leaf's bilateral restart gate and COPY retry
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "../../../../examples/robot/topology.h"
#include "leaf.h"
#include <string.h>

typedef struct {
    uint8_t first[XLINK_COMPACT_RECORD_SIZE];
    unsigned offers;
} trace_t;

static xlink_status_t offer(void* context,
                            const xlink_transport_frame_t* frame) {
    static const uint8_t expected[] = {4, 3, 2, 1, 0x85, 0xff, 0x2d, 0};
    trace_t* trace = context;
    if (frame->can_id != UINT32_C(0x08000123) ||
        frame->flags != XLINK_TRANSPORT_EXTENDED ||
        frame->size != sizeof(expected) ||
        memcmp(frame->data, expected, sizeof(expected)) != 0) {
        return XLINK_CORRUPT;
    }
    ++trace->offers;
    if (trace->offers == 1) {
        /* This observation is outside the driver queue. BUSY admits no frame.
         */
        memcpy(trace->first, frame->data, frame->size);
        return XLINK_BUSY;
    }
    return memcmp(trace->first, frame->data, frame->size) == 0 ? XLINK_OK
                                                               : XLINK_CORRUPT;
}

int main(void) {
    static const uint8_t velocity[] = {0x85, 0xff, 0x2d, 0};
    trace_t trace = {0};
    const xlink_transport_compact_publisher_t port = {
        .can_id = ROBOT_COMPACT_CAN_ID,
        .source_generation = 7,
        .target_generation = 9,
        .requirements = XLINK_TRANSPORT_TRUSTED_LINK,
        .copy = offer,
        .context = &trace,
    };
    robot_leaf_t leaf = {.port = &port, .sequence = UINT32_C(0x01020304)};
    xlink_transport_barrier_t proof = {
        .last_release_us = 20,
        .both_closed = true,
        .mapping_confirmed = true,
    };
    if (robot_leaf_publish(&leaf, velocity) != XLINK_DENIED ||
        robot_leaf_bind(&leaf, &proof, 200020) ||
        robot_leaf_publish(&leaf, velocity) != XLINK_DENIED || trace.offers) {
        return 1;
    }
    proof.queues_drained = true;
    if (robot_leaf_bind(&leaf, &proof, 200019) ||
        !robot_leaf_bind(&leaf, &proof, 200020) ||
        robot_leaf_publish(&leaf, velocity) != XLINK_BUSY ||
        leaf.sequence != UINT32_C(0x01020304) ||
        robot_leaf_publish(&leaf, velocity) != XLINK_OK ||
        leaf.sequence != UINT32_C(0x01020305) || trace.offers != 2) {
        return 2;
    }
    /* A new cut invalidates an already admitted mapping, even long after the
     * holdoff. */
    if (robot_leaf_bind(&leaf, NULL, 900000) ||
        robot_leaf_publish(&leaf, velocity) != XLINK_DENIED ||
        trace.offers != 2) {
        return 3;
    }
    return 0;
}
