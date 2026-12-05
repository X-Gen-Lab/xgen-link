/**
 * \file            leaf.c
 * \brief           Publish a sample only after bilateral binding isolation
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "leaf.h"

bool robot_leaf_bind(robot_leaf_t* leaf, const xlink_transport_barrier_t* proof,
                     uint64_t now_us) {
    leaf->admitted =
        xlink_transport_barrier_ready(proof, now_us, ROBOT_LEAF_RESIDENCE_US);
    return leaf->admitted;
}

xlink_status_t
robot_leaf_publish(robot_leaf_t* leaf,
                   const uint8_t payload[XLINK_COMPACT_PAYLOAD_SIZE]) {
    if (!leaf->admitted) {
        return XLINK_DENIED;
    }
    const xlink_can_compact_message_t sample = {
        .source_generation = leaf->port->source_generation,
        .target_generation = leaf->port->target_generation,
        .sequence = leaf->sequence,
        .data = payload,
        .size = XLINK_COMPACT_PAYLOAD_SIZE,
    };
    xlink_status_t result =
        xlink_transport_compact_publish(leaf->port, &sample);
    if (result == XLINK_OK) {
        ++leaf->sequence;
    }
    return result;
}
