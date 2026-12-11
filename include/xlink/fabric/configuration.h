/**
 * \file            configuration.h
 * \brief           Bounded cross-device configuration and recovery
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_FABRIC_CONFIGURATION_H
#define XLINK_FABRIC_CONFIGURATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XLINK_FABRIC_PLAN_DIGEST_SIZE           32U
#define XLINK_FABRIC_CONFIGURATION_MESSAGE_SIZE 80U

/** \brief Transaction numbers increase within one authority. The nonzero
 * SHA-256 digest identifies the immutable plan, including its participants
 * and affected Flows. The product authenticates that plan. Base revision
 * zero is allowed for the first deployment.
 */
typedef struct {
    uint64_t transaction;
    uint64_t base_revision;
    uint64_t target_revision;
    uint64_t authority;
    uint8_t digest[XLINK_FABRIC_PLAN_DIGEST_SIZE];
} xlink_fabric_plan_id_t;

/** \brief Stable participant ID and its provisioned authenticated principal. */
typedef struct {
    uint64_t principal;
    uint32_t participant;
} xlink_fabric_configuration_member_t;

/** \brief Sorted, unique, nonzero member and affected Flow IDs. Each member
 * has a distinct principal. Arrays and plan are immutable and borrowed by
 * the owner through retirement. The product provisions the target contents
 * and validates their correspondence to the supplied digest.
 */
typedef struct {
    xlink_fabric_plan_id_t id;
    const xlink_fabric_configuration_member_t* members;
    const uint32_t* affected_flows;
    uint16_t flow_count;
    uint8_t member_count;
} xlink_fabric_configuration_plan_t;

/** \brief Each successful acknowledgement certifies the named stage. Install
 * includes verification of the exact installed revision and digest. Cancel
 * includes restoration and verification of the base while fenced.
 */
typedef enum {
    XLINK_FABRIC_PREPARE = 1,
    XLINK_FABRIC_QUIESCE,
    XLINK_FABRIC_INSTALL,
    XLINK_FABRIC_ACTIVATE,
    XLINK_FABRIC_CANCEL
} xlink_fabric_configuration_step_t;

/** \brief Send over a product-owned authenticated, replay-protected channel.
 * A decoded command is untrusted until the channel supplies its verified
 * principal. Participant generation is the current trusted boot incarnation
 * or binding to the product's authenticated session. The two APIs compare it
 * exactly. Requests and acknowledgements have distinct representations.
 */
typedef struct {
    xlink_fabric_plan_id_t id;
    uint64_t generation;
    uint32_t participant;
    uint8_t step;
    bool acknowledgement;
} xlink_fabric_configuration_message_t;

/** \brief Encode to the fixed-width little-endian format, version 1. The
 * output preserves its bytes on failure. The message and wire storage are
 * disjoint. Decoding certifies geometry only and preserves output on failure.
 */
xlink_status_t xlink_fabric_configuration_encode(
    const xlink_fabric_configuration_message_t* message, uint8_t* wire,
    size_t size);
xlink_status_t xlink_fabric_configuration_decode(
    const uint8_t* wire, size_t size,
    xlink_fabric_configuration_message_t* message);

/** \brief Durably recorded facts. COMMITTED allows target installation.
 * COMPLETED records a previously verified activation barrier. A restarted
 * participant still starts with its affected gate shut and verifies again.
 */
typedef enum {
    XLINK_FABRIC_JOURNAL_EMPTY = 0,
    XLINK_FABRIC_JOURNAL_PROPOSED,
    XLINK_FABRIC_JOURNAL_PREPARED,
    XLINK_FABRIC_JOURNAL_QUIESCED,
    XLINK_FABRIC_JOURNAL_COMMITTED,
    XLINK_FABRIC_JOURNAL_ABORT,
    XLINK_FABRIC_JOURNAL_COMPLETED,
    XLINK_FABRIC_JOURNAL_ABORTED
} xlink_fabric_configuration_phase_t;

/** \brief One recoverable journal slot per coordinator or participant, scoped
 * to one authority for its lifetime. Slot 0 is the coordinator. A fresh
 * record has EMPTY and all-zero identity, and the slot's participant ID.
 * For every other phase all identity fields have their normal meanings.
 */
typedef struct {
    xlink_fabric_plan_id_t id;
    uint32_t participant;
    uint8_t phase;
} xlink_fabric_configuration_record_t;

/** \brief Single-owner, rollback-resistant provider. Read returns OK only for
 * a confirmed durable record, including an explicitly provisioned EMPTY.
 * Compare-and-store matches every field in expected and atomically persists
 * next before returning OK. BUSY means no bytes were made visible and no
 * write can still complete. Any other store result is treated as uncertain.
 * Future read must durably resolve any interrupted write before returning OK.
 * Missing, corrupt or rolled-back storage never supplies an EMPTY result.
 * The provider may block and belongs only to a non-real-time owner domain.
 * Callbacks borrow inputs through return and may not reenter the owner.
 */
