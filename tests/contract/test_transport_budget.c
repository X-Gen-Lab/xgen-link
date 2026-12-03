/**
 * \file            test_transport_budget.c
 * \brief           Verify strict real-time admission against the M0 budgets
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/transport/budget.h>

#include <stdio.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr);         \
            return 1;                                                          \
        }                                                                      \
    } while (0)

int main(void) {
    xlink_transport_demand_t job = {.frame_us = 160,
                                    .frame_count = 1,
                                    .period_us = 10000,
                                    .deadline_us = 5000};
    xlink_transport_bounds_t bounds = {
        .lower_frame_us = 160, .committed_frames = 1, .other_us = 1900};
    xlink_transport_interference_t high = {
        .cost_us = 160, .period_us = 20000, .burst = 1};
    xlink_transport_response_t proof;
    CHECK(xlink_transport_admit(&job, &bounds, &high, 1, &proof) == XLINK_OK);
    CHECK(proof.blocking_us == 160 && proof.channel_us == 480 &&
          proof.total_us == 2380 && proof.slack_us == 2620);
    CHECK(xlink_transport_admit(&job, NULL, NULL, 0, &proof) ==
              XLINK_UNSUPPORTED &&
          proof.total_us == 2380);

    bounds.other_us = 0;
    bounds.committed_frames = 2;
    high = (xlink_transport_interference_t){
        .cost_us = 200, .period_us = 600, .jitter_us = 50, .burst = 1};
    job.deadline_us = 900;
    CHECK(xlink_transport_admit(&job, &bounds, &high, 1, &proof) == XLINK_OK);
    CHECK(proof.channel_us == 880 && proof.slack_us == 20);

    bounds.committed_frames = 0;
    job.frame_us = 100;
    job.deadline_us = 400;
    high = (xlink_transport_interference_t){
        .cost_us = 70, .period_us = 1000, .burst = 3};
    CHECK(xlink_transport_admit(&job, &bounds, &high, 1, &proof) == XLINK_OK);
    CHECK(proof.total_us == 310 && proof.slack_us == 90);

    bounds.carry_in_us = 10;
    job.frame_count = 2;
    job.deadline_us = 800;
    CHECK(xlink_transport_admit(&job, &bounds, &high, 1, &proof) == XLINK_OK);
    CHECK(proof.channel_us == 640 && proof.slack_us == 160);
    job.deadline_us = 640;
    CHECK(xlink_transport_admit(&job, &bounds, &high, 1, &proof) ==
          XLINK_TIMEOUT);
    CHECK(proof.slack_us == 160);
    job.period_us = 639;
    CHECK(xlink_transport_admit(&job, &bounds, &high, 1, &proof) ==
          XLINK_UNSUPPORTED);
    job = (xlink_transport_demand_t){.frame_us = 160,
                                     .frame_count = 1,
                                     .deadline_us = 5000,
                                     .period_us = 10000};
    bounds = (xlink_transport_bounds_t){.lower_frame_us = 160,
                                        .committed_frames = 1};
    high = (xlink_transport_interference_t){
        .cost_us = 160, .period_us = 100, .burst = 1};
    CHECK(xlink_transport_admit(&job, &bounds, &high, 1, &proof) ==
          XLINK_TIMEOUT);
    bounds.lower_frame_us = UINT32_MAX;
    bounds.committed_frames = UINT16_MAX;
    CHECK(xlink_transport_admit(&job, &bounds, NULL, 0, &proof) ==
          XLINK_TIMEOUT);
    bounds = (xlink_transport_bounds_t){0};
    high = (xlink_transport_interference_t){.cost_us = UINT32_MAX,
                                            .period_us = 1,
                                            .jitter_us = UINT32_MAX,
                                            .burst = UINT16_MAX};
    CHECK(xlink_transport_admit(&job, &bounds, &high, 1, &proof) ==
          XLINK_TIMEOUT);
    high.burst = 0;
    CHECK(xlink_transport_admit(&job, &bounds, &high, 1, &proof) ==
          XLINK_INVALID);
    CHECK(xlink_transport_admit(&job, &bounds, NULL, 1, &proof) ==
          XLINK_INVALID);
    job.frame_count = 0;
    CHECK(xlink_transport_admit(&job, &bounds, NULL, 0, &proof) ==
          XLINK_INVALID);
    job = (xlink_transport_demand_t){.frame_us = 1,
                                     .frame_count = 1,
                                     .deadline_us = 1000,
                                     .period_us = 1000};
    high = (xlink_transport_interference_t){
        .cost_us = 1, .period_us = 1, .burst = 1};
    CHECK(xlink_transport_admit(&job, &bounds, &high, 1, &proof) ==
          XLINK_EXHAUSTED);
    job = (xlink_transport_demand_t){.frame_us = UINT32_MAX - 1U,
                                     .frame_count = 1,
                                     .period_us = UINT32_MAX,
                                     .deadline_us = UINT32_MAX};
    CHECK(xlink_transport_admit(&job, &bounds, NULL, 0, &proof) == XLINK_OK &&
          proof.slack_us == 1);
    job.frame_us = UINT32_MAX;
    CHECK(xlink_transport_admit(&job, &bounds, NULL, 0, &proof) ==
          XLINK_TIMEOUT);
    return 0;
}
