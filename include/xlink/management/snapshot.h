/**
 * \file            snapshot.h
 * \brief           Authorized configuration snapshots and candidate discovery
 * \author          X-Gen Lab
 */
#ifndef XLINK_MANAGEMENT_SNAPSHOT_H
#define XLINK_MANAGEMENT_SNAPSHOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <xlink/time/clock.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Authorization stays in the namespace chosen by the installed Flow.
 * Expiry in the managed namespace never selects rules from the static one.
 */
typedef enum {
    XLINK_MANAGEMENT_MANAGED,
    XLINK_MANAGEMENT_STATIC
} xlink_management_scope_t;

/** \brief Facts established by the caller before authorization. Authentication
 * of a neighboring peer and of an originating endpoint are separate facts.
 */
typedef enum {
    XLINK_MANAGEMENT_TRUSTED_LINK = 0x01U,
    XLINK_MANAGEMENT_HOP = 0x02U,
    XLINK_MANAGEMENT_ENDPOINT = 0x04U,
    XLINK_MANAGEMENT_SOURCE_CLOCK = 0x08U
} xlink_management_protection_t;

/** \brief One enrolled logical node and its current activation. */
typedef struct {
    uint64_t generation;
    uint16_t domain;
    uint16_t node;
} xlink_management_node_t;

/** \brief Full endpoint address with the generation of its owning node. */
typedef struct {
    uint64_t generation;
    uint16_t domain;
    uint16_t node;
    uint16_t endpoint;
} xlink_management_address_t;

/** \brief Unique endpoint address with its statically assigned schema. */
typedef struct {
    xlink_management_address_t address;
    uint16_t schema;
} xlink_management_endpoint_t;

/** \brief Policy lookup key. Product-defined operation, path and schema
 * identifiers are nonzero. Association zero is for a trusted clear path.
 * Subject identifies the actual verified principal in this deployment.
 */
typedef struct {
    xlink_management_address_t source;
    xlink_management_address_t target;
    uint64_t subject;
    uint32_t association;
    uint16_t path;
    uint16_t schema;
    uint16_t operation;
    uint8_t kind;
} xlink_management_key_t;

/** \brief Exact grant with a payload ceiling and half-open time window.
 * requirements is a mask of xlink_management_protection_t facts. With
 * credential_clock, the window is in the credential time domain, otherwise
 * it uses this owner's monotonic clock. All readings are microseconds.
 */
typedef struct {
    xlink_management_key_t key;
    uint64_t not_before_us;
    uint64_t expires_us;
    uint16_t max_payload;
    uint8_t requirements;
    bool credential_clock;
} xlink_management_rule_t;

/** \brief All tables are immutable for the entire installed lifetime. An
 * empty managed snapshot can revoke every grant. Managed versions start at
 * one and expire at expires_us. The optional static table uses version zero
 * and can use expires_us zero for unbounded deployment lifetime.
 */
typedef struct {
    const xlink_management_node_t* nodes;
    const xlink_management_endpoint_t* endpoints;
    const xlink_management_rule_t* rules;
    uint64_t version;
    uint64_t expires_us;
    uint8_t node_count;
    uint8_t endpoint_count;
    uint8_t rule_count;
} xlink_management_snapshot_t;

/** \brief Verify the complete candidate and lease against an authorized
 * configuration issuer. The product binds the proof to the actual table
 * contents and trustworthy configuration epoch. The callback is synchronous.
 */
typedef xlink_status_t (*xlink_management_verify_fn)(
    void* context, const xlink_management_snapshot_t* candidate,
    const uint8_t* proof, size_t proof_size, uint64_t now_us);

/** \brief Check product-owned path, association, schema and resource
 * admission before any version commit or publication. Synchronous and
 * validation-only. Both callbacks may inspect the table through return.
 */
typedef xlink_status_t (*xlink_management_validate_fn)(
    void* context, const xlink_management_snapshot_t* candidate);

/** \brief Commit a strictly increasing, exclusive-owner anti-rollback
 * watermark. Provider compares previous, then persists next before returning
 * OK. An uncertain write leaves the data plane on its last good snapshot and
 * requires trusted recovery before another update.
 */
typedef xlink_status_t (*xlink_management_store_fn)(void* context,
                                                    uint64_t previous,
                                                    uint64_t next);

/** \brief One untrusted observation. Lease is local monotonic microseconds,
 * capabilities are advisory. Neither field can authorize an address.
 */
