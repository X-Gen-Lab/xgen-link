/**
 * \file            tx.h
 * \brief           Static frame scheduler and driver last-access tickets
 * \author          X-Gen Lab
 */
#ifndef XLINK_BINDINGS_CAN_TX_H
#define XLINK_BINDINGS_CAN_TX_H

#include <stddef.h>
#include <xlink/bindings/can/frame.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Producer storage policy for the submitted single-hop record. */
typedef enum {
    XLINK_TRANSPORT_COPY = 0,
    XLINK_TRANSPORT_BORROW = 1,
    XLINK_TRANSPORT_TRANSFER = 2
} xlink_transport_ownership_t;

/** \brief Driver result for one proposed frame. COPIED proves the driver's
 * last read from the supplied storage. BORROWED requires a later completion.
 * BUSY and FAILED consume nothing and promise no subsequent access.
 */
typedef enum {
    XLINK_TRANSPORT_COPIED,
    XLINK_TRANSPORT_BORROWED,
    XLINK_TRANSPORT_BUSY,
    XLINK_TRANSPORT_FAILED
} xlink_transport_offer_t;

/** \brief Retain this complete ticket for last access. The opaque issuer
 * identifies the live interface object. A shared completion queue may carry
 * tickets from several interfaces with identical generations and serials.
 */
typedef struct {
    uint64_t generation;
    uint64_t serial;
    uintptr_t issuer;
} xlink_transport_ticket_t;

/** \brief Non-reentrant provider. A borrowed frame and its data remain stable
 * through the matching completion. The driver enforces real mailbox credit.
 */
typedef xlink_transport_offer_t (*xlink_transport_offer_fn)(
    void* context, const xlink_transport_frame_t* frame,
    xlink_transport_ticket_t ticket);

/** \brief Owner notification after last access. OK identifies local handoff
 * and return of all driver borrows. Physical delivery is a separate stage.
 */
typedef void (*xlink_transport_release_fn)(void* context,
                                           xlink_status_t outcome);

/** \brief Absolute expiry uses the configured monotonic microsecond clock.
 * COPY permits producer reuse on admission. BORROW holds immutable data until
 * release. TRANSFER hands the block to the scheduler on OK, then release
 * returns it to the supplied pool or recycler. Both held modes require a
 * release callback and wait for the driver's last access, including after
 * cancellation. A refused submission retains caller ownership in all modes.
 */
typedef struct {
    const uint8_t* data;
    uint16_t size;
    uint64_t deadline_us;
    uint8_t ownership;
    xlink_transport_release_fn release;
    void* context;
} xlink_transport_tx_record_t;

/** \brief Immutable lane. One token replenishes per period_us up to burst.
 * max_lifetime_us bounds admitted residence of unsent work. residence_us
 * bounds old frames after their last possible release. The product supplies
 * valid bounds for its actual queues and links. Compact has max_record = 8.
 */
typedef struct {
    uint32_t can_id;
    uint64_t generation;
    uint16_t max_record;
    uint32_t max_lifetime_us;
    uint32_t residence_us;
    uint32_t period_us;
    uint16_t burst;
    uint8_t mode;
    uint8_t first_transfer_id;
} xlink_transport_tx_lane_t;

/** \brief One slot per lane in manifest order. Supply copy_data and
 * copy_capacity for COPY or NULL and zero for a BORROW-only lane. All other
 * fields are private. The copy store remains dedicated through deinit.
 */
typedef struct {
    uint8_t* copy_data;
    uint16_t copy_capacity;
    const uint8_t* data;
    xlink_transport_release_fn release;
    void* context;
    uint64_t generation;
    uint64_t deadline_us;
    uint64_t refill_us;
    uint64_t last_access_us;
    uint16_t tokens;
    uint16_t size;
    uint16_t offset;
    uint8_t next_transfer_id;
    uint8_t flags;
    uint8_t outcome;
} xlink_transport_tx_slot_t;

/** \brief Single-owner interface deployment. All tables, contexts and
 * dedicated storage outlive the interface and are disjoint. The single
 * frame_data area must fit the largest configured MTU. max_active reserves
 * 1..count simultaneous records. Clock and offer are non-reentrant.
 */
