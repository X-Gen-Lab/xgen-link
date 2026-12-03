/**
 * \file            clock.h
 * \brief           Bounded monotonic time and cross-clock evidence
 * \author          X-Gen Lab
 */
#ifndef XLINK_TIME_CLOCK_H
#define XLINK_TIME_CLOCK_H

#include <stdbool.h>
#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Monotonic microseconds in a nonzero clock domain and epoch. */
typedef struct {
    uint64_t reading_us;
    uint32_t domain;
    uint32_t epoch;
} xlink_time_stamp_t;

/** \brief Inclusive uncertainty bounds, in microseconds. */
typedef struct {
    uint64_t lower_us;
    uint64_t upper_us;
} xlink_time_interval_t;

/** \brief Independently established one-way delay bounds in microseconds. */
typedef struct {
    uint64_t forward_min_us;
    uint64_t forward_max_us;
    uint64_t reverse_min_us;
    uint64_t reverse_max_us;
} xlink_time_delays_t;

/** \brief Four trusted stamps of a single request/response exchange.
 * t1/t4 belong to the source, t2/t3 to the destination. pair_error_us bounds
 * stamp errors and relative clock change during the exchange. Use delays
 * only with independently qualified per-direction bounds. NULL derives
 * a wider interval from round-trip causality. valid_us gives an exclusive
 * horizon after both anchors. relative_ppm is at most 1,000,000.
 */
typedef struct {
    xlink_time_stamp_t t1;
    xlink_time_stamp_t t2;
    xlink_time_stamp_t t3;
    xlink_time_stamp_t t4;
    const xlink_time_delays_t* delays;
    uint64_t valid_us;
    uint64_t pair_error_us;
    uint32_t relative_ppm;
} xlink_time_calibration_t;

/** \brief One directed mapping. Zero-initialize before first calibration.
 * Members belong to the implementation. One owner serializes all calls.
 * Cryptographic or product trust in the evidence is established by the caller.
 */
typedef struct {
    xlink_time_stamp_t source_anchor;
    xlink_time_stamp_t target_anchor;
    int64_t lower_offset_us;
    int64_t upper_offset_us;
    uint64_t valid_us;
    uint64_t last_target_us;
    uint32_t relative_ppm;
} xlink_time_clock_t;

/** \brief Convert a modular observation to microseconds. elapsed_ticks_bound
 * is a proved inclusive maximum strictly below the counter half-range.
 * A bound of UINT32_MAX carries no evidence. bits ranges from 2 to 32.
 * The result excludes any time-provider error or sub-tick quantization.
 */
xlink_status_t xlink_time_ticks(uint32_t then, uint32_t now, uint8_t bits,
                                uint32_t tick_us, uint32_t elapsed_ticks_bound,
                                uint64_t* elapsed_us);

/** \brief Bound source age from an independently proved sample-to-anchor
 * residence and the local elapsed time including its error. False residence
 * evidence, clock regression or overflow leave age_upper_us unchanged.
 */
xlink_status_t xlink_time_t2(bool residence_proved, uint64_t residence_us,
                             uint64_t anchor_us, uint64_t now_us,
                             uint64_t elapsed_error_us, uint64_t* age_upper_us);

/** \brief Derive and atomically publish the new mapping. In one destination
 * epoch a new anchor cannot predate the last observation. On a new epoch the
 * product must independently verify reactivation. Failure preserves mapping.
 */
xlink_status_t xlink_time_calibrate(xlink_time_clock_t* clock,
                                    const xlink_time_calibration_t* capture);

/** \brief Shorten the active horizon from the two calibration anchors.
 * Zero closes the mapping. A longer value cannot extend or reopen it.
 */
xlink_status_t xlink_time_holdover(xlink_time_clock_t* clock,
                                   uint64_t horizon_us);

/** \brief Project source time onto an inclusive destination interval, with
 * drift rounded outward. now is from the destination's live clock. An epoch
 * change or regression in that clock closes the mapping. A stamp outside
 * either calibrated interval or an arithmetic overflow rejects the output.
 */
xlink_status_t xlink_time_translate(xlink_time_clock_t* clock,
                                    xlink_time_stamp_t source,
                                    xlink_time_stamp_t now,
                                    xlink_time_interval_t* mapped);

/** \brief Compute elapsed source age bounds. The source stamp must be bound
 * to the message and its causal sampling event by the caller. The entire
 * destination uncertainty interval must fit the active horizon. A wholly future
 * interval is denied. When the interval crosses zero, its lower bound is zero.
 */
xlink_status_t xlink_time_age(xlink_time_clock_t* clock,
                              xlink_time_stamp_t source, xlink_time_stamp_t now,
                              uint64_t now_error_us,
                              xlink_time_interval_t* age);

/** \brief Require age upper plus remaining worst-case time to be strictly
 * below the lifetime. The comparison avoids wrap at the integer boundary.
 */
xlink_status_t xlink_time_check_age(const xlink_time_interval_t* age,
                                    uint64_t lifetime_us,
                                    uint64_t remaining_worst_us);

/** \brief Require the entire observed interval within [not_before, not_after).
 * All three values must use the same trusted clock domain and epoch.
 */
xlink_status_t
xlink_time_check_credential(const xlink_time_interval_t* observed,
                            uint64_t not_before_us, uint64_t not_after_us);

/** \brief Return the safe destination gate [lower_us, upper_us] for a record
 * bounded by wire_us. The slot has a source start and width. Jitter charges
 * both edges. The mapping must cover the guarded close, and the destination
 * must still precede or equal the earliest possible start. Gate width equal
 * to wire_us fits. The product owns conflicts, gate hardware and adoption.
 */
xlink_status_t xlink_time_window(xlink_time_clock_t* clock,
                                 xlink_time_stamp_t source_start,
                                 uint64_t width_us, xlink_time_stamp_t now,
                                 uint64_t jitter_us, uint64_t wire_us,
                                 xlink_time_interval_t* gate);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_TIME_CLOCK_H */