typedef struct {
    xlink_status_t (*read)(void* context,
                           xlink_fabric_configuration_record_t* record);
    xlink_status_t (*compare_store)(
        void* context, const xlink_fabric_configuration_record_t* expected,
        const xlink_fabric_configuration_record_t* next);
    void* context;
} xlink_fabric_configuration_journal_t;

/** \brief Check current authority and target plan binding, including any
 * local monotonic authority lease. Invoked before executing actions or
 * issuing commands. Trusted channel principal is checked separately.
 */
typedef xlink_status_t (*xlink_fabric_configuration_authorize_fn)(
    void* context, const xlink_fabric_configuration_plan_t* plan,
    uint64_t now_us);

/** \brief Coordinator uses a local journal and bounded report storage.
 * The product retries lost requests over an authenticated channel, applies
 * its delivery age and revocation policy, and supplies current peer binding
 * proofs. The authorizer checks current authority and any required peer
 * evidence before emitting a command. Each receipt certifies one phase
 * for the bound generation. Product gates check current admission at use.
 */
typedef struct {
    const xlink_fabric_configuration_plan_t* plan;
    const xlink_fabric_configuration_journal_t* journal;
    xlink_fabric_configuration_authorize_fn authorize;
    void* context;
} xlink_fabric_coordinator_config_t;

/** \brief Private per-member workspace, one entry per declared member. */
typedef struct {
    uint64_t generation;
    uint8_t sent;
    uint8_t acknowledged;
} xlink_fabric_configuration_progress_t;

/** \brief Zero-initialize before use. Caller-owned single-executor state.
 * All state and workspace are disjoint. Members are private.
 */
typedef struct {
    const xlink_fabric_coordinator_config_t* config;
    xlink_fabric_configuration_progress_t* progress;
    xlink_fabric_configuration_record_t record;
    uint64_t now_us;
    bool recovering;
    bool calling;
} xlink_fabric_coordinator_t;

/** \brief Start or recover one immutable plan. Recovery in the same state
 * uses the same assembly. A new plan requires a new initialized owner state
 * and a terminal journal entry with matching base and newer transaction ID.
 * Progress capacity is in entries. Now and all later mutating operations
 * use one owner-monotonic clock in microseconds.
 */
xlink_status_t
xlink_fabric_coordinator_init(xlink_fabric_coordinator_t* state,
                              const xlink_fabric_coordinator_config_t* config,
                              xlink_fabric_configuration_progress_t* progress,
                              size_t capacity, uint64_t now_us);

/** \brief Bind a participant to the current generation proven by the trusted
 * product. A newer binding invalidates that member's previous evidence.
 * After coordinator recovery, obtain fresh current binding proofs for all
 * participants before calling this API. An unchanged binding is idempotent.
 */
xlink_status_t xlink_fabric_coordinator_bind(xlink_fabric_coordinator_t* state,
                                             uint32_t participant,
                                             uint64_t authenticated_principal,
                                             uint64_t generation,
                                             uint64_t now_us);

/** \brief Emit (or retry) the next command to the named member. NOT_FOUND
 * means there is no command for this member at the current barrier.
 */
xlink_status_t
xlink_fabric_coordinator_next(xlink_fabric_coordinator_t* state,
                              uint32_t participant, uint64_t now_us,
                              xlink_fabric_configuration_message_t* message);

/** \brief Accept an authenticated report for an issued command. An exact
 * duplicate has no effect. A mismatched ID, principal or generation is denied.
 */
xlink_status_t xlink_fabric_coordinator_report(
    xlink_fabric_coordinator_t* state, uint64_t authenticated_principal,
    const xlink_fabric_configuration_message_t* report, uint64_t now_us);

/** \brief Advance one durable coordinator boundary when all required
 * reports are present. BUSY waits for progress or a no-write journal retry.
 * OK means a boundary was recorded or all current members already settled.
 */
xlink_status_t
xlink_fabric_coordinator_advance(xlink_fabric_coordinator_t* state,
                                 uint64_t now_us);

/** \brief Record a durable abort before commitment. A committed plan can
 * recover only toward that target, or via a separate higher transaction.
 */
xlink_status_t
xlink_fabric_coordinator_cancel(xlink_fabric_coordinator_t* state,
                                uint64_t now_us);

/** \brief Report confirmed decision and whether every current binding has
 * acknowledged its terminal command. Recovery returns BUSY.
 */
