/**
 * \file            budget.c
 * \brief           Deadline-limited response-time analysis at frame boundaries
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/transport/budget.h>

xlink_status_t
xlink_transport_admit(const xlink_transport_demand_t* job,
                      const xlink_transport_bounds_t* bounds,
                      const xlink_transport_interference_t* higher,
                      size_t count, xlink_transport_response_t* result) {
    if (!job || !result || !job->frame_us || !job->frame_count ||
        !job->deadline_us || !job->period_us || (count && !higher) ||
        count > SIZE_MAX / sizeof(*higher)) {
        return XLINK_INVALID;
    }
    if (!bounds || job->deadline_us > job->period_us) {
        return XLINK_UNSUPPORTED;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!higher[i].cost_us || !higher[i].period_us || !higher[i].burst) {
            return XLINK_INVALID;
        }
    }
    if (bounds->other_us >= job->deadline_us) {
        return XLINK_TIMEOUT;
    }
    /* A strict end-to-end deadline provides both a per-frame cut-off and an
     * arithmetic bound for every sum, including on 16-bit targets. */
    uint32_t limit =
        (job->deadline_us - 1U - bounds->other_us) / job->frame_count;
    uint64_t blocking =
        (uint64_t)bounds->lower_frame_us * bounds->committed_frames;
    uint64_t base = blocking + bounds->carry_in_us + job->frame_us;
    if (base > limit) {
        return XLINK_TIMEOUT;
    }
    uint32_t response = (uint32_t)base;
    for (unsigned iteration = 0; iteration < 64; ++iteration) {
        uint32_t next = (uint32_t)base;
        for (size_t i = 0; i < count; ++i) {
            const xlink_transport_interference_t* h = &higher[i];
            uint64_t window = (uint64_t)response + h->jitter_us;
            uint64_t arrivals = (window - 1U) / h->period_us + h->burst;
            if (arrivals > (limit - next) / h->cost_us) {
                return XLINK_TIMEOUT;
            }
            next += (uint32_t)arrivals * h->cost_us;
        }
        if (next == response) {
            uint32_t channel = response * job->frame_count;
            uint32_t total = channel + bounds->other_us;
            *result = (xlink_transport_response_t){
                .blocking_us = (uint32_t)blocking,
                .channel_us = channel,
                .total_us = total,
                .slack_us = job->deadline_us - total};
            return XLINK_OK;
        }
        response = next;
    }
    return XLINK_EXHAUSTED;
}
