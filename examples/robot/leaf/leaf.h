/**
 * \file            leaf.h
 * \brief           Fixed Compact telemetry mapping owned by one Micro Leaf
 *
 * \author          X-Gen Lab
 */
#ifndef ROBOT_LEAF_H
#define ROBOT_LEAF_H

#include <xlink/bindings/can/publisher.h>
#include <xlink/codec/compact.h>

/** The deployment fences both owners and all retained frames for 200 ms. */
#define ROBOT_LEAF_RESIDENCE_US UINT32_C(200000)

/** Zero admitted at startup. The owner provides the immutable port and the
 * first sequence for this activation. */
typedef struct {
    const xlink_transport_compact_publisher_t* port;
    uint32_t sequence;
    bool admitted;
} robot_leaf_t;

/** Re-evaluate isolation at each binding change. A failed proof closes
 * subsequent publications until the owner supplies a complete proof. */
bool robot_leaf_bind(robot_leaf_t* leaf, const xlink_transport_barrier_t* proof,
                     uint64_t now_us);

/** Offer four pre-encoded velocity bytes to a synchronous COPY mailbox.
 * Only acceptance advances the sequence. Retry BUSY with the same payload. */
xlink_status_t
robot_leaf_publish(robot_leaf_t* leaf,
                   const uint8_t payload[XLINK_COMPACT_PAYLOAD_SIZE]);

#endif /* ROBOT_LEAF_H */
