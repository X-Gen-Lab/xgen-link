/**
 * \file            reconfigure.h
 * \brief           Authenticated and quiesced local deployment changes
 * \author          X-Gen Lab
 */
#ifndef XLINK_MANAGEMENT_RECONFIGURE_H
#define XLINK_MANAGEMENT_RECONFIGURE_H

#include <xlink/management/snapshot.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Synchronous owner operation. BUSY retains the operation for retry.
 * The first close call gates all affected ingress and submissions before
 * returning. Drain returns OK only after affected work is settled,
 * old events are fenced and the final driver accesses are complete.
 */
typedef xlink_status_t (*xlink_reconfigure_gate_fn)(void* context,
                                                    uint64_t now_us);

/** \brief Publish an already prepared, infallible binding selection while
 * its gate is closed. This callback runs once after a durable publication
 * or to restore the prior selection after a safe drain. NULL selects the
 * unchanged static plane with no managed snapshot. No callback may reenter.
 */
typedef void (*xlink_reconfigure_publish_fn)(
    void* context, const xlink_management_snapshot_t* plan, uint64_t now_us);

/** \brief Immutable local gate and binding operations. Provision and validate
 * the successor's resources before durable commit. A publication performs
 * only the infallible owner-local selection and reopens its admitted work.
 */
typedef struct {
    xlink_reconfigure_gate_fn close;
    xlink_reconfigure_gate_fn drain;
    xlink_reconfigure_publish_fn publish;
    void* context;
} xlink_reconfigure_ops_t;

/** \brief One observable local configuration transaction. */
typedef enum {
    XLINK_RECONFIGURE_IDLE,
    XLINK_RECONFIGURE_PREPARED,
    XLINK_RECONFIGURE_CLOSING,
    XLINK_RECONFIGURE_DRAINING,
    XLINK_RECONFIGURE_READY,
    XLINK_RECONFIGURE_FAULTED
} xlink_reconfigure_phase_t;

/** \brief Terminal step result. Only a successful commit returns retired.
 * A closed gate requires explicit product recovery before admitting work.
 */
typedef struct {
    const xlink_management_snapshot_t* retired;
    uint64_t version;
    bool gate_closed;
} xlink_reconfigure_result_t;

/** \brief Caller-owned and zero-initialized. One owner serializes this state,
 * the manager and affected components. Members are private. During a change,
 * use this transaction exclusively for publication and manager lifecycle.
 */
typedef struct {
    xlink_management_t* manager;
    const xlink_reconfigure_ops_t* ops;
    const xlink_management_snapshot_t* candidate;
    const uint8_t* proof;
    size_t proof_size;
    uint64_t now_us;
    xlink_reconfigure_phase_t phase;
    bool cancelled;
    bool calling;
} xlink_reconfigure_t;

/** \brief Authenticate and admit a successor without disturbing live work.
 * The immutable candidate, proof and operations outlive the transaction.
 * All referenced storage is disjoint from the transaction state.
 * After successful commit the installed candidate has the manager's normal
 * installed lifetime. The product persists generation watermarks for nodes
 * removed and later introduced in distinct updates.
 */
xlink_status_t xlink_reconfigure_begin(
    xlink_reconfigure_t* change, xlink_management_t* manager,
    const xlink_reconfigure_ops_t* ops,
    const xlink_management_snapshot_t* candidate, const uint8_t* proof,
    size_t proof_size, uint64_t now_us);

/** \brief Perform one bounded transition using local monotonic microseconds.
 * BUSY leaves result unchanged. OK publishes the successor. Cancellation,
 * expired authority and failed validation leave the last installed snapshot
 * in place. Uncertain storage, drain or gate failure keeps admission closed.
 * Result storage is disjoint from the assembly and receives terminal state.
 */
xlink_status_t xlink_reconfigure_step(xlink_reconfigure_t* change,
                                      uint64_t now_us,
                                      xlink_reconfigure_result_t* result);

/** \brief Request rollback before commit. A started close is followed by a
 * complete drain before restoring the still-valid prior binding selection.
 */
xlink_status_t xlink_reconfigure_cancel(xlink_reconfigure_t* change);

/** \brief Retire a faulted transaction after a successful drain. Admission
 * stays closed. Only product recovery can validate a new storage watermark
 * and decide to reopen the underlying manager and providers.
 */
xlink_status_t xlink_reconfigure_retire(xlink_reconfigure_t* change,
                                        uint64_t now_us);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_MANAGEMENT_RECONFIGURE_H */
