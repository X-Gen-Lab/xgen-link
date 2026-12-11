/**
 * \file            lifecycle.h
 * \brief           Generation-bound Flow enablement and retirement
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_FABRIC_LIFECYCLE_H
#define XLINK_FABRIC_LIFECYCLE_H

#include <stdbool.h>
#include <xlink/base/status.h>
#include <xlink/fabric/identity.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Length of the canonical deployment's SHA-256 digest. */
#define XLINK_FABRIC_DEPLOYMENT_DIGEST_SIZE 32U

/** \brief One scoped admission of a Flow. The authority issues the
 * deployment revision and digest; the owner issues the activation for
 * this Flow. Node bindings and the selected path have separate issuers.
 */
typedef struct {
    xlink_fabric_domain_identity_t source;
    xlink_fabric_domain_identity_t target;
    uint64_t revision;
    uint64_t activation;
    uint64_t source_node_generation;
    uint64_t target_node_generation;
    uint64_t path_generation;
    uint32_t flow_id;
    uint32_t path_id;
    uint8_t deployment_digest[XLINK_FABRIC_DEPLOYMENT_DIGEST_SIZE];
} xlink_fabric_flow_binding_t;

/** \brief Finite evidence on the Flow owner's clock, in monotonic
 * microseconds. The value of observation_id is scoped to the verifier.
 * protected_path asserts the verifier's required end-to-end protection.
 */
typedef struct {
    xlink_fabric_flow_binding_t binding;
    uint64_t observation_id;
    uint64_t observed_us;
    uint64_t expires_us;
    bool protected_path;
} xlink_fabric_flow_evidence_t;

/** \brief Establish compatible installed identities, confirmed provider
 * generation and positive timing, feedback, resource and trust admission.
 * The declared expiry must not exceed the path's own current lease. An
 * unsupported or uncertain check does not open the Flow. Results apply only
 * to the scoped admission. A product may use xlink_path_state and the
 * existing path's admission provider to supply its link-side evidence.
 */
typedef xlink_status_t (*xlink_fabric_flow_verify_fn)(
    void* context, const xlink_fabric_flow_evidence_t* evidence,
    uint64_t now_us);

/** \brief A bounded owner-side phase operation. BUSY allows a retry of the
 * same phase, while any failure keeps the gate closed and storage retained.
 * A fence returns OK only after provider last access to the named binding
 * is proven. A phase may drive the existing System or Path retirement APIs.
 */
typedef xlink_status_t (*xlink_fabric_flow_phase_fn)(
    void* context, const xlink_fabric_flow_binding_t* binding);

/** \brief Immutable policy and owner-side phase dependencies. The optional
 * operations are absent only when that phase has no external obligation.
 * verify and fence are required. The config remains live for the gate's
 * lifetime. Callbacks are synchronous and may not reenter the same gate.
 */
typedef struct {
    xlink_fabric_flow_verify_fn verify;
    xlink_fabric_flow_phase_fn quiesce;
    xlink_fabric_flow_phase_fn drain;
    xlink_fabric_flow_phase_fn fence;
    xlink_fabric_flow_phase_fn release;
    void* context;
    uint64_t max_observation_age_us;
    uint32_t flow_id;
    bool require_protection;
} xlink_fabric_flow_config_t;

typedef enum {
    XLINK_FABRIC_FLOW_CLOSED,
    XLINK_FABRIC_FLOW_ACTIVE,
    XLINK_FABRIC_FLOW_QUIESCING,
    XLINK_FABRIC_FLOW_DRAINING,
    XLINK_FABRIC_FLOW_FENCING,
    XLINK_FABRIC_FLOW_RELEASING
} xlink_fabric_flow_phase_t;

/** \brief Caller-owned gate. Zero before first use. All operations,
 * including observation, are serialized by the Flow owner. Keep the
 * watermark and accepted revision for the full service lifetime.
 */
typedef struct {
    const xlink_fabric_flow_config_t* config;
    xlink_fabric_flow_evidence_t evidence;
    uint64_t now_us;
    xlink_fabric_flow_phase_t phase;
    bool calling;
} xlink_fabric_flow_t;

/** \brief Bind a gate to its flow ID, initially closed. */
xlink_status_t xlink_fabric_flow_init(xlink_fabric_flow_t* flow,
                                      const xlink_fabric_flow_config_t* config);

/** \brief After provider preparation, open the exact admitted activation.
 * A new activation is strictly newer for this Flow. A revision cannot move
 * backward or change its digest. The owner's clock is monotonic across
 * activations of this gate. Verification failure leaves the Flow closed.
 */
xlink_status_t
xlink_fabric_flow_activate(xlink_fabric_flow_t* flow,
                           const xlink_fabric_flow_evidence_t* evidence,
                           uint64_t now_us);

/** \brief Check the named activation before enqueuing, forwarding or
 * adopting work. deadline_us is the operation's original exclusive owner
 * clock deadline. No deadline or operation identity is renewed across
 * path changes. Expired admission closes the gate regardless of polling.
 */
xlink_status_t
xlink_fabric_flow_check(xlink_fabric_flow_t* flow,
                        const xlink_fabric_flow_binding_t* binding,
                        uint64_t deadline_us, uint64_t now_us);

/** \brief Immediately close new work for a matching activation. An old
 * fault or permission withdrawal cannot affect a newer binding. The same
 * activation may be withdrawn again while retiring.
 */
xlink_status_t
xlink_fabric_flow_withdraw(xlink_fabric_flow_t* flow,
                           const xlink_fabric_flow_binding_t* binding);

/** \brief Advance retirement by at most one nonempty provider operation.
 * Active leases are checked against now_us before progress. Once closed
 * to new work, phases may progress without a functioning time source.
 * Returns NOT_FOUND while a valid activation is active. A provider error
 * retains the same phase. Successful intermediate progress returns BUSY
 * until released, while an already closed gate returns OK.
 */
xlink_status_t xlink_fabric_flow_step(xlink_fabric_flow_t* flow,
                                      uint64_t now_us);

/** \brief Observe the phase and accepted owner activation. While active,
 * check or step at wake_us to expire the lease. UINT64_MAX means the
 * current phase needs an external event or immediate provisioned service.
 */
xlink_status_t xlink_fabric_flow_state(const xlink_fabric_flow_t* flow,
                                       xlink_fabric_flow_phase_t* phase,
                                       uint64_t* activation, uint64_t* wake_us);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_FABRIC_LIFECYCLE_H */
