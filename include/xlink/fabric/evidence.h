/**
 * \file            evidence.h
 * \brief           Bounded cross-device trace and acquisition identity
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_FABRIC_EVIDENCE_H
#define XLINK_FABRIC_EVIDENCE_H

#include <xlink/diagnostics/trace.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Versioned little-endian export of metadata only. */
#define XLINK_FABRIC_EVIDENCE_FORMAT       1U
#define XLINK_FABRIC_EVIDENCE_HEADER_BYTES 140U
#define XLINK_FABRIC_EVIDENCE_RECORD_BYTES 112U

/** \brief Stage authority provisioned to the owner by its product. */
typedef enum {
    XLINK_FABRIC_EVIDENCE_DRIVER = 1,
    XLINK_FABRIC_EVIDENCE_RUNTIME,
    XLINK_FABRIC_EVIDENCE_APPLICATION
} xlink_fabric_evidence_role_t;

/** \brief Additional stages usable in xlink_trace_event_t::stage.
 * SUBMITTED requires the driver to have accepted the work. DRIVER_COMPLETED
 * requires a matching driver completion. Both stages name a link. For
 * RESOURCE_PEAK, detail identifies the producer-local pool, serial is the
 * measured high-water value and correlation is its capacity in the same
 * units. Set the other identity fields, except timestamp and stage, to zero.
 * FAULTED uses detail for a nonzero, product-defined fault code.
 */
typedef enum {
    XLINK_FABRIC_EVIDENCE_SUBMITTED = XLINK_TRACE_STATE + 1,
    XLINK_FABRIC_EVIDENCE_DRIVER_COMPLETED,
    XLINK_FABRIC_EVIDENCE_RESOURCE_PEAK,
    XLINK_FABRIC_EVIDENCE_FAULTED
} xlink_fabric_evidence_stage_t;

/** \brief One event in an acquisition stream. All fields are nonzero;
 * a fully zero value represents no observed predecessor.
 */
typedef struct {
    uint64_t boot_incarnation;
    uint64_t domain_generation;
    uint64_t sequence;
    uint32_t producer;
} xlink_fabric_evidence_id_t;

/** \brief Product-issued identity of a distinct evidence producer. A
 * producer ID remains stable across boots. A fresh boot or domain generation
 * is required before restarting that stream's sequence counter. The digests
 * identify the exact deployment manifest and firmware bytes. Trusted
 * acquisition verifies the producer against these declared bindings.
 */
typedef struct {
    xlink_trace_origin_t origin;
    uint64_t boot_incarnation;
    uint64_t domain_generation;
    uint32_t id;
    xlink_fabric_evidence_role_t role;
    uint8_t manifest_sha256[XLINK_TRACE_MANIFEST_DIGEST_BYTES];
    uint8_t firmware_sha256[XLINK_TRACE_MANIFEST_DIGEST_BYTES];
} xlink_fabric_evidence_producer_t;

/** \brief One caller-supplied sidecar slot per trace record. Fields private. */
typedef struct {
    xlink_fabric_evidence_id_t predecessor;
    uint64_t sequence;
    uint8_t stage;
} xlink_fabric_evidence_annotation_t;

/** \brief Owner-local collector. Zero-initialize before use. The owner
 * serializes emit, encode, read and teardown. IRQs may wake this owner.
 * The ring and annotations use caller-owned diagnostic storage, separate
 * from application work. Fields are private.
 */
typedef struct {
    xlink_trace_t trace;
    xlink_fabric_evidence_producer_t producer;
    xlink_fabric_evidence_annotation_t* annotations;
    uint64_t last_sequence;
    uint16_t capacity;
    uint16_t head;
} xlink_fabric_evidence_t;

/** \brief Copy producer identity and attach disjoint arrays of capacity
 * elements each. Keep both arrays live until successful deinit. BUSY leaves
 * an existing collector intact. Initialization uses the supplied storage.
 */
xlink_status_t xlink_fabric_evidence_init(
    xlink_fabric_evidence_t* evidence, xlink_trace_event_t* records,
    xlink_fabric_evidence_annotation_t* annotations, uint16_t capacity,
    const xlink_fabric_evidence_producer_t* producer);

/** \brief Capture one record on the producer's monotonic microsecond clock.
 * NULL predecessor or an all-zero identity means no explicit causal edge.
 * A nonzero predecessor names the same operation as this observation.
 * Only the target application producer may report ADOPTED or COMPLETED,
 * after actual use or business completion respectively. Other stages report
 * evidence at their own boundary. A full ring returns NO_SPACE and counts
 * the lost attempt. Inputs are borrowed through return;
 * the optional disjoint ID output changes only on success.
 */
xlink_status_t
xlink_fabric_evidence_emit(xlink_fabric_evidence_t* evidence,
                           const xlink_trace_event_t* event,
                           const xlink_fabric_evidence_id_t* predecessor,
                           xlink_fabric_evidence_id_t* id);

/** \brief Encode a header for count records, then read exactly count items
 * without interleaving another read or emit. Output must be disjoint from
 * the collector and its storage and is unchanged on error. All counters
 * are cumulative across exports from this producer activation.
 */
xlink_status_t
xlink_fabric_evidence_encode_header(const xlink_fabric_evidence_t* evidence,
                                    uint16_t count, uint8_t* out,
                                    size_t capacity);

/** \brief Encode and consume the oldest record. Output must be disjoint from
 * the collector and both arrays. Empty or short output consumes nothing.
 */
xlink_status_t xlink_fabric_evidence_read(xlink_fabric_evidence_t* evidence,
                                          uint8_t* out, size_t capacity);

/** \brief Retire empty storage. BUSY leaves all pending evidence intact. */
xlink_status_t xlink_fabric_evidence_deinit(xlink_fabric_evidence_t* evidence);

#ifdef __cplusplus
}
#endif

#endif /* XLINK_FABRIC_EVIDENCE_H */
