/**
 * \file            clock.c
 * \brief           Conservative time intervals for admission and adoption
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/time/clock.h>

#include <stddef.h>

#define PPM_SCALE UINT32_C(1000000)

static bool add(uint64_t a, uint64_t b, uint64_t* out) {
    if (b > UINT64_MAX - a) {
        return false;
    }
    *out = a + b;
    return true;
}

xlink_status_t xlink_time_ticks(uint32_t then, uint32_t now, uint8_t bits,
                                uint32_t tick_us, uint32_t elapsed_ticks_bound,
                                uint64_t* elapsed_us) {
    if (!elapsed_us || bits < 2U || bits > 32U || !tick_us) {
        return XLINK_INVALID;
    }
    uint32_t mask = UINT32_MAX >> (32U - bits);
    if (then > mask || now > mask) {
        return XLINK_INVALID;
    }
    uint32_t half = UINT32_C(1) << (bits - 1U);
    uint32_t difference = (now - then) & mask;
    if (elapsed_ticks_bound >= half || difference > elapsed_ticks_bound) {
        return XLINK_DENIED;
    }
    *elapsed_us = (uint64_t)difference * tick_us;
    return XLINK_OK;
}

xlink_status_t xlink_time_t2(bool residence_proved, uint64_t residence_us,
                             uint64_t anchor_us, uint64_t now_us,
                             uint64_t elapsed_error_us,
                             uint64_t* age_upper_us) {
    if (!age_upper_us) {
        return XLINK_INVALID;
    }
    if (!residence_proved || now_us < anchor_us) {
        return XLINK_DENIED;
    }
    uint64_t age;
    if (!add(now_us - anchor_us, elapsed_error_us, &age) ||
        !add(age, residence_us, &age)) {
        return XLINK_EXHAUSTED;
    }
    *age_upper_us = age;
    return XLINK_OK;
}

static bool same_clock(xlink_time_stamp_t a, xlink_time_stamp_t b) {
    return a.domain == b.domain && a.epoch == b.epoch;
}

static bool delta(uint64_t a, uint64_t b, int64_t* result) {
    uint64_t amount = a >= b ? a - b : b - a;
    if (amount > INT64_MAX) {
        return false;
    }
    *result = a >= b ? (int64_t)amount : -(int64_t)amount;
    return true;
}

static bool shift(int64_t base, uint64_t amount, bool increase, int64_t* out) {
    if (amount > INT64_MAX) {
        return false;
    }
    int64_t distance = (int64_t)amount;
    if (increase) {
        if (base > INT64_MAX - distance) {
            return false;
        }
        *out = base + distance;
    } else {
        if (base < INT64_MIN + distance) {
            return false;
        }
        *out = base - distance;
    }
    return true;
}

static bool project(uint64_t time, int64_t offset, uint64_t* out) {
    if (offset >= 0) {
        return add(time, (uint64_t)offset, out);
    }
    uint64_t magnitude = (uint64_t)(-(offset + 1)) + 1U;
    if (time < magnitude) {
        return false;
    }
    *out = time - magnitude;
    return true;
}

static xlink_status_t offset_interval(const xlink_time_calibration_t* c,
                                      int64_t* low, int64_t* high) {
    int64_t forward, reverse;
    if (!delta(c->t2.reading_us, c->t1.reading_us, &forward) ||
        !delta(c->t3.reading_us, c->t4.reading_us, &reverse)) {
        return XLINK_EXHAUSTED;
    }
    int64_t lower = reverse, upper = forward;
    const xlink_time_delays_t* d = c->delays;
    if (d) {
        if (d->forward_min_us > d->forward_max_us ||
            d->reverse_min_us > d->reverse_max_us) {
            return XLINK_INVALID;
        }
        int64_t forward_low, forward_high, reverse_low, reverse_high;
        if (!shift(forward, d->forward_max_us, false, &forward_low) ||
            !shift(forward, d->forward_min_us, false, &forward_high) ||
            !shift(reverse, d->reverse_min_us, true, &reverse_low) ||
            !shift(reverse, d->reverse_max_us, true, &reverse_high)) {
            return XLINK_EXHAUSTED;
        }
        lower = forward_low > reverse_low ? forward_low : reverse_low;
        upper = forward_high < reverse_high ? forward_high : reverse_high;
    }
    if (!shift(lower, c->pair_error_us, false, low) ||
        !shift(upper, c->pair_error_us, true, high)) {
        return XLINK_EXHAUSTED;
    }
    return *low <= *high ? XLINK_OK : XLINK_DENIED;
}

xlink_status_t xlink_time_calibrate(xlink_time_clock_t* clock,
                                    const xlink_time_calibration_t* c) {
    if (!clock || !c || !c->t1.domain || !c->t1.epoch || !c->t2.domain ||
        !c->t2.epoch || !c->valid_us || c->relative_ppm > PPM_SCALE) {
        return XLINK_INVALID;
    }
    if (!same_clock(c->t1, c->t4) || !same_clock(c->t2, c->t3) ||
        c->t1.reading_us > c->t4.reading_us ||
        c->t2.reading_us > c->t3.reading_us ||
        (same_clock(clock->target_anchor, c->t3) &&
         c->t3.reading_us < clock->last_target_us)) {
        return XLINK_DENIED;
    }
    int64_t lower, upper;
    xlink_status_t status = offset_interval(c, &lower, &upper);
    if (status != XLINK_OK) {
        return status;
    }
    *clock = (xlink_time_clock_t){.source_anchor = c->t4,
                                  .target_anchor = c->t3,
                                  .lower_offset_us = lower,
                                  .upper_offset_us = upper,
                                  .valid_us = c->valid_us,
                                  .last_target_us = c->t3.reading_us,
                                  .relative_ppm = c->relative_ppm};
    return XLINK_OK;
}

xlink_status_t xlink_time_holdover(xlink_time_clock_t* clock,
                                   uint64_t horizon_us) {
    if (!clock || !clock->target_anchor.domain) {
        return XLINK_INVALID;
    }
    if (horizon_us < clock->valid_us) {
        clock->valid_us = horizon_us;
    }
    return XLINK_OK;
}

static xlink_status_t observe(xlink_time_clock_t* clock,
                              xlink_time_stamp_t now) {
    if (!clock->valid_us) {
        return XLINK_DENIED;
    }
    if (!same_clock(now, clock->target_anchor) ||
        now.reading_us < clock->last_target_us) {
        clock->valid_us = 0;
        return XLINK_DENIED;
    }
    clock->last_target_us = now.reading_us;
    return now.reading_us - clock->target_anchor.reading_us < clock->valid_us
               ? XLINK_OK
               : XLINK_TIMEOUT;
}

static uint64_t drift(uint64_t elapsed, uint32_t ppm) {
    /* The whole term is no greater than elapsed, and the remainder product
     * is less than 10^12. Division happens before addition at the boundary. */
    uint64_t whole = (elapsed / PPM_SCALE) * ppm;
    uint64_t part = (elapsed % PPM_SCALE) * ppm;
    return whole + (part + PPM_SCALE - 1U) / PPM_SCALE;
}

