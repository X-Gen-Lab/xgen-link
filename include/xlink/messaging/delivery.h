/**
 * \file            delivery.h
 * \brief           Static reliable EVENT and request/reply delivery
 * \author          X-Gen Lab
 */
#ifndef XLINK_MESSAGING_DELIVERY_H
#define XLINK_MESSAGING_DELIVERY_H

#include <xlink/messaging/port.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Owner-local operation or history handle. All calls are serialized.
 * The generation fences delayed completions after a local restart. Zero is a
 * valid id. The two handle types are interpreted by their respective APIs. */
typedef struct {
    uint64_t generation;
    uint64_t id;
} xlink_delivery_token_t;

/** \brief Admit one EVENT or RPC to the application. Return OK after accepting
 * responsibility, BUSY for retry without side effects, or a terminal status.
 * The payload expires on return. An RPC accepted with OK is completed later
 * with xlink_delivery_resolve, using the supplied history token. For an
 * EVENT the return value decides DELIVERED. The handler cannot reenter. */
typedef xlink_status_t (*xlink_delivery_receive_fn)(
    void* context, xlink_delivery_token_t token, const uint8_t* payload,
    uint16_t size);

/** \brief One terminal report per locally accepted operation. For status OK,
 * code is the achieved EVENT phase or the RPC's application outcome (zero
 * success). The response span is borrowed through callback return. A timeout
 * or cancellation ends local waiting. The handler cannot reenter. */
typedef void (*xlink_delivery_complete_fn)(void* context,
                                           xlink_delivery_token_t token,
                                           xlink_status_t status, uint8_t code,
                                           const uint8_t* payload,
                                           uint16_t size);

/** \brief Authorized current peer. The product sets an initial nonzero
 * generation. Only the owner may alter it via xlink_delivery_rebind_peer. */
typedef struct {
    uint64_t generation;
    uint16_t node;
} xlink_delivery_peer_t;

/** \brief One authorized directed EVENT or REQUEST binding. The endpoint
 * pair and kind select a single schema. Validate application payload fields
 * in the receiving handler. TX and feedback traffic classes are separately
 * admitted. An incoming binding uses receive, an outgoing one uses complete.
 * The peer index addresses the immutable extent of the peers table. */
typedef struct {
    void* context;
    xlink_delivery_receive_fn receive;
    xlink_delivery_complete_fn complete;
    uint16_t local_endpoint;
    uint16_t peer_endpoint;
    uint16_t max_request;
    uint16_t max_response;
    uint8_t peer;
    uint8_t kind;
    uint8_t traffic_class;
    uint8_t feedback_class;
    uint8_t ack_stage;
    bool incoming;
} xlink_delivery_binding_t;

/** \brief One caller-owned outgoing slot. Supply bytes and capacity. Other
 * fields belong to the engine. The caller may give zero-sized storage. */
typedef struct {
    uint8_t* bytes;
    uint16_t capacity;
    uint16_t size;
    uint64_t message;
    uint64_t transaction;
    uint64_t deadline_us;
    uint64_t due_us;
    uint64_t retry_until_us;
    uint8_t binding;
    uint8_t attempts;
    bool active;
} xlink_delivery_pending_t;

/** \brief One caller-owned receive/history slot. Supply both storage spans
 * and capacities. Other fields belong to the engine. Request bytes are kept
 * for exact duplicate comparison. The recorded outcome is cached for replay. */
typedef struct {
    uint8_t* request;
    uint8_t* response;
    uint16_t request_capacity;
    uint16_t response_capacity;
    uint16_t request_size;
    uint16_t response_size;
    uint64_t message;
    uint64_t transaction;
    uint64_t feedback_id;
    uint64_t retain_until_us;
    uint64_t deliver_due_us;
    uint64_t feedback_due_us;
    uint8_t binding;
    uint8_t phase;
    uint8_t code;
    bool feedback;
    bool feedback_valid;
} xlink_delivery_history_t;

/** \brief Immutable deployment and mutable storage borrowed through close.
 * identity is shared by all messaging operations of this node generation.
 * A nonzero retry_us bounds retry wakeups. retry_span_us is the maximum
 * closed interval from first accepted send to last allowed retry. max_attempts
 * counts copied sends. The client can await a result until its deadline after
 * retry exhaustion. Path admission proves a nonzero residence_us from copy to
 * remote ingress. Both peers must agree on those bounds. A finished entry
 * lives through first ingress plus retry_span_us plus residence_us, and through
 * completion plus result_hold_us, which must cover at least residence_us.
 * Initialize a distinct context per local node. All writable regions are
 * disjoint. send copies before returning OK and owns its queued copy until
 * physical last access. BUSY owns no bytes and can retry. */
