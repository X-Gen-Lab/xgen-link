/**
 * \file            server.c
 * \brief           Single-slot commissioning server with retained outcomes
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "config.h"
#include <string.h>

typedef struct {
    xlink_delivery_token_t token;
    uint8_t applied[CONFIG_VALUE_BYTES];
    uint32_t copied_us;
    unsigned writes;
    unsigned replies;
    robot_config_wire_t* output;
} server_t;

static xlink_status_t apply_limit(void* context, xlink_delivery_token_t token,
                                  const uint8_t* payload, uint16_t size) {
    server_t* server = context;
    if (size != CONFIG_VALUE_BYTES || robot_config_value(payload) == 0 ||
        robot_config_value(payload) > CONFIG_LIMIT_MAX) {
        return XLINK_DENIED;
    }
    memcpy(server->applied, payload, sizeof(server->applied));
    server->token = token;
    ++server->writes;
    return XLINK_OK;
}

static xlink_status_t copy_reply(void* context,
                                 const xlink_canonical_record_t* record,
                                 uint64_t deadline_us) {
    server_t* server = context;
    robot_config_wire_t replay;
    robot_config_wire_t* target = server->replies ? &replay : server->output;
    xlink_status_t status =
        robot_config_encode(record, target, server->copied_us, deadline_us);
    if (status != XLINK_OK) {
        return status;
    }
    /* The first completed copy is deliberately withheld from the link. Keep
     * it only as evidence to compare the subsequent, independently encoded
     * replay. Publish the bytes emitted by that second callback. */
    if (server->replies) {
        if (server->output->size != replay.size ||
            memcmp(server->output->bytes, replay.bytes, replay.size) != 0) {
            return XLINK_IO;
        }
        memcpy(server->output->bytes, replay.bytes, replay.size);
    }
    ++server->replies;
    return XLINK_OK;
}

static xlink_status_t offer(xlink_delivery_t* engine,
                            const robot_config_wire_t* wire, uint32_t now_us,
                            xlink_canonical_record_t* record) {
    xlink_status_t status =
        xlink_canonical_decode(wire->bytes, wire->size, record);
    if (status != XLINK_OK) {
        return status;
    }
    if (record->kind != XLINK_CANONICAL_REQUEST ||
        record->remaining_hops > CONFIG_HOPS) {
        return XLINK_DENIED;
    }
    return xlink_delivery_ingress(engine, record, now_us);
}

bool robot_config_serve(const robot_config_wire_t* input,
                        const robot_config_wire_t* retry,
                        robot_config_wire_t* output) {
    server_t server = {.copied_us = ROBOT_RPC_HANDOFF_SLOT_US,
                       .output = output};
    uint8_t request_data[CONFIG_VALUE_BYTES], result_data[CONFIG_VALUE_BYTES];
    xlink_delivery_history_t history = {
        .request = request_data,
        .response = result_data,
        .request_capacity = sizeof(request_data),
        .response_capacity = sizeof(result_data)};
    xlink_messaging_identity_t identity = {0};
    xlink_delivery_peer_t peer = {.node = ROBOT_HOST_NODE,
                                  .generation = ROBOT_HOST_GENERATION};
    const xlink_delivery_binding_t binding = {
        .context = &server,
        .receive = apply_limit,
        .local_endpoint = ROBOT_CONFIG_ENDPOINT,
        .peer_endpoint = ROBOT_HOST_ENDPOINT,
        .max_request = CONFIG_VALUE_BYTES,
        .max_response = CONFIG_VALUE_BYTES,
        .kind = XLINK_CANONICAL_REQUEST,
        .traffic_class = CONFIG_CLASS,
        .feedback_class = CONFIG_CLASS,
        .incoming = true};
    const xlink_delivery_config_t config = {
        .generation = ROBOT_CONFIG_GENERATION,
        .identity = &identity,
        .peers = &peer,
        .bindings = &binding,
        .history = &history,
        .send = copy_reply,
        .send_context = &server,
        .retry_us = CONFIG_RETRY_US,
        .retry_span_us = CONFIG_RETRY_SPAN_US,
        .residence_us = ROBOT_RPC_LEG_US,
        .result_hold_us = CONFIG_RETRY_SPAN_US,
        .domain = ROBOT_DOMAIN,
        .node = ROBOT_CONFIG_NODE,
        .peer_count = 1,
        .binding_count = 1,
        .history_count = 1,
        .max_attempts = 2};
    xlink_delivery_t engine = {0};
    xlink_canonical_record_t record;
    size_t work;
    const uint32_t arrival = ROBOT_RPC_HANDOFF_SLOT_US;
    if (xlink_delivery_init(&engine, &config, 0) != XLINK_OK ||
        offer(&engine, input, arrival, &record) != XLINK_OK ||
        xlink_delivery_step(&engine, arrival, 1, &work) != XLINK_OK ||
        work != 1 || server.writes != 1 ||
        xlink_delivery_resolve(&engine, server.token, 0, server.applied,
                               sizeof(server.applied), arrival) != XLINK_OK ||
        xlink_delivery_step(&engine, arrival, 1, &work) != XLINK_OK ||
        work != 1 || server.replies != 1) {
        return false;
    }
    /* A second, otherwise valid transaction competes for the sole retained
     * result. It must be refused before an application write or eviction. */
    record.identity.rpc.message_id ^= 1U;
    record.identity.rpc.transaction_id ^= 1U;
    if (xlink_delivery_ingress(&engine, &record, arrival + 1U) != XLINK_BUSY ||
        xlink_delivery_step(&engine, arrival + 1U, 1, &work) != XLINK_OK ||
        work != 0 || server.writes != 1) {
        return false;
    }
    server.copied_us = CONFIG_RETRY_INGRESS_US;
    return offer(&engine, retry, CONFIG_RETRY_INGRESS_US, &record) ==
               XLINK_DUPLICATE &&
           xlink_delivery_step(&engine, CONFIG_RETRY_INGRESS_US, 1, &work) ==
               XLINK_OK &&
           work == 1 && server.replies == 2 && server.writes == 1 &&
           xlink_delivery_close(&engine, CONFIG_RETRY_INGRESS_US) == XLINK_OK;
}
