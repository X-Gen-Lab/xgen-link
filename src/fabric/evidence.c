/**
 * \file            evidence.c
 * \brief           Owner-local Fabric capture over the bounded trace ring
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/fabric/evidence.h>

#include <stdbool.h>
#include <string.h>

_Static_assert(XLINK_TRACE_FORMAT == 1U && XLINK_TRACE_RECORD_BYTES == 72U,
               "Fabric format 1 includes the SDK trace format 1 record");

static bool overlaps(const void* a, size_t a_size, const void* b,
                     size_t b_size) {
    uintptr_t first = (uintptr_t)a;
    uintptr_t second = (uintptr_t)b;
    return a_size - 1U > UINTPTR_MAX - first ||
           b_size - 1U > UINTPTR_MAX - second ||
           (first <= second ? second - first < a_size
                            : first - second < b_size);
}

static bool bound_digest(const uint8_t* digest) {
    uint8_t bits = 0U;
    for (size_t i = 0; i < XLINK_TRACE_MANIFEST_DIGEST_BYTES; ++i) {
        bits |= digest[i];
    }
    return bits != 0U;
}

xlink_status_t xlink_fabric_evidence_init(
    xlink_fabric_evidence_t* evidence, xlink_trace_event_t* records,
    xlink_fabric_evidence_annotation_t* annotations, uint16_t capacity,
    const xlink_fabric_evidence_producer_t* producer) {
    if (!evidence || !records || !annotations || !capacity || !producer ||
        !producer->id || !producer->boot_incarnation ||
        !producer->domain_generation ||
        producer->role < XLINK_FABRIC_EVIDENCE_DRIVER ||
        producer->role > XLINK_FABRIC_EVIDENCE_APPLICATION ||
        !bound_digest(producer->manifest_sha256) ||
        !bound_digest(producer->firmware_sha256) ||
        sizeof(*records) > SIZE_MAX / capacity ||
        sizeof(*annotations) > SIZE_MAX / capacity) {
        return XLINK_INVALID;
    }
    if (evidence->annotations) {
        return XLINK_BUSY;
    }
    size_t record_bytes = sizeof(*records) * capacity;
    size_t annotation_bytes = sizeof(*annotations) * capacity;
    if (overlaps(evidence, sizeof(*evidence), records, record_bytes) ||
        overlaps(evidence, sizeof(*evidence), annotations, annotation_bytes) ||
        overlaps(records, record_bytes, annotations, annotation_bytes)) {
        return XLINK_INVALID;
    }
    xlink_status_t status = xlink_trace_init(&evidence->trace, records,
                                             capacity, &producer->origin);
    if (status != XLINK_OK) {
        return status;
    }
    evidence->producer = *producer;
    evidence->annotations = annotations;
    evidence->capacity = capacity;
    evidence->last_sequence = 0U;
    evidence->head = 0U;
    return XLINK_OK;
}

static bool authorized(const xlink_fabric_evidence_producer_t* producer,
                       const xlink_trace_event_t* event) {
    switch (event->stage) {
        case XLINK_TRACE_OBSERVED:
        case XLINK_FABRIC_EVIDENCE_SUBMITTED:
        case XLINK_FABRIC_EVIDENCE_DRIVER_COMPLETED:
            return producer->role == XLINK_FABRIC_EVIDENCE_DRIVER;
        case XLINK_TRACE_ADMITTED:
        case XLINK_TRACE_RECEIVED:
            return producer->role == XLINK_FABRIC_EVIDENCE_RUNTIME;
        case XLINK_TRACE_ADOPTED:
        case XLINK_TRACE_COMPLETED:
            return producer->role == XLINK_FABRIC_EVIDENCE_APPLICATION &&
                   event->target.domain == producer->origin.domain &&
                   event->target.node == producer->origin.node &&
                   event->target.generation == producer->origin.generation;
        default:
            return true;
    }
}

static bool valid_predecessor(const xlink_fabric_evidence_id_t* id,
                              const xlink_fabric_evidence_id_t* current) {
    if (!id->producer) {
        return !id->boot_incarnation && !id->domain_generation && !id->sequence;
    }
    if (!id->boot_incarnation || !id->domain_generation || !id->sequence) {
        return false;
    }
    bool same_producer = id->producer == current->producer &&
                         id->boot_incarnation == current->boot_incarnation &&
                         id->domain_generation == current->domain_generation;
    return !same_producer || id->sequence < current->sequence;
}

static bool unknown(const xlink_trace_address_t* address) {
    return !address->generation && !address->domain && !address->node &&
           !address->endpoint;
}

xlink_status_t
xlink_fabric_evidence_emit(xlink_fabric_evidence_t* evidence,
                           const xlink_trace_event_t* event,
                           const xlink_fabric_evidence_id_t* predecessor,
                           xlink_fabric_evidence_id_t* id) {
    if (!evidence || !evidence->annotations || !event ||
        event->stage < XLINK_TRACE_OBSERVED ||
        event->stage > XLINK_FABRIC_EVIDENCE_FAULTED) {
        return XLINK_INVALID;
    }
    if (!authorized(&evidence->producer, event)) {
        return XLINK_DENIED;
    }
    if (evidence->last_sequence == UINT64_MAX) {
        return XLINK_EXHAUSTED;
    }
    xlink_fabric_evidence_id_t current = {
        .producer = evidence->producer.id,
        .boot_incarnation = evidence->producer.boot_incarnation,
        .domain_generation = evidence->producer.domain_generation,
        .sequence = evidence->last_sequence + 1U};
    xlink_fabric_evidence_annotation_t annotation = {
        .sequence = current.sequence, .stage = event->stage};
    if (predecessor) {
        if (!valid_predecessor(predecessor, &current)) {
            return XLINK_INVALID;
        }
        annotation.predecessor = *predecessor;
    }

    /* Reuse the existing ring's record checks and storage. The sidecar
     * restores the more precise stage when the event is exported. */
    xlink_trace_event_t stored = *event;
    if (event->stage == XLINK_FABRIC_EVIDENCE_RESOURCE_PEAK) {
        if (!event->detail || !event->correlation ||
            event->serial > event->correlation || event->flow_id ||
            event->kind || event->link_id || event->link_generation ||
            !unknown(&event->source) || !unknown(&event->target) ||
            annotation.predecessor.producer) {
            return XLINK_INVALID;
        }
        stored.stage = XLINK_TRACE_STATE;
    } else if (event->stage == XLINK_FABRIC_EVIDENCE_FAULTED) {
        if (!event->detail) {
            return XLINK_INVALID;
        }
        stored.stage = XLINK_TRACE_STATE;
    } else if (event->stage >= XLINK_FABRIC_EVIDENCE_SUBMITTED) {
        if (!event->link_id) {
            return XLINK_INVALID;
        }
        stored.stage = XLINK_TRACE_ADMITTED;
    }

    xlink_trace_metrics_t metrics;
    (void)xlink_trace_metrics(&evidence->trace, &metrics);
    xlink_status_t status = xlink_trace_emit(&evidence->trace, &stored);
    if (status == XLINK_OK || status == XLINK_NO_SPACE) {
        evidence->last_sequence = current.sequence;
    }
    if (status == XLINK_OK) {
        size_t tail = (size_t)evidence->head + metrics.pending;
        if (tail >= evidence->capacity) {
            tail -= evidence->capacity;
        }
        evidence->annotations[tail] = annotation;
        if (id) {
            *id = current;
        }
    }
    return status;
}