typedef struct {
    uint64_t generation;
    xlink_messaging_identity_t* identity;
    xlink_delivery_peer_t* peers;
    const xlink_delivery_binding_t* bindings;
    xlink_delivery_pending_t* pending;
    xlink_delivery_history_t* history;
    xlink_messaging_send_fn send;
    void* send_context;
    uint32_t retry_us;
    uint32_t retry_span_us;
    uint32_t residence_us;
    uint32_t result_hold_us;
    uint16_t domain;
    uint16_t node;
    uint8_t peer_count;
    uint8_t binding_count;
    uint8_t pending_count;
    uint8_t history_count;
    uint8_t max_attempts;
} xlink_delivery_config_t;

/** \brief Caller-owned delivery engine. Zero-initialize. Fields are private. */
typedef struct {
    const xlink_delivery_config_t* config;
    uint64_t now_us;
    uint16_t cursor;
    bool calling;
} xlink_delivery_t;

/** \brief Validate the static admission and publish an empty instance.
 * Failure leaves caller storage unchanged. */
xlink_status_t xlink_delivery_init(xlink_delivery_t* delivery,
                                   const xlink_delivery_config_t* config,
                                   uint64_t now_us);

/** \brief Reserve a pending slot and operation identity, then copy a new EVENT
 * or REQUEST. No callback during submission. The exclusive absolute deadline
 * uses monotonic microseconds. Failure preserves the token. */
xlink_status_t xlink_delivery_submit(xlink_delivery_t* delivery,
                                     uint8_t binding, const uint8_t* payload,
                                     uint16_t size, uint64_t deadline_us,
                                     uint64_t now_us,
                                     xlink_delivery_token_t* out);

/** \brief Consume a decoded and trusted record on the owner. An unmatched
 * or expired feedback cannot complete a new operation. New inbound work is
 * copied and delivered by step. A matching replay schedules cached feedback.
 * Received payload bytes are borrowed through this call. */
xlink_status_t xlink_delivery_ingress(xlink_delivery_t* delivery,
                                      const xlink_canonical_record_t* record,
                                      uint64_t now_us);

/** \brief Cache the terminal RPC outcome before publishing it. Accepts only
 * a live running token. Duplicate, queued or retired tokens cannot resolve.
 * The supplied result may be reused when this call returns. */
xlink_status_t xlink_delivery_resolve(xlink_delivery_t* delivery,
                                      xlink_delivery_token_t token,
                                      uint8_t outcome, const uint8_t* result,
                                      uint16_t size, uint64_t now_us);

/** \brief Settle one pending local operation with CANCELLED (or TIMEOUT if
 * its deadline has arrived). Does not revoke copies held by the transport. */
xlink_status_t xlink_delivery_cancel(xlink_delivery_t* delivery,
                                     xlink_delivery_token_t token,
                                     uint64_t now_us);

/** \brief Execute at most budget sends, adoptions, or terminal notifications.
 * An attempted send or adoption consumes one unit, including BUSY. Visit each
 * slot at most once per call in round-robin order. Returns the exact work
 * count. Calls from any callback are rejected. */
xlink_status_t xlink_delivery_step(xlink_delivery_t* delivery, uint64_t now_us,
                                   size_t budget, size_t* worked);

/** \brief Report the earliest eligible absolute wake time in microseconds.
 * Ready work reports now_us. Idle returns NOT_FOUND and preserves wake_us.
 * This call neither steps the engine nor changes its last observed clock. */
xlink_status_t xlink_delivery_next(const xlink_delivery_t* delivery,
                                   uint64_t now_us, uint64_t* wake_us);

/** \brief Install a product-verified strictly newer generation for a peer.
 * Running RPC handlers for that peer must first resolve. This operation then
 * cancels only that peer's pending operations and discards its old history.
 * The product retires queued old link traffic before exposing the new peer. */
xlink_status_t xlink_delivery_rebind_peer(xlink_delivery_t* delivery,
                                          uint8_t peer, uint64_t generation,
                                          uint64_t now_us);

/** \brief Close after the owner stops ingress and all running RPC handlers
 * have resolved. Cancels remaining local operations. The product separately
 * drains transport copies and fences stale producers before reclaiming state.
 */
xlink_status_t xlink_delivery_close(xlink_delivery_t* delivery,
                                    uint64_t now_us);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_MESSAGING_DELIVERY_H */
