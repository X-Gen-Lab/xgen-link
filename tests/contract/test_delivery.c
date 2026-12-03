/**
 * \file            test_delivery.c
 * \brief           Loss, backpressure and lifetime contracts for M4
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/messaging/delivery.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr);         \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_canonical_record_t frame;
    xlink_delivery_token_t token;
    uint8_t copied[8];
    unsigned sends;
    unsigned calls;
    unsigned terminals;
    xlink_status_t status;
    uint8_t code;
    uint8_t result;
    bool blocked;
} observer_t;

static xlink_status_t send(void* context, const xlink_canonical_record_t* frame,
                           uint64_t deadline_us) {
    observer_t* observer = context;
    if (observer->blocked) {
        return XLINK_BUSY;
    }
    if (frame->payload_size > sizeof(observer->copied) || !deadline_us) {
        return XLINK_INVALID;
    }
    observer->frame = *frame;
    if (frame->payload_size) {
        memcpy(observer->copied, frame->payload, frame->payload_size);
        observer->frame.payload = observer->copied;
    }
    ++observer->sends;
    return XLINK_OK;
}

static xlink_status_t receive(void* context, xlink_delivery_token_t token,
                              const uint8_t* payload, uint16_t size) {
    observer_t* observer = context;
    if (observer->blocked) {
        return XLINK_BUSY;
    }
    if (size != 1 || *payload != 7) {
        return XLINK_INVALID;
    }
    observer->token = token;
    ++observer->calls;
    return XLINK_OK;
}

static void complete(void* context, xlink_delivery_token_t token,
                     xlink_status_t status, uint8_t code,
                     const uint8_t* payload, uint16_t size) {
    observer_t* observer = context;
    observer->token = token;
    observer->status = status;
    observer->code = code;
    observer->result = size ? payload[0] : 0;
    ++observer->terminals;
}

typedef struct {
    observer_t wire;
    observer_t app;
    xlink_messaging_identity_t identity;
    xlink_delivery_t state;
    xlink_delivery_peer_t peer;
    xlink_delivery_binding_t binding;
    xlink_delivery_config_t config;
    xlink_delivery_pending_t pending;
    xlink_delivery_history_t history;
    uint8_t pending_data[8];
    uint8_t request_data[8];
    uint8_t response_data[8];
} node_t;

static xlink_status_t setup(node_t* node, bool incoming, uint8_t kind,
                            uint8_t stage, uint64_t generation,
                            uint64_t peer_generation, uint64_t now) {
    node->peer = (xlink_delivery_peer_t){.generation = peer_generation,
                                         .node = incoming ? 10 : 11};
    node->binding = (xlink_delivery_binding_t){
        .context = &node->app,
        .receive = incoming ? receive : NULL,
        .complete = incoming ? NULL : complete,
        .local_endpoint = incoming ? 21 : 20,
        .peer_endpoint = incoming ? 20 : 21,
        .max_request = 8,
        .max_response = kind == XLINK_CANONICAL_REQUEST ? 8 : 0,
        .kind = kind,
        .traffic_class = 2,
        .feedback_class = 1,
        .ack_stage = stage,
        .incoming = incoming,
    };
    node->pending =
        (xlink_delivery_pending_t){.bytes = node->pending_data, .capacity = 8};
    node->history = (xlink_delivery_history_t){
        .request = node->request_data,
        .response = node->response_data,
        .request_capacity = 8,
        .response_capacity = 8,
    };
    node->config = (xlink_delivery_config_t){
        .generation = generation,
        .identity = &node->identity,
        .peers = &node->peer,
        .bindings = &node->binding,
        .pending = &node->pending,
        .history = &node->history,
        .send = send,
        .send_context = &node->wire,
        .retry_us = 5,
        .retry_span_us = 20,
        .residence_us = 5,
        .result_hold_us = 40,
        .domain = 1,
        .node = incoming ? 11 : 10,
        .peer_count = 1,
        .binding_count = 1,
        .pending_count = incoming ? 0 : 1,
        .history_count = incoming ? 1 : 0,
        .max_attempts = 3,
    };
    return xlink_delivery_init(&node->state, &node->config, now);
}

static int step(node_t* node, uint64_t now, size_t expected) {
    size_t work = 99;
    CHECK(xlink_delivery_step(&node->state, now, 8, &work) == XLINK_OK);
    CHECK(work == expected);
    return 0;
}

static int rpc(void) {
    node_t client = {0};
    node_t server = {0};
    CHECK(setup(&client, false, XLINK_CANONICAL_REQUEST, 0, 7, 9, 0) ==
          XLINK_OK);
    CHECK(setup(&server, true, XLINK_CANONICAL_REQUEST, 0, 9, 7, 0) ==
          XLINK_OK);
    xlink_delivery_token_t operation = {0};
    uint8_t request = 7;
    CHECK(xlink_delivery_submit(&client.state, 0, &request, 1, 100, 0,
                                &operation) == XLINK_OK);
    CHECK(operation.generation == 7 && operation.id == 0);
    request = 6;
    client.wire.blocked = true;
    CHECK(step(&client, 0, 1) == 0 && !client.wire.sends);
    CHECK(step(&client, 1, 0) == 0);
    client.wire.blocked = false;
    CHECK(step(&client, 5, 1) == 0 && client.wire.sends == 1);
    xlink_canonical_record_t record = client.wire.frame;
    CHECK(record.payload[0] == 7 && record.identity.rpc.message_id == 0 &&
          record.identity.rpc.transaction_id == 0);
    CHECK(xlink_delivery_ingress(&server.state, &record, 6) == XLINK_OK);
    CHECK(!server.app.calls);
    CHECK(step(&server, 6, 1) == 0 && server.app.calls == 1);
    CHECK(xlink_delivery_ingress(&server.state, &record, 7) == XLINK_DUPLICATE);
    CHECK(xlink_delivery_rebind_peer(&server.state, 0, 8, 7) == XLINK_BUSY);
    uint8_t changed = 8;
    xlink_canonical_record_t conflict = record;
    conflict.payload = &changed;
    CHECK(xlink_delivery_ingress(&server.state, &conflict, 7) == XLINK_DENIED);
    conflict = record;
    ++conflict.identity.rpc.message_id;
    CHECK(xlink_delivery_ingress(&server.state, &conflict, 7) == XLINK_DENIED);
    conflict = record;
    ++conflict.identity.rpc.message_id;
    ++conflict.identity.rpc.transaction_id;
    CHECK(xlink_delivery_ingress(&server.state, &conflict, 7) == XLINK_BUSY);
    uint8_t response = 42;
    CHECK(xlink_delivery_resolve(&server.state, server.app.token, 17, &response,
                                 1, 8) == XLINK_OK);
    response = 0;
    CHECK(step(&server, 8, 1) == 0 && server.wire.sends == 1);
    xlink_canonical_record_t dropped = server.wire.frame;
    CHECK(dropped.code == 17 && dropped.payload[0] == 42);
    CHECK(step(&client, 10, 1) == 0 && client.wire.sends == 2);
    CHECK(xlink_delivery_ingress(&server.state, &client.wire.frame, 10) ==
          XLINK_DUPLICATE);
    CHECK(step(&server, 10, 1) == 0 && server.wire.sends == 2);
    CHECK(server.app.calls == 1 &&
          server.wire.frame.identity.rpc.message_id ==
              dropped.identity.rpc.message_id &&
          server.wire.frame.payload[0] == 42);
    xlink_canonical_record_t wrong = server.wire.frame;
    ++wrong.source_generation;
    CHECK(xlink_delivery_ingress(&client.state, &wrong, 10) == XLINK_DENIED);
    CHECK(xlink_delivery_ingress(&client.state, &server.wire.frame, 11) ==
          XLINK_OK);
    CHECK(client.app.terminals == 1 && client.app.status == XLINK_OK &&
          client.app.code == 17 && client.app.result == 42);
    CHECK(xlink_delivery_ingress(&client.state, &server.wire.frame, 11) ==
          XLINK_NOT_FOUND);
    CHECK(xlink_delivery_ingress(&server.state, &conflict, 48) == XLINK_BUSY);
    CHECK(xlink_delivery_ingress(&server.state, &conflict, 49) == XLINK_OK);
    CHECK(xlink_delivery_resolve(&server.state, server.app.token, 0, NULL, 0,
                                 49) == XLINK_NOT_FOUND);
    CHECK(xlink_delivery_rebind_peer(&server.state, 0, 8, 49) == XLINK_OK);
    CHECK(xlink_delivery_ingress(&server.state, &record, 50) == XLINK_DENIED);
    CHECK(xlink_delivery_close(&server.state, 51) == XLINK_OK);
    CHECK(xlink_delivery_close(&client.state, 51) == XLINK_OK);
    return 0;
}

static int event(void) {
    node_t client = {0};
    node_t server = {0};
    CHECK(setup(&client, false, XLINK_CANONICAL_EVENT,
                XLINK_CANONICAL_DELIVERED, 17, 19, 0) == XLINK_OK);
    CHECK(setup(&server, true, XLINK_CANONICAL_EVENT, XLINK_CANONICAL_DELIVERED,
                19, 17, 0) == XLINK_OK);
    xlink_delivery_token_t token = {0};
    const uint8_t payload = 7;
    CHECK(xlink_delivery_submit(&client.state, 0, &payload, 1, 20, 0, &token) ==
          XLINK_OK);
    CHECK(step(&client, 0, 1) == 0);
    CHECK(xlink_delivery_ingress(&server.state, &client.wire.frame, 0) ==
          XLINK_OK);
    server.app.blocked = true;
    CHECK(step(&server, 0, 1) == 0 && server.wire.sends == 0);
    server.app.blocked = false;
    CHECK(step(&server, 5, 1) == 0);
    CHECK(step(&server, 5, 1) == 0 && server.app.calls == 1 &&
          server.wire.sends == 1);
    xlink_canonical_record_t weak = server.wire.frame;
    weak.code = XLINK_CANONICAL_RECEIVED;
    CHECK(xlink_delivery_ingress(&client.state, &weak, 5) == XLINK_OK &&
          client.app.terminals == 0);
    ++weak.identity.ack.reference;
    CHECK(xlink_delivery_ingress(&client.state, &weak, 5) == XLINK_NOT_FOUND);
    CHECK(step(&client, 5, 1) == 0 && client.wire.sends == 2);
    CHECK(xlink_delivery_ingress(&server.state, &client.wire.frame, 5) ==
          XLINK_DUPLICATE);
    CHECK(step(&server, 5, 1) == 0 && server.wire.sends == 2 &&
          server.app.calls == 1);
    CHECK(xlink_delivery_ingress(&client.state, &server.wire.frame, 20) ==
          XLINK_TIMEOUT);
    CHECK(client.app.terminals == 0);
    CHECK(step(&client, 20, 1) == 0 && client.app.terminals == 1 &&
          client.app.status == XLINK_TIMEOUT);
    CHECK(xlink_delivery_cancel(&client.state, token, 20) == XLINK_NOT_FOUND);
    CHECK(xlink_delivery_submit(&client.state, 0, &payload, 1, 40, 20,
                                &token) == XLINK_OK);
    CHECK(token.id == 1 &&
          xlink_delivery_cancel(&client.state, token, 21) == XLINK_OK);
    CHECK(client.app.terminals == 2 && client.app.status == XLINK_CANCELLED);
    return 0;
}

static int feedback_and_wakeups(void) {
    node_t client = {0};
    node_t server = {0};
    const uint8_t stage = XLINK_CANONICAL_RECEIVED;
    CHECK(setup(&client, false, XLINK_CANONICAL_EVENT, stage, 17, 19, 0) ==
          XLINK_OK);
    CHECK(setup(&server, true, XLINK_CANONICAL_EVENT, stage, 19, 17, 0) ==
          XLINK_OK);
    uint64_t wake = 99;
    CHECK(xlink_delivery_next(&client.state, 0, &wake) == XLINK_NOT_FOUND &&
          wake == 99);
    xlink_delivery_token_t token;
    const uint8_t payload = 7;
    CHECK(xlink_delivery_submit(&client.state, 0, &payload, 1, 50, 0, &token) ==
          XLINK_OK);
    CHECK(xlink_delivery_next(&client.state, 0, &wake) == XLINK_OK && !wake);
    CHECK(xlink_delivery_next(&client.state, 5, &wake) == XLINK_OK &&
          wake == 5);
    CHECK(step(&client, 0, 1) == 0 && client.wire.sends == 1);
    CHECK(xlink_delivery_ingress(&server.state, &client.wire.frame, 0) ==
          XLINK_OK);
    server.wire.blocked = true;
    CHECK(step(&server, 0, 1) == 0 && server.app.calls == 0);
    CHECK(xlink_delivery_next(&server.state, 0, &wake) == XLINK_OK && !wake);
    CHECK(step(&server, 5, 1) == 0 && server.app.calls == 1);
    server.wire.blocked = false;
    CHECK(step(&server, 5, 1) == 0 && server.wire.sends == 1);
    CHECK(server.wire.frame.code == stage);
    CHECK(step(&client, 5, 1) == 0 && client.wire.sends == 2);
    CHECK(step(&client, 10, 1) == 0 && client.wire.sends == 3);
    CHECK(step(&client, 15, 0) == 0 && client.wire.sends == 3);
    CHECK(xlink_delivery_next(&client.state, 15, &wake) == XLINK_OK &&
          wake == 50);
    CHECK(xlink_delivery_ingress(&client.state, &server.wire.frame, 49) ==
          XLINK_OK);
    CHECK(client.app.terminals == 1 && client.app.status == XLINK_OK &&
          client.app.code == stage);
    CHECK(step(&client, 50, 0) == 0 && client.app.terminals == 1);
    CHECK(xlink_delivery_next(&client.state, 50, &wake) == XLINK_NOT_FOUND &&
          wake == 50);
    return 0;
}

static int generation_and_storage(void) {
    node_t client = {0};
    node_t server = {0};
    const uint8_t value = 7;
    xlink_delivery_token_t old, current;
    CHECK(setup(&client, false, XLINK_CANONICAL_REQUEST, 0, 7, 9, 0) ==
          XLINK_OK);
    CHECK(xlink_delivery_submit(&client.state, 0, &value, 1, 5, 0, &old) ==
          XLINK_OK);
    CHECK(step(&client, 0, 1) == 0);
    CHECK(xlink_delivery_close(&client.state, 1) == XLINK_OK);
    CHECK(client.app.terminals == 1 && client.app.status == XLINK_CANCELLED);
    client.identity = (xlink_messaging_identity_t){0};
    CHECK(setup(&client, false, XLINK_CANONICAL_REQUEST, 0, 8, 9, 1) ==
          XLINK_OK);
    CHECK(xlink_delivery_submit(&client.state, 0, &value, 1, 5, 1, &current) ==
          XLINK_OK);
    CHECK(current.id == old.id && current.generation != old.generation);
    CHECK(xlink_delivery_cancel(&client.state, old, 1) == XLINK_NOT_FOUND);
    xlink_canonical_record_t reply = {
        .kind = XLINK_CANONICAL_RESPONSE,
        .source_generation = 9,
        .target_generation = 8,
        .source = 11,
        .destination = 10,
        .source_endpoint = 21,
        .destination_endpoint = 20,
        .domain = 1,
        .traffic_class = 1,
        .identity.rpc = {.requester_generation = 8, .transaction_id = 0},
    };
    CHECK(xlink_delivery_ingress(&client.state, &reply, 1) == XLINK_NOT_FOUND);
    CHECK(step(&client, 1, 1) == 0);
    reply.target_generation = 7;
    CHECK(xlink_delivery_ingress(&client.state, &reply, 2) == XLINK_DENIED);
    reply.target_generation = 8;
    reply.identity.rpc.requester_generation = 7;
    CHECK(xlink_delivery_ingress(&client.state, &reply, 2) == XLINK_DENIED);
    reply.identity.rpc.requester_generation = 8;
    ++reply.source_endpoint;
    CHECK(xlink_delivery_ingress(&client.state, &reply, 3) == XLINK_DENIED);
    --reply.source_endpoint;
    CHECK(xlink_delivery_ingress(&client.state, &reply, 4) == XLINK_OK);
    CHECK(client.app.terminals == 2 && client.app.status == XLINK_OK);
    CHECK(xlink_delivery_ingress(&client.state, &reply, 4) == XLINK_NOT_FOUND);

    CHECK(setup(&server, true, XLINK_CANONICAL_REQUEST, 0, 9, 8, 0) ==
          XLINK_OK);
    CHECK(xlink_delivery_close(&server.state, 0) == XLINK_OK);
    server.history.phase = 123;
    server.history.response = &server.request_data[7];
    server.history.response_capacity = 1;
    CHECK(xlink_delivery_init(&server.state, &server.config, 1) ==
          XLINK_INVALID);
    CHECK(server.history.phase == 123 && server.state.config == NULL);
    server.history.response = server.response_data;
    server.history.response_capacity = 8;
    CHECK(xlink_delivery_init(&server.state, &server.config, 1) == XLINK_OK);
    return 0;
}

int main(void) {
    return rpc() || event() || feedback_and_wakeups() ||
           generation_and_storage();
}
