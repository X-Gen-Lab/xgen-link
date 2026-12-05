/**
 * \file            reliable.c
 * \brief           Execute one retained RPC result across a lost local reply
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <xlink/messaging/delivery.h>

static xlink_delivery_t s_client, s_server;
static xlink_messaging_identity_t s_client_ids, s_server_ids;
static uint8_t s_pending_data[2], s_request_data[2], s_result_data[2];
static uint8_t s_client_data[2], s_server_data[2];
static xlink_delivery_token_t s_received;
static uint8_t s_adoptions, s_completions, s_replies;

static xlink_status_t ingress(void* context,
                              const xlink_canonical_record_t* record,
                              uint64_t now_us) {
    return xlink_delivery_ingress(context, record, now_us);
}

static xlink_messaging_local_t s_to_server = {
    .accept = ingress,
    .context = &s_server,
    .payload = s_server_data,
    .capacity = sizeof(s_server_data),
};
static xlink_messaging_local_t s_to_client = {
    .accept = ingress,
    .context = &s_client,
    .payload = s_client_data,
    .capacity = sizeof(s_client_data),
};

static xlink_status_t reply(void* context,
                            const xlink_canonical_record_t* record,
                            uint64_t deadline_us) {
    if (record->kind != XLINK_CANONICAL_RESPONSE || record->code != 7U ||
        record->identity.rpc.message_id != 0 ||
        record->identity.rpc.requester_generation != 7 ||
        record->identity.rpc.transaction_id != 0 ||
        record->payload_size != 2U || record->payload[0] != 0x91U ||
        record->payload[1] != 0x92U) {
        return XLINK_IO;
    }
    /* Simulate a completed lower-layer copy followed by loss. The cached
     * result must survive the loss and keep the server's original identity. */
    if (++s_replies == 1U) {
        return XLINK_OK;
    }
    return xlink_messaging_local_send(context, record, deadline_us);
}

static xlink_status_t receive(void* context, xlink_delivery_token_t token,
                              const uint8_t* payload, uint16_t size) {
    (void)context;
    if (size != 2U || payload[0] != 0x41U || payload[1] != 0x42U) {
        return XLINK_INVALID;
    }
    s_received = token;
    ++s_adoptions;
    return XLINK_OK;
}

static void complete(void* context, xlink_delivery_token_t token,
                     xlink_status_t status, uint8_t code,
                     const uint8_t* payload, uint16_t size) {
    (void)context;
    if (token.generation == 7 && token.id == 0 && status == XLINK_OK &&
        code == 7U && size == 2U && payload[0] == 0x91U &&
        payload[1] == 0x92U) {
        ++s_completions;
    } else {
        s_completions = UINT8_MAX;
    }
}

static xlink_delivery_peer_t s_client_peer = {.node = 21, .generation = 9};
static xlink_delivery_peer_t s_server_peer = {.node = 20, .generation = 7};
static xlink_delivery_pending_t s_pending = {
    .bytes = s_pending_data, .capacity = sizeof(s_pending_data)};
static xlink_delivery_history_t s_history = {
    .request = s_request_data,
    .response = s_result_data,
    .request_capacity = sizeof(s_request_data),
    .response_capacity = sizeof(s_result_data),
};
static const xlink_delivery_binding_t s_outgoing = {
    .complete = complete,
    .local_endpoint = 50,
    .peer_endpoint = 51,
    .kind = XLINK_CANONICAL_REQUEST,
    .traffic_class = 2,
    .feedback_class = 1,
    .max_request = 2,
    .max_response = 2,
};
static const xlink_delivery_binding_t s_incoming = {
    .receive = receive,
    .local_endpoint = 51,
    .peer_endpoint = 50,
    .kind = XLINK_CANONICAL_REQUEST,
    .traffic_class = 2,
    .feedback_class = 1,
    .max_request = 2,
    .max_response = 2,
    .incoming = true,
};
static const xlink_delivery_config_t s_client_config = {
    .generation = 7,
    .identity = &s_client_ids,
    .peers = &s_client_peer,
    .bindings = &s_outgoing,
    .pending = &s_pending,
    .send = xlink_messaging_local_send,
    .send_context = &s_to_server,
    .retry_us = 5,
    .retry_span_us = 25,
    .residence_us = 4,
    .result_hold_us = 10,
    .domain = 1,
    .node = 20,
    .peer_count = 1,
    .binding_count = 1,
    .pending_count = 1,
    .max_attempts = 3,
};
static const xlink_delivery_config_t s_server_config = {
    .generation = 9,
    .identity = &s_server_ids,
    .peers = &s_server_peer,
    .bindings = &s_incoming,
    .history = &s_history,
    .send = reply,
    .send_context = &s_to_client,
    .retry_us = 5,
    .retry_span_us = 25,
    .residence_us = 4,
    .result_hold_us = 10,
    .domain = 1,
    .node = 21,
    .peer_count = 1,
    .binding_count = 1,
    .history_count = 1,
    .max_attempts = 3,
};

static bool step_one(xlink_delivery_t* delivery, uint64_t now_us) {
    size_t worked;
    return xlink_delivery_step(delivery, now_us, 1, &worked) == XLINK_OK &&
           worked == 1;
}

int main(void) {
    xlink_delivery_token_t operation;
    uint8_t request[] = {0x41, 0x42};
    if (xlink_delivery_init(&s_client, &s_client_config, 0) != XLINK_OK ||
        xlink_delivery_init(&s_server, &s_server_config, 0) != XLINK_OK ||
        xlink_delivery_submit(&s_client, 0, request, sizeof(request), 40, 0,
                              &operation) != XLINK_OK) {
        return 1;
    }
    request[0] = 0;
    if (!step_one(&s_client, 0) ||
        xlink_messaging_local_step(&s_to_server, 1) != XLINK_OK ||
        s_adoptions != 0 || !step_one(&s_server, 1) || s_adoptions != 1) {
        return 2;
    }
    uint8_t result[] = {0x91, 0x92};
    if (xlink_delivery_resolve(&s_server, s_received, 7, result, sizeof(result),
                               2) != XLINK_OK) {
        return 3;
    }
    result[0] = 0;
    if (!step_one(&s_server, 2) || s_replies != 1 ||
        xlink_messaging_local_step(&s_to_client, 3) != XLINK_NOT_FOUND ||
        !step_one(&s_client, 5)) {
        return 4;
    }
    xlink_status_t duplicate = xlink_messaging_local_step(&s_to_server, 6);
    if ((duplicate != XLINK_OK && duplicate != XLINK_DUPLICATE) ||
        !step_one(&s_server, 6) || s_replies != 2 || s_adoptions != 1 ||
        xlink_messaging_local_step(&s_to_client, 7) != XLINK_OK ||
        s_completions != 1 ||
        xlink_delivery_cancel(&s_client, operation, 8) != XLINK_NOT_FOUND) {
        return 5;
    }
    if (xlink_delivery_close(&s_client, 8) != XLINK_OK ||
        xlink_delivery_close(&s_server, 8) != XLINK_OK) {
        return 6;
    }
    return 0;
}
