/**
 * \file            port.h
 * \brief           Shared message identity and single-owner delivery ports
 * \author          X-Gen Lab
 */
#ifndef XLINK_MESSAGING_PORT_H
#define XLINK_MESSAGING_PORT_H

#include <stdbool.h>
#include <xlink/codec/canonical.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief One allocator shared by all reliable producers of one local node
 * generation. Zero-initialize once. Retain until that generation is retired.
 * The single owner serializes access. Members belong to the implementation.
 */
typedef struct {
    uint64_t next_message_id;
    uint64_t next_transaction_id;
    bool message_exhausted;
    bool transaction_exhausted;
} xlink_messaging_identity_t;

/** \brief Reserve the next message ID and, optionally, transaction ID.
 * Outputs must be disjoint from one another and the allocator. IDs start at
 * zero and never wrap. Invalid arguments and exhaustion preserve all state.
 */
xlink_status_t xlink_messaging_claim(xlink_messaging_identity_t* identity,
                                     uint64_t* message_id,
                                     uint64_t* transaction_id);

/** \brief Non-reentrant send callback. OK confirms a synchronous copy or
 * independent ownership of every needed byte. BUSY consumes nothing. Other
 * results are terminal. The deadline uses the owner's clock, in microseconds,
 * and is exclusive. The supplied record and payload are borrowed for this call.
 */
typedef xlink_status_t (*xlink_messaging_send_fn)(
    void* context, const xlink_canonical_record_t* record,
    uint64_t deadline_us);

/** \brief Receive a record borrowed until return. BUSY publishes no new work
 * and permits a retry. Other results release the record. The caller provides
 * the current owner time in microseconds.
 */
typedef xlink_status_t (*xlink_messaging_accept_fn)(
    void* context, const xlink_canonical_record_t* record, uint64_t now_us);

/** \brief One unidirectional local mailbox. Initialize the callback, context,
 * payload and capacity. Zero all remaining fields. Storage is exclusive to
 * the mailbox and must remain live while occupied. A zero-capacity mailbox
 * can carry control records with an empty payload.
 */
typedef struct {
    xlink_messaging_accept_fn accept;
    void* context;
    uint8_t* payload;
    uint16_t capacity;
    xlink_canonical_record_t record;
    uint64_t deadline_us;
    bool pending;
    bool dispatching;
} xlink_messaging_local_t;

/** \brief xlink_messaging_send_fn for an in-process mailbox. Copies all bytes
 * on admission and defers receiver execution to xlink_messaging_local_step.
 */
xlink_status_t
xlink_messaging_local_send(void* context,
                           const xlink_canonical_record_t* record,
                           uint64_t deadline_us);

/** \brief Offer one queued record or discard it at its exclusive deadline.
 * BUSY retains the original bytes and deadline. An idle mailbox gives
 * NOT_FOUND. Operations on this mailbox from its own callback return BUSY.
 */
xlink_status_t xlink_messaging_local_step(xlink_messaging_local_t* mailbox,
                                          uint64_t now_us);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_MESSAGING_PORT_H */
