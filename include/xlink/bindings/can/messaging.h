/**
 * \file            messaging.h
 * \brief           Trusted Canonical record ingress and COPY output over CAN
 * \author          X-Gen Lab
 */
#ifndef XLINK_BINDINGS_CAN_MESSAGING_H
#define XLINK_BINDINGS_CAN_MESSAGING_H

#include <xlink/base/requirements.h>
#include <xlink/bindings/can/rx.h>
#include <xlink/bindings/can/tx.h>
#include <xlink/messaging/port.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief One established segmented CAN output. Provide an encoding scratch
 * area disjoint from the source record and all TX records. max_residence_us
 * bounds a single queued attempt and must fit the lane's admitted limit.
 * All ports use the same monotonic clock as the corresponding transport.
 */
typedef struct {
    xlink_transport_tx_t* tx;
    uint8_t* scratch;
    uint64_t (*now)(void* context);
    void* clock_context;
    uint64_t generation;
    uint32_t max_residence_us;
    uint16_t capacity;
    uint8_t lane;
    uint8_t requirements;
} xlink_messaging_can_tx_t;

/** \brief One established segmented CAN input. Bind it to the exact manifest
 * lane, interface and transport generation. The owner provides trusted
 * activation, a nondecreasing clock and the endpoint's static identity checks.
 */
typedef struct {
    const xlink_transport_rx_lane_t* lane;
    xlink_messaging_accept_fn accept;
    void* context;
    uint64_t (*now)(void* context);
    void* clock_context;
    uint64_t generation;
    uint16_t interface_id;
    uint8_t requirements;
} xlink_messaging_can_rx_t;

/** \brief Encode a complete Canonical record, then submit it as COPY. Queue
 * admission is local. The driver and end-to-end state machines report their
 * own later milestones.
 */
xlink_status_t xlink_messaging_can_send(void* context,
                                        const xlink_canonical_record_t* record,
                                        uint64_t deadline_us);

/** \brief M3 RX callback for a trusted Canonical lane. Enforce the original
 * queue deadline using current time, then decode and invoke the bounded
 * receiver. BUSY retains the original transport record.
 */
xlink_status_t
xlink_messaging_can_accept(void* context,
                           const xlink_transport_rx_record_t* record);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_BINDINGS_CAN_MESSAGING_H */
