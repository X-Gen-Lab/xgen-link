/**
 * \file            fixture.h
 * \brief           Fixed time evidence and authorization for M6 workloads
 * \author          X-Gen Lab
 */
#ifndef XLINK_ASSURANCE_FIXTURE_H
#define XLINK_ASSURANCE_FIXTURE_H

#include <xlink/codec/canonical.h>
#include <xlink/management/snapshot.h>

static const xlink_time_calibration_t s_calibration = {
    .t1 = {.reading_us = 10000, .domain = 1, .epoch = 2},
    .t2 = {.reading_us = 12800, .domain = 3, .epoch = 4},
    .t3 = {.reading_us = 12820, .domain = 3, .epoch = 4},
    .t4 = {.reading_us = 11020, .domain = 1, .epoch = 2},
    .delays = &(const xlink_time_delays_t){.forward_min_us = 700,
                                           .forward_max_us = 900,
                                           .reverse_min_us = 100,
                                           .reverse_max_us = 300},
    .valid_us = 20000};

static const xlink_management_node_t s_nodes[] = {
    {.generation = 7, .domain = 1, .node = 0x0101},
    {.generation = 9, .domain = 1, .node = 0x0102}};

static const xlink_management_endpoint_t s_endpoints[] = {
    {.address =
         {.generation = 7, .domain = 1, .node = 0x0101, .endpoint = 0x40},
     .schema = 1},
    {.address =
         {.generation = 9, .domain = 1, .node = 0x0102, .endpoint = 0x41},
     .schema = 1}};

static const xlink_management_rule_t s_rule = {
    .key = {.source = {.generation = 7,
                       .domain = 1,
                       .node = 0x0101,
                       .endpoint = 0x40},
            .target = {.generation = 9,
                       .domain = 1,
                       .node = 0x0102,
                       .endpoint = 0x41},
            .subject = 21,
            .association = 8,
            .path = 1,
            .schema = 1,
            .operation = 1,
            .kind = XLINK_CANONICAL_SAMPLE},
    .not_before_us = 26000,
    .expires_us = 27000,
    .max_payload = 4,
    .requirements = XLINK_MANAGEMENT_ENDPOINT | XLINK_MANAGEMENT_SOURCE_CLOCK,
    .credential_clock = true};

static inline xlink_status_t fit_plan(void* context,
                                      const xlink_management_snapshot_t* plan) {
    (void)context;
    return plan->rule_count > 1U ? XLINK_NO_SPACE : XLINK_OK;
}

#endif /* XLINK_ASSURANCE_FIXTURE_H */
