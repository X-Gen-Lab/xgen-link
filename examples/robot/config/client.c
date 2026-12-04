/**
 * \file            client.c
 * \brief           Linux commissioning client with one outstanding operation
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "../files.h"
#include "config.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    xlink_delivery_t engine;
    xlink_messaging_identity_t identity;
    xlink_delivery_peer_t peer;
    xlink_delivery_binding_t binding;
    xlink_delivery_config_t config;
    xlink_delivery_pending_t pending;
    xlink_delivery_token_t token;
    robot_config_wire_t* output;
    uint8_t pending_bytes[CONFIG_VALUE_BYTES];
    uint32_t copied_us;
    unsigned completions;
    uint16_t limit;
    bool confirmed;
} client_t;

static xlink_status_t copy_request(void* context,
                                   const xlink_canonical_record_t* record,
                                   uint64_t deadline_us) {
    client_t* client = context;
    return robot_config_encode(record, client->output, client->copied_us,
                               deadline_us);
}

static void complete(void* context, xlink_delivery_token_t token,
                     xlink_status_t status, uint8_t code,
                     const uint8_t* payload, uint16_t size) {
    client_t* client = context;
    ++client->completions;
    client->confirmed = token.generation == client->token.generation &&
                        token.id == client->token.id && status == XLINK_OK &&
                        code == 0 && size == CONFIG_VALUE_BYTES &&
                        robot_config_value(payload) == client->limit;
}

/* Each run creates a separately fenced reference deployment, so message and
 * transaction IDs start from zero. While live, every send uses this one slot.
 */
static bool start(client_t* client, uint16_t limit, uint32_t deadline_us,
                  robot_config_wire_t* wire) {
    if (limit == 0 || limit > CONFIG_LIMIT_MAX) {
        return false;
    }
    wire->size = 0;
    client->limit = limit;
    client->output = wire;
    client->peer = (xlink_delivery_peer_t){
        .node = ROBOT_CONFIG_NODE, .generation = ROBOT_CONFIG_GENERATION};
    client->pending =
        (xlink_delivery_pending_t){.bytes = client->pending_bytes,
                                   .capacity = sizeof(client->pending_bytes)};
    client->binding =
        (xlink_delivery_binding_t){.context = client,
                                   .complete = complete,
                                   .local_endpoint = ROBOT_HOST_ENDPOINT,
                                   .peer_endpoint = ROBOT_CONFIG_ENDPOINT,
                                   .max_request = CONFIG_VALUE_BYTES,
                                   .max_response = CONFIG_VALUE_BYTES,
                                   .kind = XLINK_CANONICAL_REQUEST,
                                   .traffic_class = CONFIG_CLASS,
                                   .feedback_class = CONFIG_CLASS};
    client->config =
        (xlink_delivery_config_t){.generation = ROBOT_HOST_GENERATION,
                                  .identity = &client->identity,
                                  .peers = &client->peer,
                                  .bindings = &client->binding,
                                  .pending = &client->pending,
                                  .send = copy_request,
                                  .send_context = client,
                                  .retry_us = CONFIG_RETRY_US,
                                  .retry_span_us = CONFIG_RETRY_SPAN_US,
                                  .residence_us = ROBOT_RPC_LEG_US,
                                  .result_hold_us = CONFIG_RETRY_SPAN_US,
                                  .domain = ROBOT_DOMAIN,
                                  .node = ROBOT_HOST_NODE,
                                  .peer_count = 1,
                                  .binding_count = 1,
                                  .pending_count = 1,
                                  .max_attempts = 2};
    const uint8_t payload[] = {(uint8_t)limit, (uint8_t)(limit >> 8U)};
    xlink_delivery_token_t extra;
    size_t work;
    return xlink_delivery_init(&client->engine, &client->config, 0) ==
               XLINK_OK &&
           xlink_delivery_submit(&client->engine, 0, payload, sizeof(payload),
                                 deadline_us, 0, &client->token) == XLINK_OK &&
           xlink_delivery_submit(&client->engine, 0, payload, sizeof(payload),
                                 deadline_us, 0, &extra) == XLINK_BUSY &&
           xlink_delivery_step(&client->engine, 0, 1, &work) == XLINK_OK &&
           work == 1 && wire->size != 0 && !client->completions;
}

