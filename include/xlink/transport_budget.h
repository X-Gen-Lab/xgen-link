/**
 * \file            transport_budget.h
 * \brief           Conditional admission of a fixed-priority single-hop flow
 * \author          X-Gen Lab
 */
#ifndef XLINK_TRANSPORT_BUDGET_H
#define XLINK_TRANSPORT_BUDGET_H

#include <stddef.h>
#include <stdint.h>
#include <xlink/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief One shaped higher-priority input with a bounded initial burst.
 * cost_us covers all service for one arrival. Jitter excludes carry-in work
 * already charged to the queue. Durations and periods are in microseconds.
 */
typedef struct {
    uint32_t cost_us;
    uint32_t period_us;
    uint32_t jitter_us;
    uint16_t burst;
} xlink_transport_interference_t;

/** \brief Maximum per-frame service cost and number of arbitration points of
 * one record. deadline_us is measured from source release to final adoption.
 * Use the tighter limit if a certified source-age contract has the same
 * origin. This analysis applies to one outstanding job with deadline <= period.
 */
typedef struct {
    uint32_t frame_us;
    uint32_t period_us;
    uint32_t deadline_us;
    uint16_t frame_count;
} xlink_transport_demand_t;

/** \brief Deployment evidence for the selected interface and operating load.
 * committed_frames includes a frame on the wire and any lower-priority FIFO
 * entries the driver cannot overtake. lower_frame_us is the longest such
 * frame. carry_in_us bounds pre-existing equal/higher work outside the
 * arrival envelope at each arbitration. other_us bounds all nonoverlapping
 * source, supply, destination and adoption costs across the whole record.
 * Include bounded retries, jitter and errors at the applicable boundary.
 * Passing a null bounds pointer explicitly represents missing evidence.
 */
typedef struct {
    uint32_t lower_frame_us;
    uint32_t carry_in_us;
    uint32_t other_us;
    uint16_t committed_frames;
} xlink_transport_bounds_t;

/** \brief Lower-priority blocking per arbitration, whole-record channel time,
 * source-to-adoption bound and remaining deadline margin, all in microseconds.
 */
typedef struct {
    uint32_t blocking_us;
    uint32_t channel_us;
    uint32_t total_us;
    uint32_t slack_us;
} xlink_transport_response_t;

/** \brief Certify a strict deadline under caller-proven finite assumptions.
 * Every frame may encounter blocking, carry-in and higher-priority arrivals
 * again. Zero-depth FIFO is a known boundary. Missing evidence or D > T
 * returns UNSUPPORTED. TIMEOUT means the bound reaches the deadline.
 * EXHAUSTED means 64 iterations could not certify convergence.
 * Success alone publishes a result. Recheck when path, load, driver policy
 * or clock evidence changes. This planning call uses no heap or device clock.
 */
xlink_status_t
xlink_transport_admit(const xlink_transport_demand_t* job,
                      const xlink_transport_bounds_t* bounds,
                      const xlink_transport_interference_t* higher,
                      size_t count, xlink_transport_response_t* result);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_TRANSPORT_BUDGET_H */