typedef struct {
    const xlink_transport_tx_lane_t* lanes;
    xlink_transport_tx_slot_t* slots;
    uint8_t count;
    uint8_t max_active;
    uint8_t* frame_data;
    uint8_t frame_capacity;
    uint64_t (*now)(void* context);
    void* clock_context;
    xlink_transport_offer_fn offer;
    void* driver_context;
} xlink_transport_tx_config_t;

/** \brief Zero-initialize once before init. Fields are private. Producer,
 * timer, writable and terminal events are serialized by the interface owner.
 */
typedef struct {
    const xlink_transport_tx_config_t* config;
    xlink_transport_frame_t frame;
    uint64_t serial;
    uint8_t active;
    uint8_t held_lane;
    bool stepping;
    bool in_offer;
} xlink_transport_tx_t;

/** \brief Validate the complete deployment before opening its lane mappings.
 * At first activation the product establishes trusted generation isolation.
 */
xlink_status_t
xlink_transport_tx_init(xlink_transport_tx_t* tx,
                        const xlink_transport_tx_config_t* config);

/** \brief Release after every lane has stopped and drained. To start a new
 * interface lifetime, the product establishes fresh generations, fences old
 * provider events and proves bilateral isolation of reused wire mappings.
 */
xlink_status_t xlink_transport_tx_deinit(xlink_transport_tx_t* tx);

/** \brief Admit a record atomically by manifest index and live generation.
 * Rate, context or transfer-ID residence backpressure returns BUSY before
 * consuming bytes, a token or a transfer ID.
 */
xlink_status_t
xlink_transport_tx_submit(xlink_transport_tx_t* tx, uint8_t lane,
                          uint64_t generation,
                          const xlink_transport_tx_record_t* record);

/** \brief Attempt at most budget items. Each driver offer, expiry or release
 * notification is one item. Driver BUSY sleeps that lane until writable.
 * Budget zero preserves all state. Recursive stepping returns BUSY.
 */
xlink_status_t xlink_transport_tx_step(xlink_transport_tx_t* tx, size_t budget,
                                       size_t* processed);

/** \brief Side-effect-free next wake. Return false to wait for an external
 * event. A ready item returns now_us. Check after registering wake interest.
 */
bool xlink_transport_tx_next(const xlink_transport_tx_t* tx, uint64_t now_us,
                             uint64_t* wake_us);

/** \brief Reopen a busy lane on a driver write opportunity. */
xlink_status_t xlink_transport_tx_writable(xlink_transport_tx_t* tx,
                                           uint8_t lane, uint64_t generation);

/** \brief Record final access once for a matching outstanding driver borrow.
 * An unrelated, stale or duplicate event returns NOT_FOUND.
 */
xlink_status_t xlink_transport_tx_complete(xlink_transport_tx_t* tx,
                                           xlink_transport_ticket_t ticket);

/** \brief Cancel the lane's current operation. An outstanding borrow keeps
 * both record and frame unavailable until the matching final-access event.
 */
xlink_status_t xlink_transport_tx_cancel(xlink_transport_tx_t* tx, uint8_t lane,
                                         uint64_t generation);

/** \brief Close admission and cancel this generation's unsent work. Other
 * lanes keep their quotas. Retain an open path for final-access events.
 */
xlink_status_t xlink_transport_tx_stop(xlink_transport_tx_t* tx, uint8_t lane,
                                       uint64_t generation);

/** \brief True after stop, final access and pending release notification. */
bool xlink_transport_tx_drained(const xlink_transport_tx_t* tx, uint8_t lane);

/** \brief Reopen a drained mapping with a strictly newer generation and
 * bilateral proof excluding all old frames. The lane retains its remaining
 * token credit. The 64-bit interface ticket counter stays monotone and
 * exhausts permanently after its final issue.
 */
xlink_status_t
xlink_transport_tx_rebind(xlink_transport_tx_t* tx, uint8_t lane,
                          uint64_t generation,
                          const xlink_transport_barrier_t* barrier);

#ifdef __cplusplus
}
#endif

#endif /* XLINK_BINDINGS_CAN_TX_H */