xlink_status_t
xlink_fabric_coordinator_state(const xlink_fabric_coordinator_t* state,
                               xlink_fabric_configuration_phase_t* phase,
                               bool* settled);

/** \brief Idempotent local operations for the exact immutable plan. Prepare
 * validates and reserves all successor resources. Close synchronously stops
 * new affected work on ingress and egress before returning. Drain settles
 * and fences affected old accesses, including DMA/IRQ and held buffers.
 * Install and restore select target or base without reopening the gate. The
 * product re-verifies the exact installed revision, binding and digest.
 * Current_time samples the owner-monotonic microsecond clock used by the
 * entry points. It is required after potentially blocking steps. The
 * participant rechecks transaction authorization after storage and before
 * opening an affected gate or reporting that a stage succeeded.
 * Open is an idempotent, nonblocking owner operation. At the actual gate
 * transition the provider checks current revision, admission, authority and
 * peer binding under the product's gate contract. The supplied clock sample
 * is a lower time bound. A provider must use a fresh time sample there or
 * prove authorization and peer evidence remain valid through a bounded
 * open. When publication can be delayed by preemption, the gate must bind
 * the grant to the observed expiry and check that expiry on each use. On
 * BUSY or failure the affected gate remains closed. The static base has its
 * own authority when a fresh assembly resumes it.
 * All callbacks run on the owner without reentry. Unaffected work is outside
 * these callbacks. Any operation may be retried after a process or device
 * restart, including after the target has already been installed.
 */
typedef struct {
    xlink_fabric_configuration_authorize_fn authorize;
    xlink_status_t (*current_time)(void* context, uint64_t* now_us);
    xlink_status_t (*prepare)(void* context,
                              const xlink_fabric_configuration_plan_t* plan,
                              uint64_t now_us);
    void (*close)(void* context, const xlink_fabric_configuration_plan_t* plan);
    xlink_status_t (*drain)(void* context,
                            const xlink_fabric_configuration_plan_t* plan,
                            uint64_t now_us);
    xlink_status_t (*install)(void* context,
                              const xlink_fabric_configuration_plan_t* plan,
                              uint64_t now_us);
    xlink_status_t (*restore)(void* context,
                              const xlink_fabric_configuration_plan_t* plan,
                              uint64_t now_us);
    xlink_status_t (*verify)(void* context,
                             const xlink_fabric_configuration_plan_t* plan,
                             uint64_t revision, uint64_t now_us);
    xlink_status_t (*open)(void* context,
                           const xlink_fabric_configuration_plan_t* plan,
                           uint64_t revision, uint64_t now_us);
    void* context;
} xlink_fabric_participant_ops_t;

/** \brief The gate controls only the affected Flows. On device startup the
 * product starts it closed. Boot generation is from a trusted source.
 */
typedef struct {
    const xlink_fabric_configuration_plan_t* plan;
    const xlink_fabric_configuration_journal_t* journal;
    const xlink_fabric_participant_ops_t* ops;
    uint64_t generation;
    uint32_t participant;
} xlink_fabric_participant_config_t;

/** \brief Zero-initialize before use. Caller-owned single-executor state.
 * Only the role owner may use these private members.
 */
typedef struct {
    const xlink_fabric_participant_config_t* config;
    xlink_fabric_configuration_record_t record;
    uint64_t now_us;
    bool recovering;
    bool calling;
    bool prepared;
    bool fenced;
    bool installed;
    bool confirmed_install;
    bool opened;
} xlink_fabric_participant_t;

/** \brief Close the affected gate, load durable state and start or recover
 * the plan. A confirmed fresh slot or completed prior plan can resume the
 * separately verified base. A current recovered plan remains gated until
 * an authenticated coordinator command verifies and opens it. No dynamic
 * allocation. Unknown storage leaves the gate shut; retry init with the
 * same assembly to recover. Other entry points use one owner-monotonic
 * clock in microseconds. Replacing the trusted participant generation needs
 * a newly started owner with its gate closed.
 */
xlink_status_t
xlink_fabric_participant_init(xlink_fabric_participant_t* state,
                              const xlink_fabric_participant_config_t* config,
                              uint64_t now_us);

/** \brief Execute the authenticated command and return its report only on
 * success. Retry the same command on BUSY. Failures preserve report storage.
 * A storage failure requires recovery through init. Once the decision is
 * durable, local cancellation or opening an incompatible base is forbidden.
 */
xlink_status_t xlink_fabric_participant_apply(
    xlink_fabric_participant_t* state, uint64_t authenticated_principal,
    const xlink_fabric_configuration_message_t* command, uint64_t now_us,
    xlink_fabric_configuration_message_t* report);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_FABRIC_CONFIGURATION_H */