static xlink_status_t map(const xlink_time_clock_t* clock,
                          xlink_time_stamp_t source, uint64_t target_us,
                          xlink_time_interval_t* mapped) {
    if (!same_clock(source, clock->source_anchor) ||
        source.reading_us < clock->source_anchor.reading_us) {
        return XLINK_DENIED;
    }
    uint64_t source_elapsed =
        source.reading_us - clock->source_anchor.reading_us;
    if (source_elapsed >= clock->valid_us) {
        return XLINK_TIMEOUT;
    }
    uint64_t target_elapsed = target_us - clock->target_anchor.reading_us;
    if (target_elapsed >= clock->valid_us) {
        return XLINK_TIMEOUT;
    }
    uint64_t growth =
        drift(source_elapsed > target_elapsed ? source_elapsed : target_elapsed,
              clock->relative_ppm);
    int64_t lower, upper;
    xlink_time_interval_t result;
    if (!shift(clock->lower_offset_us, growth, false, &lower) ||
        !shift(clock->upper_offset_us, growth, true, &upper) ||
        !project(source.reading_us, lower, &result.lower_us) ||
        !project(source.reading_us, upper, &result.upper_us)) {
        return XLINK_EXHAUSTED;
    }
    *mapped = result;
    return XLINK_OK;
}

