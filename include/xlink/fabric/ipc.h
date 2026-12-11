/**
 * \file            ipc.h
 * \brief           Bounded cross-domain record COPY and shared buffer leases
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_FABRIC_IPC_H
#define XLINK_FABRIC_IPC_H

#include <stdbool.h>
#include <stddef.h>
#include <xlink/fabric/identity.h>
#include <xlink/transport/record.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief An acquire/release synchronization provider for coherent state.
 * try_enter performs one bounded attempt, including in a supported ISR
 * context. False acquires nothing. leave never blocks. Both operations
 * provide the platform's memory and cache synchronization for the channel.
 * A device must account for the longest slot copy inside a critical section.
 */
typedef struct {
    bool (*try_enter)(void* context);
    void (*leave)(void* context);
    void* context;
} xlink_fabric_sync_t;

/** \brief Publish every record in order, or replace an unheld latest value. */
typedef enum { XLINK_FABRIC_FIFO, XLINK_FABRIC_LATEST } xlink_fabric_ipc_mode_t;

/** \brief One metadata slot. All fields are private. */
typedef struct {
    uint64_t first_us;
    uint64_t deadline_us;
    uint16_t size;
} xlink_fabric_ipc_slot_t;

/** \brief Notify the receiving owner after publishing, outside the guard.
 * This bounded hint can be coalesced or arrive late. The receiver checks the
 * generation and the queue under synchronization before it dispatches work.
 * A notifier may signal an ISR-safe primitive but must not dispatch the
 * receiving application inline. The deployment fences its lifetime.
 */
typedef void (*xlink_fabric_ipc_notify_fn)(void* context, uint64_t generation);

/** \brief Immutable channel declaration with disjoint caller storage and
 * one clock domain. payload_bytes covers capacity * max_record bytes.
 * Channel generation strictly advances on reactivation and is issued per
 * channel. The deployment provisions both endpoint identities. Latest mode
 * uses one slot and only applies to replaceable records.
 */
typedef struct {
    xlink_fabric_domain_identity_t source;
    xlink_fabric_domain_identity_t target;
    xlink_fabric_sync_t sync;
    xlink_fabric_ipc_slot_t* slots;
    uint8_t* payload;
    size_t payload_bytes;
    uint64_t generation;
    xlink_fabric_ipc_notify_fn notify;
    void* notify_context;
    uint16_t capacity;
    uint16_t max_record;
    xlink_fabric_ipc_mode_t mode;
} xlink_fabric_ipc_config_t;

/** \brief Caller-owned channel. Zero before first use. Fields are private.
 * Preserve the generation watermark across retire and bind. Only the
 * deployment owner initializes, quiesces and retires the channel.
 */
typedef struct {
    const xlink_fabric_ipc_config_t* config;
    xlink_fabric_sync_t sync;
    uint64_t generation;
    uint64_t sent_at;
    uint64_t received_at;
    uint16_t head;
    uint16_t count;
    bool accepting;
    bool claimed;
} xlink_fabric_ipc_t;

/** \brief Immutable generation-bound endpoint, transferable by the product
 * only to the declared source domain. Multiple mediated callers may submit
 * using this handle if each supplies stable disjoint input.
 */
typedef struct {
    xlink_fabric_ipc_t* channel;
    uint64_t generation;
    xlink_fabric_domain_identity_t source;
    xlink_fabric_domain_identity_t target;
} xlink_fabric_ipc_sender_t;

/** \brief One receiver instance owned by the declared target domain.
 * Initialize private fields to zero before first use. Retain the handle
 * while an offer is settling. Its binding fields never change while active.
 */
typedef struct {
    xlink_fabric_ipc_t* channel;
    uint64_t generation;
    xlink_fabric_domain_identity_t source;
    xlink_fabric_domain_identity_t target;
    xlink_status_t outcome;
    bool settling;
    bool calling;
} xlink_fabric_ipc_receiver_t;

/** \brief An owner-side last-access barrier for a channel generation. OK
 * proves both endpoints and any other users, including outstanding callbacks
 * and notifiers, can no longer reach the channel or its backing storage.
 * Other statuses retain ownership.
 */
typedef xlink_status_t (*xlink_fabric_ipc_fence_fn)(void* context,
                                                    uint64_t generation);

/** \brief Set up a channel after the previous generation is retired.
 * Call with both endpoints fenced, before publishing either handle. A
 * refusal changes no channel state. Provision disjoint backing storage
 * valid through retirement.
 */
xlink_status_t xlink_fabric_ipc_init(xlink_fabric_ipc_t* channel,
                                     const xlink_fabric_ipc_config_t* config);

/** \brief Submit one synchronous COPY using an xlink_fabric_ipc_sender_t.
 * Preserves the original time anchor and exclusive expiry. BUSY retains
 * caller ownership and changes no queued record. Input bytes stay disjoint
 * from queue storage. The source samples the channel's monotonic clock in
 * microseconds. A sample taken before a concurrent submission is permitted.
 */
xlink_status_t xlink_fabric_ipc_submit(void* context,
                                       const xlink_record_t* record,
                                       uint64_t now_us);

/** \brief Offer one record from the target owner without holding the guard
 * during the callback. BUSY from the callback retains the record. A completed
 * offer can defer slot settlement until the guard next becomes available.
 * Keep servicing a pending queue after the coalesced wake. Consume a
 * terminal expiry without calling accept. At final use the application
 * checks the original expiry or has a deployment bound covering the
 * remaining work since the last clock sample.
 */
xlink_status_t xlink_fabric_ipc_rx_step(xlink_fabric_ipc_receiver_t* receiver,
                                        uint64_t now_us,
                                        xlink_record_accept_fn accept,
                                        void* context);

/** \brief Read the current generation's pending count, including a claimed
 * head that awaits settlement. Error preserves count. Retry a contended
 * observation or use the receiver's bounded polling deadline.
 */
xlink_status_t xlink_fabric_ipc_pending(xlink_fabric_ipc_t* channel,
                                        uint64_t generation, uint16_t* count);

/** \brief Close entry for the exact generation. Accepted records remain
 * available to the receiver until drain or explicit retirement.
 */
xlink_status_t xlink_fabric_ipc_quiesce(xlink_fabric_ipc_t* channel,
                                        uint64_t generation);

/** \brief Retire an admission-closed channel after a positive provider fence.
 * When discard is false, all accepted records must be settled before the
 * fence starts. With discard true the product cancels queued work after the
 * barrier, including a claim left by a stopped owner. Fence is called
 * outside the guard and may be repeated after contention. Keep storage
 * live until OK. The fence must not reenter retirement. An old generation
 * can never retire a new one.
 */
xlink_status_t xlink_fabric_ipc_retire(xlink_fabric_ipc_t* channel,
                                       uint64_t generation, bool discard,
                                       xlink_fabric_ipc_fence_fn fence,
                                       void* context);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_FABRIC_IPC_H */