/* Widths are fixed by the exchange format and independent of native ABI. */
static void put(uint8_t* out, uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) {
        out[i] = (uint8_t)value;
        value >>= 8;
    }
}

xlink_status_t
xlink_fabric_evidence_encode_header(const xlink_fabric_evidence_t* evidence,
                                    uint16_t count, uint8_t* out,
                                    size_t capacity) {
    if (!evidence || !evidence->annotations || !out) {
        return XLINK_INVALID;
    }
    xlink_trace_metrics_t metrics;
    (void)xlink_trace_metrics(&evidence->trace, &metrics);
    if (count > metrics.pending) {
        return XLINK_INVALID;
    }
    if (capacity < XLINK_FABRIC_EVIDENCE_HEADER_BYTES) {
        return XLINK_NO_SPACE;
    }
    const xlink_fabric_evidence_producer_t* producer = &evidence->producer;
    memcpy(out, "XLFX", 4U);
    out[4] = XLINK_FABRIC_EVIDENCE_FORMAT;
    out[5] = XLINK_FABRIC_EVIDENCE_HEADER_BYTES;
    put(out + 6, XLINK_FABRIC_EVIDENCE_RECORD_BYTES, 2U);
    memcpy(out + 8, producer->manifest_sha256,
           XLINK_TRACE_MANIFEST_DIGEST_BYTES);
    memcpy(out + 40, producer->firmware_sha256,
           XLINK_TRACE_MANIFEST_DIGEST_BYTES);
    put(out + 72, producer->boot_incarnation, 8U);
    put(out + 80, producer->domain_generation, 8U);
    put(out + 88, producer->origin.generation, 8U);
    put(out + 96, producer->id, 4U);
    put(out + 100, producer->origin.domain, 2U);
    put(out + 102, producer->origin.node, 2U);
    put(out + 104, producer->origin.clock_domain, 2U);
    out[106] = (uint8_t)producer->role;
    out[107] = 0U;
    put(out + 108, metrics.captured, 8U);
    put(out + 116, metrics.dropped, 8U);
    put(out + 124, evidence->last_sequence, 8U);
    put(out + 132, metrics.high_water, 2U);
    put(out + 134, metrics.pending, 2U);
    put(out + 136, count, 2U);
    put(out + 138, evidence->capacity, 2U);
    return XLINK_OK;
}

xlink_status_t xlink_fabric_evidence_read(xlink_fabric_evidence_t* evidence,
                                          uint8_t* out, size_t capacity) {
    if (!evidence || !evidence->annotations || !out) {
        return XLINK_INVALID;
    }
    if (capacity < XLINK_FABRIC_EVIDENCE_RECORD_BYTES) {
        return XLINK_NO_SPACE;
    }
    xlink_trace_event_t event;
    xlink_status_t status = xlink_trace_read(&evidence->trace, &event);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_fabric_evidence_annotation_t* annotation =
        &evidence->annotations[evidence->head];
    status = xlink_trace_encode_event(&event, out, capacity);
    if (status != XLINK_OK) {
        return status;
    }
    out[XLINK_TRACE_RECORD_BYTES - 2U] = annotation->stage;
    put(out + 72, annotation->sequence, 8U);
    put(out + 80, annotation->predecessor.producer, 4U);
    put(out + 84, 0U, 4U);
    put(out + 88, annotation->predecessor.boot_incarnation, 8U);
    put(out + 96, annotation->predecessor.domain_generation, 8U);
    put(out + 104, annotation->predecessor.sequence, 8U);
    if (++evidence->head == evidence->capacity) {
        evidence->head = 0U;
    }
    return XLINK_OK;
}

xlink_status_t xlink_fabric_evidence_deinit(xlink_fabric_evidence_t* evidence) {
    if (!evidence || !evidence->annotations) {
        return XLINK_INVALID;
    }
    xlink_status_t status = xlink_trace_deinit(&evidence->trace);
    if (status == XLINK_OK) {
        *evidence = (xlink_fabric_evidence_t){0};
    }
    return status;
}