xlink_status_t xlink_time_translate(xlink_time_clock_t* clock,
                                    xlink_time_stamp_t source,
                                    xlink_time_stamp_t now,
                                    xlink_time_interval_t* mapped) {
    if (!clock || !mapped) {
        return XLINK_INVALID;
    }
    xlink_status_t status = observe(clock, now);
    return status == XLINK_OK ? map(clock, source, now.reading_us, mapped)
                              : status;
}

xlink_status_t xlink_time_age(xlink_time_clock_t* clock,
                              xlink_time_stamp_t source, xlink_time_stamp_t now,
                              uint64_t now_error_us,
                              xlink_time_interval_t* age) {
    if (!clock || !age) {
        return XLINK_INVALID;
    }
    xlink_status_t status = observe(clock, now);
    if (status != XLINK_OK) {
        return status;
    }
    uint64_t latest;
    if (now_error_us > now.reading_us ||
        !add(now.reading_us, now_error_us, &latest)) {
        return XLINK_EXHAUSTED;
    }
    uint64_t earliest = now.reading_us - now_error_us;
    if (earliest < clock->target_anchor.reading_us) {
        return XLINK_DENIED;
    }
    xlink_time_interval_t origin;
    status = map(clock, source, latest, &origin);
    if (status != XLINK_OK) {
        return status;
    }
    if (latest < origin.lower_us) {
        return XLINK_DENIED;
    }
    *age = (xlink_time_interval_t){
        .lower_us = earliest > origin.upper_us ? earliest - origin.upper_us : 0,
        .upper_us = latest - origin.lower_us};
    return XLINK_OK;
}

xlink_status_t xlink_time_check_age(const xlink_time_interval_t* age,
                                    uint64_t lifetime_us,
                                    uint64_t remaining_worst_us) {
    if (!age || age->lower_us > age->upper_us || !lifetime_us) {
        return XLINK_INVALID;
    }
    return age->upper_us < lifetime_us &&
                   remaining_worst_us < lifetime_us - age->upper_us
               ? XLINK_OK
               : XLINK_TIMEOUT;
}

xlink_status_t
xlink_time_check_credential(const xlink_time_interval_t* observed,
                            uint64_t not_before_us, uint64_t not_after_us) {
    if (!observed || observed->lower_us > observed->upper_us ||
        not_before_us >= not_after_us) {
        return XLINK_INVALID;
    }
    return observed->lower_us >= not_before_us &&
                   observed->upper_us < not_after_us
               ? XLINK_OK
               : XLINK_DENIED;
}

xlink_status_t xlink_time_window(xlink_time_clock_t* clock,
                                 xlink_time_stamp_t source_start,
                                 uint64_t width_us, xlink_time_stamp_t now,
                                 uint64_t jitter_us, uint64_t wire_us,
                                 xlink_time_interval_t* gate) {
    if (!gate || !width_us || !wire_us) {
        return XLINK_INVALID;
    }
    xlink_time_stamp_t source_end = source_start;
    if (!add(source_start.reading_us, width_us, &source_end.reading_us)) {
        return XLINK_EXHAUSTED;
    }
    xlink_time_interval_t start, end;
    xlink_status_t status =
        xlink_time_translate(clock, source_start, now, &start);
    if (status != XLINK_OK) {
        return status;
    }
    if (now.reading_us > start.lower_us) {
        return XLINK_DENIED;
    }
    status = xlink_time_translate(clock, source_end, now, &end);
    if (status != XLINK_OK) {
        return status;
    }
    uint64_t guarded_close;
    xlink_time_interval_t result;
    if (!add(end.upper_us, jitter_us, &guarded_close) ||
        !add(start.upper_us, jitter_us, &result.lower_us)) {
        return XLINK_EXHAUSTED;
    }
    if (guarded_close < clock->target_anchor.reading_us ||
        guarded_close - clock->target_anchor.reading_us >= clock->valid_us) {
        return XLINK_TIMEOUT;
    }
    if (end.lower_us < jitter_us) {
        return XLINK_NO_SPACE;
    }
    result.upper_us = end.lower_us - jitter_us;
    if (result.upper_us < result.lower_us ||
        wire_us > result.upper_us - result.lower_us) {
        return XLINK_NO_SPACE;
    }
    *gate = result;
    return XLINK_OK;
}
