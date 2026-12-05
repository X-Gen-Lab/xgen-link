/**
 * \file            admission.h
 * \brief           Authenticated admission with fresh authorization at adoption
 * \author          X-Gen Lab
 */
#ifndef XLINK_ASSURANCE_ADMISSION_H
#define XLINK_ASSURANCE_ADMISSION_H

#include <xlink/management/snapshot.h>
#include <xlink/security/session.h>
#include <xlink/time/clock.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Product clock evidence for this owner step. local is the live
 * monotonic clock used for snapshot leases. local_error_us bounds its error
 * for comparison with the source clock. The optional credential interval is
 * in the separately admitted credential clock and belongs to the current call.
 */
typedef struct {
    xlink_time_stamp_t local;
    const xlink_management_time_t* credential_time;
    uint64_t local_error_us;
} xlink_assurance_observation_t;

/** \brief Adoption callback on the single owner. The record and its payload
 * expire upon return. BUSY publishes no effect. This callback is the last
 * adoption boundary, or the product must provide an equivalent later check.
 */
typedef xlink_status_t (*xlink_assurance_adopt_fn)(
    void* context, const xlink_canonical_record_t* record,
    uint64_t policy_version, uint64_t now_us);

/** \brief One separately admitted protected Flow. Configured IDs identify the
 * exact policy operation, Schema, path and selected static/managed authority.
 * lifetime_us > 0 requires an authenticated source stamp and live T3 mapping.
 * The receiver is already initialized with a trusted replay floor. The work
 * and queue regions are disjoint, and dedicated through close. At most one
 * verified payload is queued. Clock scope is fixed through this activation.
 * Close the assurance queue before rebinding the receiver, including a
 * restart with the same direction descriptor.
 */
typedef struct {
    xlink_security_rx_t* rx;
    xlink_management_t* management;
    xlink_time_clock_t* clock;
    xlink_assurance_adopt_fn adopt;
    void* adopt_context;
    uint8_t* work;
    uint8_t* queue;
    uint64_t lifetime_us;
    uint32_t local_domain;
    uint32_t local_epoch;
    uint32_t source_domain;
    uint16_t work_capacity;
    uint16_t queue_capacity;
    uint16_t schema;
    uint16_t operation;
    uint16_t path;
    uint8_t scope;
} xlink_assurance_config_t;

/** \brief Zero before init. Single-owner state. Members are private. */
typedef struct {
    const xlink_assurance_config_t* config;
    const xlink_security_direction_t* direction;
    xlink_canonical_record_t record;
    xlink_time_stamp_t source;
    uint64_t subject;
    uint64_t last_local_us;
    uint32_t association;
    uint8_t protection;
    bool pending;
    bool calling;
    bool clock_failed;
} xlink_assurance_t;

/** \brief Validate and open a dedicated assurance queue. */
xlink_status_t xlink_assurance_init(xlink_assurance_t* guard,
                                    const xlink_assurance_config_t* config);

/** \brief Authenticate, enforce current policy and copy one payload. The
 * sealed input is borrowed for the call and is disjoint from guard storage.
 * If the queue is busy no security operation starts. After authentication
 * and replay commit, policy or capacity rejection consumes that counter.
 */
xlink_status_t
xlink_assurance_ingress(xlink_assurance_t* guard, const uint8_t* sealed,
                        size_t size, const xlink_assurance_observation_t* now);

/** \brief Recheck the current snapshot, credential interval and source age,
 * then call the adopter. BUSY preserves the queue. All other dispositions
 * release and scrub it. Epoch mismatch or clock regression closes admission
 * until the product installs a new activation.
 */
xlink_status_t xlink_assurance_step(xlink_assurance_t* guard,
                                    const xlink_assurance_observation_t* now);

/** \brief Discard and scrub queued bytes. The product separately drains and
 * closes the cryptographic direction and its provider.
 */
xlink_status_t xlink_assurance_close(xlink_assurance_t* guard);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_ASSURANCE_ADMISSION_H */