typedef struct {
    xlink_management_node_t node;
    uint64_t expires_us;
    uint32_t capabilities;
} xlink_management_candidate_t;

/** \brief Static capacity and authority. Callbacks cannot reenter management.
 * recovered_version is the authenticated initial watermark. Without store,
 * verify must ensure monotonic authority across boots, for example by binding
 * updates to a fresh, replay-protected management session and a trusted
 * recovered version. Candidate storage is disjoint from deployment tables.
 */
typedef struct {
    const xlink_management_snapshot_t* static_snapshot;
    xlink_management_candidate_t* candidates;
    xlink_management_verify_fn verify;
    xlink_management_validate_fn validate;
    xlink_management_store_fn store;
    void* context;
    uint64_t recovered_version;
    uint32_t candidate_max_age_us;
    size_t max_proof_size;
    uint8_t max_nodes;
    uint8_t max_endpoints;
    uint8_t max_rules;
    uint8_t candidate_count;
} xlink_management_config_t;

/** \brief Single-owner state. Zero-initialize before use. Time never
 * regresses. Remaining members are private to this component.
 */
typedef struct {
    const xlink_management_config_t* config;
    const xlink_management_snapshot_t* active;
    const void* staged_owner;
    uint64_t version;
    uint64_t now_us;
    bool calling;
    bool update_blocked;
} xlink_management_t;

/** \brief Trusted uncertainty interval in the rule's credential time domain. */
typedef xlink_time_interval_t xlink_management_time_t;

/** \brief A request assembled from verified local or wire facts. Scope is
 * fixed by the deployment, never accepted from a discovery announcement.
 */
typedef struct {
    xlink_management_key_t key;
    const xlink_management_time_t* credential_time;
    uint16_t payload_size;
    uint8_t protection;
    uint8_t scope;
} xlink_management_request_t;

/** \brief Validate and install static authority, then open the manager. */
xlink_status_t xlink_management_init(xlink_management_t* state,
                                     const xlink_management_config_t* config,
                                     uint64_t now_us);

/** \brief Authenticate and validate a proposed newer snapshot without
 * storing its watermark or publishing it. Install repeats these checks
 * against current evidence. Callbacks and inputs are borrowed to return.
 */
xlink_status_t xlink_management_check(
    xlink_management_t* state, const xlink_management_snapshot_t* candidate,
    const uint8_t* proof, size_t proof_size, uint64_t now_us);

/** \brief Authenticate, validate and publish a complete newer plan. On OK
 * retired receives the preceding managed plan or NULL. No API borrows it
 * beyond return. Keep shared tables through every installed plan using them.
 * A staged local transaction holds publication and returns BUSY here.
 * Failure preserves the active plan and retired output. Outputs are disjoint
 * from owner storage and all borrowed deployment tables.
 */
xlink_status_t xlink_management_install(
    xlink_management_t* state, const xlink_management_snapshot_t* candidate,
    const uint8_t* proof, size_t proof_size, uint64_t now_us,
    const xlink_management_snapshot_t** retired);

/** \brief Check the current policy before each externally observable
 * adoption, including previously queued work. Return only a version value
 * on OK so queued input never holds a borrowed rule or table pointer.
 */
xlink_status_t
xlink_management_authorize(xlink_management_t* state,
                           const xlink_management_request_t* request,
                           uint64_t now_us, uint64_t* version);

/** \brief Record or refresh one observation of a concrete node generation.
 * Lifetime is at most candidate_max_age_us. Full live storage returns BUSY.
 * Existing observations constrain no data-plane grants.
 */
xlink_status_t xlink_management_observe(xlink_management_t* state,
                                        const xlink_management_node_t* node,
                                        uint32_t capabilities,
                                        uint32_t lease_us, uint64_t now_us);

/** \brief Copy an unexpired observation from a fixed slot to caller storage.
 * Missing and expired entries report NOT_FOUND without changing the output.
 */
xlink_status_t xlink_management_candidate(xlink_management_t* state,
                                          uint8_t slot, uint64_t now_us,
                                          xlink_management_candidate_t* out);

/** \brief Shut admission and return the installed managed snapshot, if any.
 * The owner is responsible for draining product-owned pending work first.
 * During a staged local change, retire that operation before closing.
 */
xlink_status_t
xlink_management_close(xlink_management_t* state, uint64_t now_us,
                       const xlink_management_snapshot_t** retired);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_MANAGEMENT_SNAPSHOT_H */
