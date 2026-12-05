/**
 * \file            policy.c
 * \brief           Exercise bounded calibration and revocable authorization
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "fixture.h"

static xlink_time_clock_t s_clock;
static xlink_management_t s_management;
static uint64_t s_watermark;

static xlink_status_t verify(void* context,
                             const xlink_management_snapshot_t* candidate,
                             const uint8_t* proof, size_t size, uint64_t now) {
    (void)context;
    (void)now;
    return size == 1U && candidate->version == proof[0] ? XLINK_OK
                                                        : XLINK_DENIED;
}

static xlink_status_t persist(void* context, uint64_t previous, uint64_t next) {
    uint64_t* durable = context;
    if (previous != *durable || next <= previous) {
        return XLINK_DENIED;
    }
    *durable = next;
    return XLINK_OK;
}

static const xlink_management_config_t s_config = {
    .verify = verify,
    .validate = fit_plan,
    .store = persist,
    .context = &s_watermark,
    .max_proof_size = 1,
    .max_nodes = 2,
    .max_endpoints = 2,
    .max_rules = 1,
};

static const xlink_management_snapshot_t s_active = {.nodes = s_nodes,
                                                     .endpoints = s_endpoints,
                                                     .rules = &s_rule,
                                                     .version = 1,
                                                     .expires_us = 30000,
                                                     .node_count = 2,
                                                     .endpoint_count = 2,
                                                     .rule_count = 1};

static const xlink_management_snapshot_t s_revoked = {.version = 2,
                                                      .expires_us = 30000};

int main(void) {
    xlink_time_stamp_t target = {.reading_us = 26850, .domain = 3, .epoch = 4};
    const xlink_time_stamp_t sample = {
        .reading_us = 20000, .domain = 1, .epoch = 2};
    xlink_time_interval_t age;
    if (xlink_time_calibrate(&s_clock, &s_calibration) != XLINK_OK ||
        xlink_time_age(&s_clock, sample, target, 0, &age) != XLINK_OK ||
        age.lower_us != 4750U || age.upper_us != 4950U ||
        xlink_time_check_age(&age, 5000U, 49U) != XLINK_OK ||
        xlink_time_check_age(&age, 5000U, 50U) != XLINK_TIMEOUT) {
        return 1;
    }

    const xlink_management_snapshot_t* retired = NULL;
    uint8_t proof = 1;
    if (xlink_management_init(&s_management, &s_config, target.reading_us) !=
            XLINK_OK ||
        xlink_management_install(&s_management, &s_active, &proof, 1,
                                 target.reading_us, &retired) != XLINK_OK ||
        retired || s_watermark != 1U) {
        return 2;
    }
    xlink_management_time_t credential = {.lower_us = 26840, .upper_us = 26860};
    const xlink_management_request_t query = {.key = s_rule.key,
                                              .credential_time = &credential,
                                              .payload_size = 4,
                                              .protection = s_rule.requirements,
                                              .scope =
                                                  XLINK_MANAGEMENT_MANAGED};
    uint64_t version = 0;
    if (xlink_management_authorize(&s_management, &query, target.reading_us,
                                   &version) != XLINK_OK ||
        version != 1U) {
        return 3;
    }
    credential.upper_us = s_rule.expires_us;
    if (xlink_management_authorize(&s_management, &query, target.reading_us,
                                   &version) != XLINK_DENIED ||
        version != 1U ||
        xlink_management_install(&s_management, &s_revoked, &proof, 1,
                                 target.reading_us, &retired) != XLINK_DENIED ||
        retired || s_watermark != 1U) {
        return 4;
    }
    credential.upper_us = 26860;
    proof = 2;
    if (xlink_management_install(&s_management, &s_revoked, &proof, 1,
                                 target.reading_us, &retired) != XLINK_OK ||
        retired != &s_active || s_watermark != 2U ||
        xlink_management_authorize(&s_management, &query, target.reading_us,
                                   &version) != XLINK_DENIED ||
        version != 1U ||
        xlink_management_close(&s_management, target.reading_us, &retired) !=
            XLINK_OK ||
        retired != &s_revoked) {
        return 5;
    }
    return 0;
}
