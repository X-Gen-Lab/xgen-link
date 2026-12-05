/**
 * \file            rx.h
 * \brief           Bounded single-owner CAN record reception
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_BINDINGS_CAN_RX_H
#define XLINK_BINDINGS_CAN_RX_H

#include <xlink/bindings/can/frame.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Trusted ingress mapping for one CAN data identifier. The interface,
 * peer, installed generation and channel identify the sender's transfer
 * space. Durations use microseconds. rate_hz and burst bound starts during
 * silence_us plus old-frame residence_us, within window. Segmented lanes use
 * an 8-bit transfer ID. Compact uses its endpoint's 32-bit SAMPLE window.
 * max_record is the complete hop record in bytes (exactly eight for Compact).
 */
typedef struct {
    uint32_t can_id;
    uint16_t peer;
    uint16_t channel;
    uint16_t max_record;
    uint8_t mode;
    uint32_t lifetime_us;
    uint32_t silence_us;
    uint32_t residence_us;
    uint32_t rate_hz;
    uint32_t burst;
    uint32_t window;
} xlink_transport_rx_lane_t;

/** \brief Dedicated storage for the corresponding lane. Initialize data and
 * capacity; the remaining fields belong to the receiver. All buffers, slot
 * and manifest arrays remain disjoint and live through deinit.
 */
typedef struct {
    uint8_t* data;
    uint16_t capacity;
    uint16_t total;
    uint16_t next;
    uint64_t generation;
    uint64_t reference_us;
    uint64_t observed_us;
    uint64_t deadline_us;
    uint8_t transfer_id;
    uint8_t flags;
} xlink_transport_rx_slot_t;

/** \brief A structurally complete record borrowed until accept returns.
 * started_us is the original first frame's local admission time; deadline_us
 * is exclusive and remains fixed across upper backpressure.
 */
typedef struct {
    const xlink_transport_rx_lane_t* lane;
    uint16_t interface_id;
    uint64_t generation;
    uint64_t started_us;
    uint64_t deadline_us;
    const uint8_t* data;
    uint16_t size;
} xlink_transport_rx_record_t;

/** \brief Validate record integrity, authorization and any application deadline
 * before publishing. OK confirms adoption; BUSY publishes nothing and retains
 * the original RX copy. All other results reject and release the copy.
 * The single owner must not reenter a mutating RX operation from this callback.
 */
typedef xlink_status_t (*xlink_transport_rx_accept_fn)(
    void* context, const xlink_transport_rx_record_t* record);

/** \brief Immutable one-interface configuration. Each of lane_count slots has
 * its own maximum-sized buffer. max_active bounds simultaneous reservations
 * across all lanes; use lane_count to guarantee each lane its dedicated quota.
 */
typedef struct {
    const xlink_transport_rx_lane_t* lanes;
    xlink_transport_rx_slot_t* slots;
    xlink_transport_rx_accept_fn accept;
    void* context;
    uint16_t interface_id;
    uint8_t lane_count;
    uint8_t max_active;
} xlink_transport_rx_config_t;

/** \brief Caller-owned, zero-initialized RX. Members are private. All calls are
 * serialized. Timestamps in this interface's clock domain are nondecreasing.
 */
typedef struct {
    const xlink_transport_rx_config_t* config;
    uint8_t active;
    bool delivering;
} xlink_transport_rx_t;

/** \brief Validate every static mapping and reservation before publishing RX.
 * Every lane starts closed. Data buffers, tables and contexts outlive RX.
 */
xlink_status_t
xlink_transport_rx_init(xlink_transport_rx_t* rx,
                        const xlink_transport_rx_config_t* config);

/** \brief Release the owner after every lane is closed and every callback
 * returned. */
xlink_status_t xlink_transport_rx_deinit(xlink_transport_rx_t* rx);

/** \brief Activate an isolated mapping with a strictly increasing nonzero
 * generation. The product guarantees uniqueness across runtime restarts. All
 * drivers and old queues must have crossed the supplied last-release barrier.
 * An observed frame beyond its proved residence contradicts that evidence.
 */
xlink_status_t xlink_transport_rx_bind(xlink_transport_rx_t* rx,
                                       uint32_t can_id, uint64_t generation,
                                       const xlink_transport_barrier_t* proof,
                                       uint64_t now_us);

/** \brief Stop admission and discard that generation's local assembly.
 * Repeated close is safe. Physical shutdown and drain belong to the product.
 */
xlink_status_t xlink_transport_rx_close(xlink_transport_rx_t* rx,
                                        uint32_t can_id, uint64_t generation);

/** \brief Offer one physical frame. consumed is true after copying or
 * definitively discarding a frame belonging to this interface, including a
 * duplicate or a final frame held for upper BUSY. BUSY without consumption
 * leaves the original frame with the caller. An unknown CAN ID is unconsumed.
 */
xlink_status_t xlink_transport_rx_feed(xlink_transport_rx_t* rx,
                                       const xlink_transport_frame_t* frame,
                                       uint64_t now_us, bool* consumed);

/** \brief Retry one complete record or release it at its original deadline.
 * A partial record gives BUSY, an open idle lane NOT_FOUND, a closed lane
 * DENIED.
 */
xlink_status_t xlink_transport_rx_service(xlink_transport_rx_t* rx,
                                          uint32_t can_id, uint64_t now_us);

/** \brief Query the earliest original deadline of any held record. Report
 * now_us when due, with manifest order breaking equal deadlines. No pending
 * timer leaves both outputs intact and returns false. Upper credit is a
 * separate wake source for retrying a complete record before its deadline.
 */
bool xlink_transport_rx_next(const xlink_transport_rx_t* rx, uint64_t now_us,
                             uint32_t* can_id, uint64_t* wake_us);

#ifdef __cplusplus
}
#endif

#endif /* XLINK_BINDINGS_CAN_RX_H */
