/**
 * \file            protected.c
 * \brief           Measure protected admission with a fixture-only AEAD port
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <string.h>
#include <xlink/assurance/admission.h>

#include "fixture.h"

static uint8_t s_plain[51], s_wire[94], s_work[65], s_queue[4];
static xlink_time_clock_t s_clock;
static xlink_management_t s_management;
static xlink_security_counter_t s_counter;
static xlink_security_rx_t s_rx;
static xlink_security_tx_t s_tx;
static xlink_assurance_t s_guard;
static uint64_t s_durable_limit;
static uint8_t s_delivered;

/* This port copies the fixture bytes and echoes a nonce byte. It exists only
 * to exercise production lifetime, replay, queue and provider contracts on
 * CPU simulators. It supplies no cryptographic or storage measurement. */
static const uint8_t s_key[XLINK_SECURITY_KEY_ID_SIZE] = {9};

static const uint8_t* fixture_namespace(void* context) {
    return context;
}

static xlink_status_t fixture_reserve(void* context, const uint8_t* key,
                                      uint32_t prefix, uint32_t count,
                                      uint64_t* first) {
    uint64_t* limit = context;
    if (memcmp(key, s_key, sizeof(s_key)) || prefix != 5U ||
        count > UINT64_MAX - *limit) {
        return XLINK_DENIED;
    }
    *first = *limit;
    *limit += count;
    return XLINK_OK;
}

static xlink_status_t
fixture_seal(void* context, const uint8_t nonce[XLINK_SECURITY_NONCE_SIZE],
             const uint8_t* aad, size_t aad_size, const uint8_t* extra,
             size_t extra_size, const uint8_t* input, size_t size,
             uint8_t* output, uint8_t tag[XLINK_SECURITY_TAG_SIZE]) {
    (void)context;
    (void)extra;
    if (!aad_size || extra_size || aad[0] != XLINK_PROTECTED_END) {
        return XLINK_INVALID;
    }
    memmove(output, input, size);
    memset(tag, 0, XLINK_SECURITY_TAG_SIZE);
    tag[0] = nonce[4];
    return XLINK_OK;
}

static xlink_status_t
fixture_open(void* context, const uint8_t nonce[XLINK_SECURITY_NONCE_SIZE],
             const uint8_t* aad, size_t aad_size, const uint8_t* extra,
             size_t extra_size, const uint8_t* input, size_t size,
             uint8_t* output, const uint8_t tag[XLINK_SECURITY_TAG_SIZE]) {
    (void)context;
    (void)extra;
    if (!aad_size || extra_size || aad[0] != XLINK_PROTECTED_END ||
        tag[0] != nonce[4]) {
        return XLINK_DENIED;
    }
    memmove(output, input, size);
    return XLINK_OK;
}

static xlink_status_t adopt(void* context,
                            const xlink_canonical_record_t* record,
                            uint64_t version, uint64_t now) {
    (void)context;
    if (version || now != 26851U || record->identity.sequence != 3U ||
        record->payload_size != 4U || record->payload[0] != 0x85) {
        return XLINK_IO;
    }
    ++s_delivered;
    return XLINK_OK;
}

static const xlink_security_aead_t s_aead = {.key_namespace = fixture_namespace,
                                             .seal = fixture_seal,
                                             .open = fixture_open};
static const xlink_security_counter_config_t s_counter_config = {
    .reserve = fixture_reserve,
    .context = &s_durable_limit,
    .key_namespace = {9},
    .nonce_prefix = 5,
    .lease_size = 8};
static const xlink_security_direction_t s_direction = {
    .aead = &s_aead,
    .key_context = (void*)s_key,
    .source_generation = 7,
    .target_generation = 9,
    .subject = 21,
    .association = 8,
    .nonce_prefix = 5,
    .domain = 1,
    .source = 0x0101,
    .destination = 0x0102,
    .source_endpoint = 0x40,
    .destination_endpoint = 0x41,
    .max_record = sizeof(s_wire),
    .clock_domain = 1,
    .key_namespace = {9},
    .kind = XLINK_CANONICAL_SAMPLE,
    .traffic_class = 1,
    .scope = XLINK_PROTECTED_END,
    .require_stamp = true};
