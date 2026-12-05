/**
 * \file            publisher.h
 * \brief           One-frame COPY port for a fixed telemetry publisher
 * \author          X-Gen Lab
 */
#ifndef XLINK_BINDINGS_CAN_PUBLISHER_H
#define XLINK_BINDINGS_CAN_PUBLISHER_H

#include <xlink/base/requirements.h>
#include <xlink/bindings/can/frame.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Offer exactly one frame. OK confirms the driver's copy. All calls,
 * including BUSY and other errors, end the driver's access before return.
 * A BUSY driver consumed no bytes. An asynchronous driver must copy into its
 * own storage before acknowledging this port.
 */
typedef xlink_status_t (*xlink_transport_copy_frame_fn)(
    void* context, const xlink_transport_frame_t* frame);

/** \brief Product's fixed, trusted single-hop publisher for velocity-i16-v1.
 * Install only after checking unique bus key, authorized publisher, endpoints,
 * schema and both generations. One serialized owner gates the producer rate,
 * stops entry and drains any driver queue before reusing the mapping.
 * This port supports an untimed best-effort SAMPLE over Classic CAN.
 */
typedef struct {
    uint32_t can_id;
    uint64_t source_generation;
    uint64_t target_generation;
    uint8_t requirements;
    xlink_transport_copy_frame_fn copy;
    void* context;
} xlink_transport_compact_publisher_t;

/** \brief Borrowed payload for one untimed Compact SAMPLE. Size counts bytes
 * and must equal the fixed velocity schema width. The endpoint generations
 * identify the publisher's proven static mapping.
 */
typedef struct {
    uint64_t source_generation;
    uint64_t target_generation;
    uint32_t sequence;
    const uint8_t* data;
    uint16_t size;
} xlink_can_compact_message_t;

/** \brief Encode and offer one complete Compact frame. Generations, SAMPLE
 * shape and fixed trust requirements are checked on each call. The producer
 * owns sequence allocation and can retry on BUSY with the original sample.
 * No queue, timer or receive state is allocated. A successful handoff allows
 * immediate input reuse and does not assert physical completion.
 */
xlink_status_t
xlink_transport_compact_publish(const xlink_transport_compact_publisher_t* port,
                                const xlink_can_compact_message_t* sample);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_BINDINGS_CAN_PUBLISHER_H */
