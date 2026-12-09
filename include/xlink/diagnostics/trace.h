/**
 * \file            trace.h
 * \brief           Bounded owner-local communication evidence and counters
 * \author          X-Gen Lab
 */
#ifndef XLINK_DIAGNOSTICS_TRACE_H
#define XLINK_DIAGNOSTICS_TRACE_H

#include <stddef.h>
#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Versioned little-endian exchange geometry independent of C ABI. */
#define XLINK_TRACE_FORMAT                1U
#define XLINK_TRACE_HEADER_BYTES          80U
#define XLINK_TRACE_RECORD_BYTES          72U
#define XLINK_TRACE_MANIFEST_DIGEST_BYTES 32U

/** \brief Distinct evidence sources. An observed frame, admitted copy and
 * actual application use are separate stages. Only the final user reports
 * adoption, after current authorization and freshness checks.
 */
typedef enum {
    XLINK_TRACE_OBSERVED = 1,
    XLINK_TRACE_ADMITTED,
    XLINK_TRACE_RECEIVED,
    XLINK_TRACE_ADOPTED,
    XLINK_TRACE_COMPLETED,
    XLINK_TRACE_EXPIRED,
    XLINK_TRACE_DROPPED,
    XLINK_TRACE_STATE
} xlink_trace_stage_t;

/** \brief Producer clock and activation identity shared by a trace export. */
typedef struct {
    uint64_t generation;
    uint16_t domain;
    uint16_t node;
    uint16_t clock_domain;
} xlink_trace_origin_t;

/** \brief Known endpoint identity or an all-zero unknown address. */
typedef struct {
    uint64_t generation;
    uint16_t domain;
    uint16_t node;
    uint16_t endpoint;
} xlink_trace_address_t;

/** \brief Record metadata only. timestamp_us uses the producer clock.
 * serial is SAMPLE sequence or record Message ID. correlation is the
 * transaction, acknowledged Message ID or Stream identity when available.
 * Flow and addresses can be unknown for observations, drops and state
 * events. Use link_id and link_generation zero for local work. detail holds
 * a documented event code or numeric counter, never application data.
 */
typedef struct {
    uint64_t timestamp_us;
    uint64_t link_generation;
    uint64_t serial;
    uint64_t correlation;
    xlink_trace_address_t source;
    xlink_trace_address_t target;
    uint32_t flow_id;
    uint32_t detail;
    uint16_t link_id;
    uint8_t stage;
    uint8_t kind;
} xlink_trace_event_t;

/** \brief Capture counters saturate, and high_water records queue depth. */
typedef struct {
    uint64_t captured;
    uint64_t dropped;
    uint16_t high_water;
    uint16_t pending;
} xlink_trace_metrics_t;

/** \brief Caller-owned zero-initialized ring. The communication owner alone
 * writes and drains it. Interrupt producers only wake that owner. The memory
 * budget is sizeof(xlink_trace_t) plus capacity times sizeof(event).
 * Members are private.
 */
typedef struct {
    xlink_trace_event_t* storage;
    xlink_trace_origin_t origin;
    xlink_trace_metrics_t metrics;
    uint64_t last_us;
    uint16_t capacity;
    uint16_t head;
} xlink_trace_t;

/** \brief Bind caller storage and a single producer clock/activation.
 * Storage is disjoint from the ring and valid through deinitialization.
 */
xlink_status_t xlink_trace_init(xlink_trace_t* trace,
                                xlink_trace_event_t* storage, uint16_t capacity,
                                const xlink_trace_origin_t* origin);

/** \brief Store a copy in constant work. NO_SPACE counts the dropped newest
 * event and preserves pending data. Recording never waits on a consumer.
 * Timestamp regressions and invalid evidence fields are rejected.
 */
xlink_status_t xlink_trace_emit(xlink_trace_t* trace,
                                const xlink_trace_event_t* event);

/** \brief Copy the oldest event out then reuse its slot. Empty preserves out.
 * The output is disjoint from the ring and its storage.
 */
xlink_status_t xlink_trace_read(xlink_trace_t* trace, xlink_trace_event_t* out);

/** \brief Snapshot diagnostic counters without draining pending evidence. */
xlink_status_t xlink_trace_metrics(const xlink_trace_t* trace,
                                   xlink_trace_metrics_t* out);

/** \brief Encode export header tied to the exact deployment manifest digest.
 * Capture a header and drain exactly count records in order from the same
 * owner turn, or stage their copies in separate caller storage. Output is
 * disjoint from all referenced input and unchanged on failure.
 */
xlink_status_t xlink_trace_encode_header(
    const xlink_trace_t* trace,
    const uint8_t manifest_sha256[XLINK_TRACE_MANIFEST_DIGEST_BYTES],
    uint16_t count, uint8_t* out, size_t capacity);

/** \brief Encode one validated event for the versioned export. Output is
 * disjoint and unchanged on failure. No field depends on native padding.
 */
xlink_status_t xlink_trace_encode_event(const xlink_trace_event_t* event,
                                        uint8_t* out, size_t capacity);

/** \brief Retire empty storage. BUSY preserves pending records for export. */
xlink_status_t xlink_trace_deinit(xlink_trace_t* trace);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_DIAGNOSTICS_TRACE_H */
