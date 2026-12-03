/**
 * \file            test_clock.c
 * \brief           Verify clock evidence and exclusive use boundaries
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <xlink/time/clock.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

static xlink_time_stamp_t source(uint64_t us) {
    return (xlink_time_stamp_t){.reading_us = us, .domain = 1, .epoch = 2};
}

static xlink_time_stamp_t target(uint64_t us) {
    return (xlink_time_stamp_t){.reading_us = us, .domain = 3, .epoch = 4};
}

static xlink_time_calibration_t observation(void) {
    return (xlink_time_calibration_t){.t1 = source(10000),
                                      .t2 = target(12800),
                                      .t3 = target(12820),
                                      .t4 = source(11020),
                                      .valid_us = 20000};
}

static int arithmetic(void) {
    uint64_t elapsed = 42;
    CHECK(xlink_time_ticks(0xfffc, 3, 16, 1000, 8, &elapsed) == XLINK_OK &&
          elapsed == 7000);
    CHECK(xlink_time_ticks(0, 0x8000, 16, 1, 0x7fff, &elapsed) ==
              XLINK_DENIED &&
          elapsed == 7000);
    CHECK(xlink_time_ticks(0, 0, 32, 1, UINT32_MAX, &elapsed) == XLINK_DENIED);
    CHECK(xlink_time_ticks(UINT32_MAX, 0, 32, UINT32_MAX, 1, &elapsed) ==
              XLINK_OK &&
          elapsed == UINT32_MAX);
    CHECK(xlink_time_ticks(0, 9, 16, 1, 8, &elapsed) == XLINK_DENIED);
    CHECK(xlink_time_t2(false, 1380, 8000, 9000, 0, &elapsed) == XLINK_DENIED);
    CHECK(xlink_time_t2(true, 1380, 8000, 9000, 0, &elapsed) == XLINK_OK &&
          elapsed == 2380);
    CHECK(xlink_time_t2(true, 1380, 8000, 7000, 0, &elapsed) == XLINK_DENIED);
    CHECK(xlink_time_t2(true, UINT64_MAX, 0, 1, 0, &elapsed) ==
          XLINK_EXHAUSTED);
    CHECK(elapsed == 2380);
    return 0;
}

static int age_and_holdover(void) {
    xlink_time_clock_t clock = {0};
    xlink_time_calibration_t cal = observation();
    xlink_time_interval_t age = {0};
    CHECK(xlink_time_age(&clock, source(20000), target(26850), 0, &age) ==
          XLINK_DENIED);
    CHECK(xlink_time_calibrate(&clock, &cal) == XLINK_OK);
    CHECK(xlink_time_age(&clock, source(20000), target(26850), 0, &age) ==
              XLINK_OK &&
          age.lower_us == 4050 && age.upper_us == 5050);
    CHECK(xlink_time_check_age(&age, 5000, 0) == XLINK_TIMEOUT);

    const xlink_time_delays_t delays = {.forward_min_us = 700,
                                        .forward_max_us = 900,
                                        .reverse_min_us = 100,
                                        .reverse_max_us = 300};
    clock = (xlink_time_clock_t){0};
    cal.delays = &delays;
    CHECK(xlink_time_calibrate(&clock, &cal) == XLINK_OK);
    CHECK(xlink_time_age(&clock, source(20000), target(26850), 0, &age) ==
              XLINK_OK &&
          age.lower_us == 4750 && age.upper_us == 4950);
    CHECK(xlink_time_check_age(&age, 5000, 49) == XLINK_OK);
    CHECK(xlink_time_check_age(&age, 5000, 50) == XLINK_TIMEOUT);
    CHECK(xlink_time_age(&clock, source(29000), target(26851), 0, &age) ==
              XLINK_DENIED &&
          age.upper_us == 4950);

    xlink_time_stamp_t old_epoch = source(20000);
    old_epoch.epoch = 1;
    CHECK(xlink_time_age(&clock, old_epoch, target(26852), 0, &age) ==
          XLINK_DENIED);
    CHECK(xlink_time_age(&clock, source(20000), target(26852), 0, &age) ==
          XLINK_OK);
    CHECK(xlink_time_age(&clock, source(20000), target(26851), 0, &age) ==
          XLINK_DENIED);
    CHECK(xlink_time_age(&clock, source(20000), target(26852), 0, &age) ==
          XLINK_DENIED);

    clock = (xlink_time_clock_t){0};
    cal.relative_ppm = 100;
    CHECK(xlink_time_calibrate(&clock, &cal) == XLINK_OK);
    CHECK(xlink_time_holdover(&clock, 10000) == XLINK_OK);
    CHECK(xlink_time_holdover(&clock, UINT64_MAX) == XLINK_OK);
    CHECK(xlink_time_age(&clock, source(12000), target(22818), 1, &age) ==
              XLINK_OK &&
          age.lower_us == 8716 && age.upper_us == 8920);
    CHECK(xlink_time_age(&clock, source(12000), target(22819), 1, &age) ==
              XLINK_TIMEOUT &&
          age.upper_us == 8920);
    CHECK(xlink_time_age(&clock, source(12000), target(22820), 0, &age) ==
          XLINK_TIMEOUT);
    CHECK(xlink_time_holdover(&clock, 0) == XLINK_OK);
    CHECK(xlink_time_age(&clock, source(12000), target(22821), 0, &age) ==
          XLINK_DENIED);
    return 0;
}

static int window_and_credentials(void) {
    xlink_time_clock_t clock = {0};
    xlink_time_calibration_t cal = observation();
    const xlink_time_delays_t delays = {.forward_min_us = 700,
                                        .forward_max_us = 900,
                                        .reverse_min_us = 100,
                                        .reverse_max_us = 300};
    cal.delays = &delays;
    CHECK(xlink_time_calibrate(&clock, &cal) == XLINK_OK);
    xlink_time_interval_t mapped;
    CHECK(xlink_time_translate(&clock, source(20000), target(21900), &mapped) ==
              XLINK_OK &&
          mapped.lower_us == 21900 && mapped.upper_us == 22100);
    CHECK(xlink_time_check_credential(&mapped, 21900, 22101) == XLINK_OK);
    CHECK(xlink_time_check_credential(&mapped, 21901, 22101) == XLINK_DENIED);
    CHECK(xlink_time_check_credential(&mapped, 21900, 22100) == XLINK_DENIED);
    CHECK(xlink_time_window(&clock, source(20000), 430, target(21900), 35, 160,
                            &mapped) == XLINK_OK &&
          mapped.lower_us == 22135 && mapped.upper_us == 22295);
    CHECK(xlink_time_window(&clock, source(20000), 429, target(21900), 35, 160,
                            &mapped) == XLINK_NO_SPACE &&
          mapped.upper_us == 22295);
    CHECK(xlink_time_window(&clock, source(20000), 430, target(21901), 35, 160,
                            &mapped) == XLINK_DENIED);

    clock = (xlink_time_clock_t){0};
    cal.t1 = source(10000);
    cal.t2 = target(8800);
    cal.t3 = target(8820);
    cal.t4 = source(11020);
    CHECK(xlink_time_calibrate(&clock, &cal) == XLINK_OK);
    CHECK(xlink_time_translate(&clock, source(20000), target(18000), &mapped) ==
              XLINK_OK &&
          mapped.lower_us == 17900 && mapped.upper_us == 18100);
    CHECK(xlink_time_age(&clock, source(20000), target(18000), 0, &mapped) ==
              XLINK_OK &&
          mapped.lower_us == 0 && mapped.upper_us == 100);
    return 0;
}

static int invalid_evidence(void) {
    xlink_time_clock_t clock = {0};
    xlink_time_calibration_t cal = observation();
    const xlink_time_delays_t delays = {.forward_min_us = 700,
                                        .forward_max_us = 900,
                                        .reverse_min_us = 100,
                                        .reverse_max_us = 300};
    cal.delays = &delays;
    cal.valid_us = 9745;
    CHECK(xlink_time_calibrate(&clock, &cal) == XLINK_OK);
    xlink_time_interval_t evidence = {7, 8};
    CHECK(xlink_time_age(&clock, source(13000), target(12820), 1, &evidence) ==
              XLINK_DENIED &&
          evidence.lower_us == 7);
    CHECK(xlink_time_window(&clock, source(20000), 430, target(21900), 35, 160,
                            &evidence) == XLINK_TIMEOUT &&
          evidence.upper_us == 8);

    const xlink_time_delays_t inconsistent = {.forward_max_us = 2,
                                              .reverse_max_us = 2};
    xlink_time_clock_t candidate = {0};
    cal.delays = &inconsistent;
    CHECK(xlink_time_calibrate(&candidate, &cal) == XLINK_DENIED);
    CHECK(xlink_time_translate(&candidate, source(15000), target(22000),
                               &evidence) == XLINK_DENIED);
    cal = observation();
    cal.t1 = source(UINT64_MAX - 100);
    cal.t4 = source(UINT64_MAX - 1);
    CHECK(xlink_time_calibrate(&candidate, &cal) == XLINK_EXHAUSTED);

    xlink_time_stamp_t after_reset = target(21901);
    after_reset.epoch = 5;
    CHECK(xlink_time_translate(&clock, source(20000), after_reset, &evidence) ==
          XLINK_DENIED);
    CHECK(xlink_time_translate(&clock, source(20000), target(21901),
                               &evidence) == XLINK_DENIED &&
          evidence.upper_us == 8);
    return 0;
}

int main(void) {
    return arithmetic() || age_and_holdover() || window_and_credentials() ||
           invalid_evidence();
}
