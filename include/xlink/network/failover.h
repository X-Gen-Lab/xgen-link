/**
 * \file            failover.h
 * \brief           Lease-based admission and retirement of a router link
 * \author          X-Gen Lab
 */
#ifndef XLINK_NETWORK_FAILOVER_H
#define XLINK_NETWORK_FAILOVER_H

#include <xlink/network/router.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Each candidate traverses preparation and admission before it can
 * carry application work. Failure closes new work before driver retirement.
 */
typedef enum {
    XLINK_PATH_UNAVAILABLE,
    XLINK_PATH_PROBING,
    XLINK_PATH_ADMITTED,
    XLINK_PATH_ACTIVE,
    XLINK_PATH_DEGRADED,
    XLINK_PATH_DRAINING
} xlink_path_phase_t;

/** \brief Generation-bound observation and finite service claim. All times
 * are owner-monotonic microseconds. max_record covers the complete envelope.
 * The verifier maps observation_id to current clock, trust, path bounds,
 * resource reservations and positively isolated provider evidence.
 */
typedef struct {
    uint64_t generation;
    uint64_t observation_id;
    uint64_t observed_us;
    uint64_t expires_us;
    uint32_t service_us;
    uint16_t max_record;
} xlink_path_evidence_t;

/** \brief Check the candidate for all enabled flows using the link, including
 * reverse feedback and trust requirements. Rechecked immediately before
 * activation. Evidence and router declaration are borrowed to return.
 */
typedef xlink_status_t (*xlink_path_verify_fn)(
    void* context, const xlink_router_config_t* router, uint8_t link,
    const xlink_path_evidence_t* evidence, uint64_t now_us);

/** \brief Fence the named provider generation. BUSY retains it for another
 * step. OK proves no later access or events can reach a subsequent binding.
 * Other failures keep the generation fenced in software and retryable.
 */
typedef xlink_status_t (*xlink_path_drain_fn)(void* context, uint8_t link,
                                              uint64_t generation,
                                              uint64_t now_us);

/** \brief Static operations and initial router link ownership. The router
 * must already be initialized. The owner changes this link only via this
 * controller while it is configured and keeps the provider alive through
 * the last successful drain. Callbacks run synchronously without reentry.
 */
typedef struct {
    xlink_router_t* router;
    xlink_path_verify_fn verify;
    xlink_path_drain_fn drain;
    void* context;
    uint32_t max_observation_age_us;
    uint8_t link;
} xlink_path_config_t;

/** \brief Zero-initialize before use. One owner serializes router and path
 * operations. The phase and remaining state are private.
 */
typedef struct {
    const xlink_path_config_t* config;
    const xlink_router_config_t* declaration;
    xlink_path_evidence_t evidence;
    uint64_t generation;
    uint64_t now_us;
    xlink_path_phase_t phase;
    bool calling;
} xlink_path_t;

/** \brief Attach to an initialized router link in its present state. */
xlink_status_t xlink_path_init(xlink_path_t* path,
                               const xlink_path_config_t* config,
                               uint64_t now_us);

/** \brief Name a strictly newer isolated candidate before probing. The
 * product opens only its probe endpoint until application admission.
 */
xlink_status_t xlink_path_probe(xlink_path_t* path, uint64_t generation,
                                uint64_t now_us);

/** \brief Save and authenticate a finite observation for this candidate.
 * Successful admission publishes no data-plane availability yet.
 */
xlink_status_t xlink_path_admit(xlink_path_t* path,
                                const xlink_path_evidence_t* evidence,
                                uint64_t now_us);

/** \brief Revalidate and open the admitted link. Existing copies keep their
 * original generation, deadline, route and record identity.
 */
xlink_status_t xlink_path_activate(xlink_path_t* path, uint64_t now_us);

/** \brief Close the named generation on fault. Late events from a previous
 * generation cannot close a new active carrier. No queued copy moves paths.
 */
xlink_status_t xlink_path_fail(xlink_path_t* path, uint64_t generation,
                               uint64_t now_us);

/** \brief Advance expiration or provider retirement by one owner operation.
 * BUSY requires another service opportunity. A provider error retains the
 * drain state. The router enforces expired leases independently of polling.
 */
xlink_status_t xlink_path_step(xlink_path_t* path, uint64_t now_us);

/** \brief Return phase, generation and next local lease wakeup if available.
 * An absent timer yields UINT64_MAX. A draining carrier needs a driver wake.
 */
xlink_status_t xlink_path_state(const xlink_path_t* path,
                                xlink_path_phase_t* phase, uint64_t* generation,
                                uint64_t* wake_us);

/** \brief Detach an unavailable controller after all provider accesses end.
 * Keep the router's generation watermark while reusing controller storage.
 */
xlink_status_t xlink_path_deinit(xlink_path_t* path);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_NETWORK_FAILOVER_H */