static const xlink_management_snapshot_t s_static = {.nodes = s_nodes,
                                                     .endpoints = s_endpoints,
                                                     .rules = &s_rule,
                                                     .node_count = 2,
                                                     .endpoint_count = 2,
                                                     .rule_count = 1};
static const xlink_management_config_t s_management_config = {
    .static_snapshot = &s_static,
    .validate = fit_plan,
    .max_nodes = 2,
    .max_endpoints = 2,
    .max_rules = 1};
static const xlink_assurance_config_t s_guard_config = {
    .rx = &s_rx,
    .management = &s_management,
    .clock = &s_clock,
    .adopt = adopt,
    .work = s_work,
    .queue = s_queue,
    .lifetime_us = 5000,
    .local_domain = 3,
    .local_epoch = 4,
    .source_domain = 1,
    .work_capacity = sizeof(s_work),
    .queue_capacity = sizeof(s_queue),
    .schema = 1,
    .operation = 1,
    .path = 1,
    .scope = XLINK_MANAGEMENT_STATIC};

int main(void) {
    if (xlink_time_calibrate(&s_clock, &s_calibration) != XLINK_OK ||
        xlink_management_init(&s_management, &s_management_config, 26850) !=
            XLINK_OK ||
        xlink_security_counter_init(&s_counter, &s_counter_config) !=
            XLINK_OK ||
        xlink_security_tx_init(&s_tx, &s_direction, &s_counter) != XLINK_OK ||
        xlink_security_rx_init(&s_rx, &s_direction, 8) != XLINK_OK ||
        xlink_security_rx_enable(&s_rx, 0) != XLINK_OK ||
        xlink_assurance_init(&s_guard, &s_guard_config) != XLINK_OK) {
        return 1;
    }
    static const uint8_t payload[] = {0x85, 0xff, 0x2d, 0x00};
    const xlink_canonical_record_t logical = {.source_generation = 7,
                                              .target_generation = 9,
                                              .identity.sequence = 3,
                                              .payload = payload,
                                              .payload_size = sizeof(payload),
                                              .domain = 1,
                                              .source = 0x0101,
                                              .destination = 0x0102,
                                              .source_endpoint = 0x40,
                                              .destination_endpoint = 0x41,
                                              .kind = XLINK_CANONICAL_SAMPLE,
                                              .traffic_class = 1,
                                              .remaining_hops = 2};
    const xlink_protected_stamp_t stamp = {.epoch = 2, .reading_us = 20000};
    size_t plain_size, wire_size;
    if (xlink_canonical_encode(&logical, s_plain, sizeof(s_plain),
                               &plain_size) != XLINK_OK ||
        xlink_security_seal(&s_tx, s_plain, plain_size, &stamp, s_wire,
                            sizeof(s_wire), &wire_size) != XLINK_OK ||
        wire_size != sizeof(s_wire) || s_durable_limit != 8U) {
        return 2;
    }
    const xlink_management_time_t credential = {.lower_us = 26840,
                                                .upper_us = 26860};
    xlink_assurance_observation_t observation = {
        .local = {.reading_us = 26850, .domain = 3, .epoch = 4},
        .credential_time = &credential};
    if (xlink_assurance_ingress(&s_guard, s_wire, wire_size, &observation) !=
        XLINK_OK) {
        return 3;
    }
    observation.local.reading_us = 26851;
    if (xlink_assurance_step(&s_guard, &observation) != XLINK_OK ||
        s_delivered != 1U || s_queue[0] ||
        xlink_assurance_ingress(&s_guard, s_wire, wire_size, &observation) !=
            XLINK_DUPLICATE ||
        xlink_security_seal(&s_tx, s_plain, plain_size, &stamp, s_wire,
                            sizeof(s_wire), &wire_size) != XLINK_OK ||
        xlink_assurance_ingress(&s_guard, s_wire, wire_size, &observation) !=
            XLINK_OK) {
        return 4;
    }
    observation.local.reading_us = 26900;
    if (xlink_assurance_step(&s_guard, &observation) != XLINK_TIMEOUT ||
        s_delivered != 1U || s_queue[0] ||
        xlink_assurance_close(&s_guard) != XLINK_OK ||
        xlink_security_rx_close(&s_rx) != XLINK_OK ||
        xlink_security_tx_close(&s_tx) != XLINK_OK) {
        return 5;
    }
    return 0;
}
