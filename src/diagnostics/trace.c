/**
 * \file            trace.c
 * \brief           Nonblocking trace capture and versioned evidence encoding
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/diagnostics/trace.h>

#include <stdbool.h>
#include <string.h>

static bool known(const xlink_trace_address_t* address) {
    return address->generation && address->domain && address->node &&
           address->endpoint;
}

static bool unknown(const xlink_trace_address_t* address) {
    return !address->generation && !address->domain && !address->node &&
           !address->endpoint;
}

static bool valid(const xlink_trace_event_t* event) {
    if (!event || event->stage < XLINK_TRACE_OBSERVED ||
        event->stage > XLINK_TRACE_STATE ||
        (!!event->link_id != !!event->link_generation)) {
        return false;
    }
    bool source = known(&event->source);
    bool target = known(&event->target);
    if ((!source && !unknown(&event->source)) ||
        (!target && !unknown(&event->target))) {
        return false;
    }
    return event->stage == XLINK_TRACE_OBSERVED ||
           event->stage >= XLINK_TRACE_DROPPED ||
           (event->flow_id && event->kind && source && target);
}

static void increment(uint64_t* count) {
    if (*count != UINT64_MAX) {
        ++*count;
    }
}

xlink_status_t xlink_trace_init(xlink_trace_t* trace,
                                xlink_trace_event_t* storage, uint16_t capacity,
                                const xlink_trace_origin_t* origin) {
    if (!trace || !storage || !origin || !capacity || !origin->generation ||
        !origin->domain || !origin->node || !origin->clock_domain ||
        sizeof(*storage) > SIZE_MAX / capacity) {
        return XLINK_INVALID;
    }
    if (trace->storage) {
        return XLINK_BUSY;
    }
    uintptr_t start = (uintptr_t)storage;
    uintptr_t self = (uintptr_t)trace;
    size_t bytes = capacity * sizeof(*storage);
    if (bytes - 1U > UINTPTR_MAX - start ||
        (start <= self ? self - start < bytes
                       : start - self < sizeof(*trace))) {
        return XLINK_INVALID;
    }
    *trace = (xlink_trace_t){
        .storage = storage, .origin = *origin, .capacity = capacity};
    return XLINK_OK;
}

xlink_status_t xlink_trace_emit(xlink_trace_t* trace,
                                const xlink_trace_event_t* event) {
    if (!trace || !trace->storage || !valid(event) ||
        event->timestamp_us < trace->last_us) {
        return XLINK_INVALID;
    }
    trace->last_us = event->timestamp_us;
    if (trace->metrics.pending == trace->capacity) {
        increment(&trace->metrics.dropped);
        return XLINK_NO_SPACE;
    }
    size_t tail = (size_t)trace->head + trace->metrics.pending;
    if (tail >= trace->capacity) {
        tail -= trace->capacity;
    }
    trace->storage[tail] = *event;
    ++trace->metrics.pending;
    if (trace->metrics.high_water < trace->metrics.pending) {
        trace->metrics.high_water = trace->metrics.pending;
    }
    increment(&trace->metrics.captured);
    return XLINK_OK;
}

xlink_status_t xlink_trace_read(xlink_trace_t* trace,
                                xlink_trace_event_t* out) {
    if (!trace || !trace->storage || !out) {
        return XLINK_INVALID;
    }
    if (!trace->metrics.pending) {
        return XLINK_NOT_FOUND;
    }
    *out = trace->storage[trace->head];
    ++trace->head;
    if (trace->head == trace->capacity) {
        trace->head = 0;
    }
    --trace->metrics.pending;
    return XLINK_OK;
}

xlink_status_t xlink_trace_metrics(const xlink_trace_t* trace,
                                   xlink_trace_metrics_t* out) {
    if (!trace || !trace->storage || !out) {
        return XLINK_INVALID;
    }
    *out = trace->metrics;
    return XLINK_OK;
}

static void put(uint8_t* out, uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) {
        out[i] = (uint8_t)value;
        value >>= 8;
    }
}

xlink_status_t xlink_trace_encode_header(
    const xlink_trace_t* trace,
    const uint8_t digest[XLINK_TRACE_MANIFEST_DIGEST_BYTES], uint16_t count,
    uint8_t* out, size_t capacity) {
    if (!trace || !trace->storage || !out || !digest ||
        count > trace->metrics.pending) {
        return XLINK_INVALID;
    }
    if (capacity < XLINK_TRACE_HEADER_BYTES) {
        return XLINK_NO_SPACE;
    }
    memcpy(out, "XLTR", 4U);
    out[4] = XLINK_TRACE_FORMAT;
    out[5] = XLINK_TRACE_HEADER_BYTES;
    put(out + 6, XLINK_TRACE_RECORD_BYTES, 2U);
    memcpy(out + 8, digest, XLINK_TRACE_MANIFEST_DIGEST_BYTES);
    put(out + 40, trace->origin.generation, 8U);
    put(out + 48, trace->origin.domain, 2U);
    put(out + 50, trace->origin.node, 2U);
    put(out + 52, trace->origin.clock_domain, 2U);
    put(out + 54, 0U, 2U);
    put(out + 56, trace->metrics.captured, 8U);
    put(out + 64, trace->metrics.dropped, 8U);
    put(out + 72, trace->metrics.high_water, 2U);
    put(out + 74, trace->metrics.pending, 2U);
    put(out + 76, count, 4U);
    return XLINK_OK;
}

xlink_status_t xlink_trace_encode_event(const xlink_trace_event_t* event,
                                        uint8_t* out, size_t capacity) {
    if (!out || !valid(event)) {
        return XLINK_INVALID;
    }
    if (capacity < XLINK_TRACE_RECORD_BYTES) {
        return XLINK_NO_SPACE;
    }
    put(out, event->timestamp_us, 8U);
    put(out + 8, event->link_generation, 8U);
    put(out + 16, event->serial, 8U);
    put(out + 24, event->correlation, 8U);
    put(out + 32, event->source.generation, 8U);
    put(out + 40, event->target.generation, 8U);
    put(out + 48, event->flow_id, 4U);
    put(out + 52, event->detail, 4U);
    put(out + 56, event->source.domain, 2U);
    put(out + 58, event->source.node, 2U);
    put(out + 60, event->source.endpoint, 2U);
    put(out + 62, event->target.domain, 2U);
    put(out + 64, event->target.node, 2U);
    put(out + 66, event->target.endpoint, 2U);
    put(out + 68, event->link_id, 2U);
    out[70] = event->stage;
    out[71] = event->kind;
    return XLINK_OK;
}

xlink_status_t xlink_trace_deinit(xlink_trace_t* trace) {
    if (!trace || !trace->storage) {
        return XLINK_INVALID;
    }
    if (trace->metrics.pending) {
        return XLINK_BUSY;
    }
    *trace = (xlink_trace_t){0};
    return XLINK_OK;
}