static bool retry(client_t* client, robot_config_wire_t* second) {
    const robot_config_wire_t* first = client->output;
    client->output = second;
    client->copied_us = CONFIG_RETRY_US;
    uint64_t wake;
    size_t work;
    return xlink_delivery_next(&client->engine, 0, &wake) == XLINK_OK &&
           wake == CONFIG_RETRY_US &&
           xlink_delivery_step(&client->engine, wake - 1U, 1, &work) ==
               XLINK_OK &&
           work == 0 &&
           xlink_delivery_step(&client->engine, wake, 1, &work) == XLINK_OK &&
           work == 1 && second->size == first->size &&
           memcmp(second->bytes, first->bytes, first->size) == 0;
}

static bool finish(client_t* client, const robot_config_wire_t* reply,
                   uint32_t now_us) {
    xlink_canonical_record_t record;
    if (xlink_canonical_decode(reply->bytes, reply->size, &record) !=
            XLINK_OK ||
        record.kind != XLINK_CANONICAL_RESPONSE ||
        record.remaining_hops > CONFIG_HOPS ||
        xlink_delivery_ingress(&client->engine, &record, now_us) != XLINK_OK ||
        client->completions != 1 || !client->confirmed) {
        return false;
    }
    return xlink_delivery_ingress(&client->engine, &record, now_us) ==
               XLINK_NOT_FOUND &&
           xlink_delivery_close(&client->engine, now_us) == XLINK_OK &&
           client->completions == 1;
}

bool robot_config_request(uint16_t limit, uint32_t deadline_us,
                          robot_config_wire_t* output) {
    client_t client = {0};
    return start(&client, limit, deadline_us, output) &&
           xlink_delivery_close(&client.engine, 0) == XLINK_OK;
}

bool robot_config_verify(const robot_config_wire_t* request,
                         const robot_config_wire_t* reply, uint32_t now_us) {
    xlink_canonical_record_t original;
    robot_config_wire_t emitted;
    client_t client = {0};
    if (xlink_canonical_decode(request->bytes, request->size, &original) !=
            XLINK_OK ||
        original.kind != XLINK_CANONICAL_REQUEST ||
        original.remaining_hops > CONFIG_HOPS ||
        original.payload_size != CONFIG_VALUE_BYTES ||
        !start(&client, robot_config_value(original.payload),
               CONFIG_DEADLINE_US, &emitted)) {
        return false;
    }
    /* Align the issued hop envelope with the supplied capture. The original
     * request bytes and the pending RPC identity must otherwise match exactly.
     */
    for (unsigned hop = original.remaining_hops; hop < CONFIG_HOPS; ++hop) {
        xlink_canonical_hop_t info;
        if (xlink_canonical_inspect(emitted.bytes, emitted.size, &info) !=
                XLINK_OK ||
            xlink_canonical_forward(emitted.bytes, emitted.size, &info) !=
                XLINK_OK) {
            return false;
        }
    }
    return emitted.size == request->size &&
           memcmp(emitted.bytes, request->bytes, emitted.size) == 0 &&
           finish(&client, reply, now_us);
}

bool robot_config_client(uint16_t limit) {
    client_t client = {0};
    robot_config_wire_t first = {0}, second = {0}, reply;
    if (!start(&client, limit, CONFIG_DEADLINE_US, &first) ||
        !robot_write_record(stdout, first.bytes, first.size) ||
        !retry(&client, &second) ||
        !robot_write_record(stdout, second.bytes, second.size) ||
        robot_read_record(stdin, reply.bytes, sizeof(reply.bytes),
                          &reply.size) != 1 ||
        !finish(&client, &reply, CONFIG_REPLY_US)) {
        return false;
    }
    fprintf(stderr, "config client retries=1 completions=1 limit=%u\n",
            (unsigned)limit);
    return true;
}
