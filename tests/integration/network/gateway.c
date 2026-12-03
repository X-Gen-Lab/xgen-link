/**
 * \file            gateway.c
 * \brief           Settle one cross-domain proxy and replay its retained reply
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <xlink/network/gateway.h>

static xlink_gateway_t s_gateway;
static xlink_delivery_t s_upstream, s_downstream;
static xlink_messaging_identity_t s_up_ids, s_down_ids;
static uint64_t s_now;
static uint8_t s_authorizations, s_requests, s_results;
static uint8_t s_request_bytes[2], s_result_bytes[2], s_pending_bytes[2],
    s_association_bytes[2];

static uint64_t clock_us(void* context) {
    (void)context;
    return s_now;
}

static xlink_status_t authorize(void* context, xlink_delivery_token_t token,
                                const uint8_t* payload, uint16_t size,
                                uint64_t now, uint64_t* deadline) {
    (void)context;
    if (token.generation != 9 || size != 2 || payload[0] != 0x41 ||
        payload[1] != 0x42 || now != s_now) {
        return XLINK_DENIED;
    }
    ++s_authorizations;
    *deadline = 50;
    return XLINK_OK;
}

static xlink_status_t send_down(void* context,
                                const xlink_canonical_record_t* record,
                                uint64_t deadline) {
    (void)context;
    if (deadline != s_now + 4U || record->kind != XLINK_CANONICAL_REQUEST ||
        record->domain != 2 || record->source != 31 ||
        record->source_endpoint != 60 || record->source_generation != 12 ||
        record->destination != 99 || record->destination_endpoint != 61 ||
        record->target_generation != 19 || record->identity.rpc.message_id ||
        record->identity.rpc.transaction_id ||
        record->identity.rpc.requester_generation != 12 ||
        record->payload_size != 2 || record->payload[0] != 0x41 ||
        record->payload[1] != 0x42) {
        return XLINK_IO;
    }
    ++s_requests;
    return XLINK_OK;
}

static xlink_status_t send_up(void* context,
                              const xlink_canonical_record_t* record,
                              uint64_t deadline) {
    (void)context;
    if (deadline != s_now + 4U || record->kind != XLINK_CANONICAL_RESPONSE ||
        record->domain != 1 || record->source != 21 ||
        record->source_endpoint != 51 || record->source_generation != 9 ||
        record->destination != 20 || record->destination_endpoint != 50 ||
        record->target_generation != 7 || record->identity.rpc.message_id ||
        record->identity.rpc.transaction_id != 0x52 ||
        record->identity.rpc.requester_generation != 7 || record->code != 7 ||
        record->payload_size != 2 || record->payload[0] != 0x91 ||
        record->payload[1] != 0x92) {
        return XLINK_IO;
    }
    /* The upstream client loses its first copied reply. Its retry arrives
     * with the original identities and must reuse the replay cache. */
    ++s_results;
    return XLINK_OK;
}

static const xlink_gateway_edge_t s_edge = {
    .upstream = {.domain = 1, .node = 21, .endpoint = 51},
    .downstream = {.domain = 2, .node = 99, .endpoint = 61},
    .rank = 1,
};
static const xlink_gateway_rule_t s_rule = {
    .gateway = &s_gateway,
    .upstream = &s_upstream,
    .downstream = &s_downstream,
    .admit = authorize,
    .max_downstream_us = 30,
    .upstream_reply_us = 5,
};
static xlink_gateway_slot_t s_association = {
    .response = s_association_bytes,
    .response_capacity = sizeof(s_association_bytes),
};
static const xlink_gateway_config_t s_proxy = {
    .edges = &s_edge,
    .rules = &s_rule,
    .slots = &s_association,
    .now = clock_us,
    .edge_count = 1,
    .rule_count = 1,
    .slot_count = 1,
};

static xlink_delivery_peer_t s_up_peer = {.node = 20, .generation = 7};
static xlink_delivery_peer_t s_down_peer = {.node = 99, .generation = 19};
static xlink_delivery_history_t s_history = {
    .request = s_request_bytes,
    .response = s_result_bytes,
    .request_capacity = sizeof(s_request_bytes),
    .response_capacity = sizeof(s_result_bytes),
};
static xlink_delivery_pending_t s_pending = {
    .bytes = s_pending_bytes,
    .capacity = sizeof(s_pending_bytes),
};
static const xlink_delivery_binding_t s_up_binding = {
    .context = (void*)&s_rule,
    .receive = xlink_gateway_receive,
    .local_endpoint = 51,
    .peer_endpoint = 50,
    .kind = XLINK_CANONICAL_REQUEST,
    .traffic_class = 2,
    .feedback_class = 1,
    .max_request = 2,
    .max_response = 2,
    .incoming = true,
};
static const xlink_delivery_binding_t s_down_binding = {
    .context = (void*)&s_rule,
    .complete = xlink_gateway_complete,
    .local_endpoint = 60,
    .peer_endpoint = 61,
    .kind = XLINK_CANONICAL_REQUEST,
    .traffic_class = 2,
    .feedback_class = 1,
    .max_request = 2,
    .max_response = 2,
};
static const xlink_delivery_config_t s_up_config = {
    .generation = 9,
    .identity = &s_up_ids,
    .peers = &s_up_peer,
    .bindings = &s_up_binding,
    .history = &s_history,
    .send = send_up,
    .retry_us = 5,
    .retry_span_us = 30,
    .residence_us = 4,
    .result_hold_us = 10,
    .domain = 1,
    .node = 21,
    .peer_count = 1,
    .binding_count = 1,
    .history_count = 1,
    .max_attempts = 3,
};
static const xlink_delivery_config_t s_down_config = {
    .generation = 12,
    .identity = &s_down_ids,
    .peers = &s_down_peer,
    .bindings = &s_down_binding,
    .pending = &s_pending,
    .send = send_down,
    .retry_us = 5,
    .retry_span_us = 30,
    .residence_us = 4,
    .result_hold_us = 10,
    .domain = 2,
    .node = 31,
    .peer_count = 1,
    .binding_count = 1,
    .pending_count = 1,
    .max_attempts = 3,
};

static bool step_delivery(xlink_delivery_t* delivery, uint64_t now) {
    size_t worked;
    s_now = now;
    return xlink_delivery_step(delivery, now, 1, &worked) == XLINK_OK &&
           worked == 1;
}

int main(void) {
    if (xlink_delivery_init(&s_upstream, &s_up_config, 0) != XLINK_OK ||
        xlink_delivery_init(&s_downstream, &s_down_config, 0) != XLINK_OK ||
        xlink_gateway_init(&s_gateway, &s_proxy) != XLINK_OK) {
        return 1;
    }

    const uint8_t payload[] = {0x41, 0x42};
    const xlink_canonical_record_t request = {
        .source_generation = 7,
        .target_generation = 9,
        .identity.rpc = {.message_id = 0x51,
                         .requester_generation = 7,
                         .transaction_id = 0x52},
        .payload = payload,
        .payload_size = sizeof(payload),
        .domain = 1,
        .source = 20,
        .destination = 21,
        .source_endpoint = 50,
        .destination_endpoint = 51,
        .kind = XLINK_CANONICAL_REQUEST,
        .traffic_class = 2,
    };
    if (xlink_delivery_ingress(&s_upstream, &request, 1) != XLINK_OK ||
        !step_delivery(&s_upstream, 1) || s_authorizations != 1 ||
        !step_delivery(&s_downstream, 2) || s_requests != 1 ||
        xlink_delivery_ingress(&s_upstream, &request, 3) != XLINK_DUPLICATE) {
        return 2;
    }

    uint8_t result[] = {0x91, 0x92};
    const xlink_canonical_record_t reply = {
        .source_generation = 19,
        .target_generation = 12,
        .identity.rpc = {.message_id = 0x71, .requester_generation = 12},
        .payload = result,
        .payload_size = sizeof(result),
        .domain = 2,
        .source = 99,
        .destination = 31,
        .source_endpoint = 61,
        .destination_endpoint = 60,
        .kind = XLINK_CANONICAL_RESPONSE,
        .traffic_class = 1,
        .code = 7,
    };
    s_now = 4;
    if (xlink_delivery_ingress(&s_downstream, &reply, s_now) != XLINK_OK) {
        return 3;
    }
    result[0] = 0;
    size_t worked;
    if (xlink_gateway_step(&s_gateway, 1, &worked) != XLINK_OK || worked != 1 ||
        !step_delivery(&s_upstream, 4) || s_results != 1 ||
        xlink_delivery_ingress(&s_upstream, &request, 5) != XLINK_DUPLICATE ||
        !step_delivery(&s_upstream, 5) || s_results != 2 ||
        s_authorizations != 1 || s_requests != 1) {
        return 4;
    }
    if (xlink_gateway_close(&s_gateway) != XLINK_OK ||
        xlink_delivery_close(&s_upstream, 5) != XLINK_OK ||
        xlink_delivery_close(&s_downstream, 5) != XLINK_OK) {
        return 5;
    }
    return 0;
}
