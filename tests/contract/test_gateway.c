/**
 * \file            test_gateway.c
 * \brief           Exercise a static RPC proxy using production delivery
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/network/gateway.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr);         \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_canonical_record_t record;
    uint8_t data;
    unsigned calls;
    xlink_status_t status;
} observed_t;

typedef struct {
    xlink_gateway_t gateway;
    xlink_gateway_rule_t rule;
    xlink_gateway_slot_t slot;
    xlink_gateway_config_t proxy;
    xlink_gateway_edge_t edge;
    xlink_delivery_t upstream;
    xlink_delivery_t downstream;
    xlink_delivery_config_t in;
    xlink_delivery_config_t out;
    xlink_delivery_binding_t service;
    xlink_delivery_binding_t client;
    xlink_messaging_identity_t up_identity;
    xlink_messaging_identity_t down_identity;
    xlink_delivery_peer_t caller;
    xlink_delivery_peer_t target;
    xlink_delivery_history_t history[3];
    xlink_delivery_pending_t pending;
    uint8_t request_data[3];
    uint8_t reply_data[3];
    uint8_t pending_data;
    uint8_t slot_data;
    observed_t returned;
    observed_t forwarded;
    uint64_t now;
    uint64_t deadline;
    unsigned denied;
} fixture_t;

static xlink_status_t send(void* context, const xlink_canonical_record_t* r,
                           uint64_t deadline) {
    observed_t* out = context;
    if (!deadline || r->payload_size > 1) {
        return XLINK_INVALID;
    }
    out->record = *r;
    out->data = r->payload_size ? *r->payload : 0;
    out->record.payload = r->payload_size ? &out->data : NULL;
    ++out->calls;
    return out->status;
}

static uint64_t clock_now(void* context) {
    return ((const fixture_t*)context)->now;
}

static xlink_status_t authorize(void* context, xlink_delivery_token_t token,
                                const uint8_t* data, uint16_t size,
                                uint64_t now, uint64_t* deadline) {
    fixture_t* f = context;
    if (token.generation != 7 || now != f->now || size != 1 || !data ||
        *data == 0xffU) {
        ++f->denied;
        return XLINK_DENIED;
    }
    *deadline = f->deadline;
    return XLINK_OK;
}

static int init(fixture_t* f) {
    f->now = 10;
    f->deadline = 80;
    f->down_identity.next_message_id = 100;
    f->edge = (xlink_gateway_edge_t){
        .upstream = {1, 20, 21}, .downstream = {2, 40, 41}, .rank = 1};
    f->rule = (xlink_gateway_rule_t){.gateway = &f->gateway,
                                     .upstream = &f->upstream,
                                     .downstream = &f->downstream,
                                     .admit = authorize,
                                     .context = f,
                                     .max_downstream_us = 20,
                                     .upstream_reply_us = 10};
    f->slot = (xlink_gateway_slot_t){.response = &f->slot_data,
                                     .response_capacity = 1};
    f->proxy = (xlink_gateway_config_t){.edges = &f->edge,
                                        .rules = &f->rule,
                                        .slots = &f->slot,
                                        .now = clock_now,
                                        .clock_context = f,
                                        .edge_count = 1,
                                        .rule_count = 1,
                                        .slot_count = 1};
    for (unsigned i = 0; i < 3; ++i) {
        f->history[i] =
            (xlink_delivery_history_t){.request = &f->request_data[i],
                                       .response = &f->reply_data[i],
                                       .request_capacity = 1,
                                       .response_capacity = 1};
    }
    f->service = (xlink_delivery_binding_t){.context = &f->rule,
                                            .receive = xlink_gateway_receive,
                                            .local_endpoint = 21,
                                            .peer_endpoint = 11,
                                            .max_request = 1,
                                            .max_response = 1,
                                            .kind = XLINK_CANONICAL_REQUEST,
                                            .incoming = true,
                                            .traffic_class = 2,
                                            .feedback_class = 2};
    f->caller = (xlink_delivery_peer_t){.generation = 5, .node = 10};
    f->in = (xlink_delivery_config_t){.generation = 7,
                                      .identity = &f->up_identity,
                                      .peers = &f->caller,
                                      .bindings = &f->service,
                                      .history = f->history,
                                      .send = send,
                                      .send_context = &f->returned,
                                      .retry_us = 4,
                                      .retry_span_us = 40,
                                      .residence_us = 10,
                                      .result_hold_us = 10,
                                      .domain = 1,
                                      .node = 20,
                                      .peer_count = 1,
                                      .binding_count = 1,
                                      .history_count = 3,
                                      .max_attempts = 3};
    f->client = (xlink_delivery_binding_t){.context = &f->rule,
                                           .complete = xlink_gateway_complete,
                                           .local_endpoint = 31,
                                           .peer_endpoint = 41,
                                           .max_request = 1,
                                           .max_response = 1,
                                           .kind = XLINK_CANONICAL_REQUEST,
                                           .traffic_class = 2,
                                           .feedback_class = 2};
    f->pending =
        (xlink_delivery_pending_t){.bytes = &f->pending_data, .capacity = 1};
    f->target = (xlink_delivery_peer_t){.generation = 13, .node = 40};
    f->out = (xlink_delivery_config_t){.generation = 11,
                                       .identity = &f->down_identity,
                                       .peers = &f->target,
                                       .bindings = &f->client,
                                       .pending = &f->pending,
                                       .send = send,
                                       .send_context = &f->forwarded,
                                       .retry_us = 4,
                                       .retry_span_us = 40,
                                       .residence_us = 10,
                                       .result_hold_us = 10,
                                       .domain = 2,
                                       .node = 30,
                                       .peer_count = 1,
                                       .binding_count = 1,
                                       .pending_count = 1,
                                       .max_attempts = 3};
    CHECK(xlink_delivery_init(&f->upstream, &f->in, f->now) == XLINK_OK);
    CHECK(xlink_delivery_init(&f->downstream, &f->out, f->now) == XLINK_OK);
    return 0;
}

static xlink_canonical_record_t request(uint64_t id, const uint8_t* data) {
    return (xlink_canonical_record_t){.source_generation = 5,
                                      .target_generation = 7,
                                      .identity.rpc = {id, 5, id},
                                      .payload = data,
                                      .payload_size = 1,
                                      .domain = 1,
                                      .source = 10,
                                      .destination = 20,
                                      .source_endpoint = 11,
                                      .destination_endpoint = 21,
                                      .kind = XLINK_CANONICAL_REQUEST,
                                      .traffic_class = 2};
}

static xlink_canonical_record_t response(uint64_t tx, const uint8_t* data) {
    return (xlink_canonical_record_t){.source_generation = 13,
                                      .target_generation = 11,
                                      .identity.rpc = {55, 11, tx},
                                      .payload = data,
                                      .payload_size = 1,
                                      .domain = 2,
                                      .source = 40,
                                      .destination = 30,
                                      .source_endpoint = 41,
                                      .destination_endpoint = 31,
                                      .kind = XLINK_CANONICAL_RESPONSE,
                                      .traffic_class = 2,
                                      .code = 23};
}

static int check_graph(void) {
    xlink_gateway_edge_t edges[] = {{{1, 1, 1}, {2, 1, 1}, 2},
                                    {{2, 1, 1}, {3, 1, 1}, 1}};
    CHECK(xlink_gateway_check_edges(edges, 2) == XLINK_OK);
    edges[1].downstream = edges[0].upstream;
    CHECK(xlink_gateway_check_edges(edges, 2) == XLINK_DENIED);
    edges[1].downstream = (xlink_gateway_address_t){3, 1, 1};
    edges[1].rank = 2;
    CHECK(xlink_gateway_check_edges(edges, 2) == XLINK_DENIED);
    edges[1].rank = 0;
    CHECK(xlink_gateway_check_edges(edges, 2) == XLINK_INVALID);
    return 0;
}

static int check_relay(void) {
    fixture_t f = {0};
    CHECK(init(&f) == 0);
    f.edge.downstream.endpoint = 42;
    CHECK(xlink_gateway_init(&f.gateway, &f.proxy) == XLINK_DENIED);
    f.edge.downstream.endpoint = 41;
    f.slot.response_capacity = 0;
    CHECK(xlink_gateway_init(&f.gateway, &f.proxy) == XLINK_NO_SPACE);
    f.slot.response_capacity = 1;
    f.slot.response = (uint8_t*)&f.slot;
    CHECK(xlink_gateway_init(&f.gateway, &f.proxy) == XLINK_INVALID);
    f.slot.response = &f.slot_data;
    CHECK(xlink_gateway_init(&f.gateway, &f.proxy) == XLINK_OK);
    const uint8_t one = 17;
    CHECK(xlink_gateway_receive(&f.rule, (xlink_delivery_token_t){7, 0}, &one,
                                1) == XLINK_DENIED);
    xlink_canonical_record_t first = request(47, &one);
    CHECK(xlink_delivery_ingress(&f.upstream, &first, f.now) == XLINK_OK);
    CHECK(xlink_delivery_ingress(&f.upstream, &first, f.now) ==
          XLINK_DUPLICATE);
    size_t worked;
    CHECK(xlink_delivery_step(&f.upstream, f.now, 1, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(xlink_delivery_step(&f.downstream, f.now, 1, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(f.forwarded.calls == 1 && f.forwarded.data == one &&
          f.forwarded.record.source_generation == 11 &&
          f.forwarded.record.target_generation == 13 &&
          f.forwarded.record.identity.rpc.message_id == 100 &&
          f.forwarded.record.identity.rpc.transaction_id == 0 &&
          f.forwarded.record.domain == 2 && f.forwarded.record.source == 30 &&
          f.forwarded.record.destination == 40 && f.pending.deadline_us == 30);

    const uint8_t two = 18;
    xlink_canonical_record_t second = request(48, &two);
    f.now = 11;
    CHECK(xlink_delivery_ingress(&f.upstream, &second, f.now) == XLINK_OK);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          worked == 1 && f.down_identity.next_message_id == 101);
    uint8_t bytes = 99;
    xlink_canonical_record_t result = response(0, &bytes);
    result.source_generation = 12;
    CHECK(xlink_delivery_ingress(&f.downstream, &result, f.now) ==
          XLINK_DENIED);
    result.source_generation = 13;
    CHECK(xlink_delivery_ingress(&f.downstream, &result, f.now) == XLINK_OK);
    bytes = 0;
    CHECK(xlink_gateway_step(&f.gateway, 1, &worked) == XLINK_OK &&
          worked == 1 && f.returned.calls == 0);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.returned.calls == 1 && f.returned.data == 99);
    uint64_t reply = f.returned.record.identity.rpc.message_id;
    CHECK(f.returned.record.identity.rpc.requester_generation == 5 &&
          f.returned.record.identity.rpc.transaction_id == 47 &&
          f.returned.record.code == 23 && f.returned.record.domain == 1);

    f.now = 13;
    CHECK(xlink_delivery_ingress(&f.upstream, &first, f.now) ==
          XLINK_DUPLICATE);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.returned.calls == 2 && f.returned.data == 99 &&
          f.returned.record.identity.rpc.message_id == reply &&
          f.down_identity.next_message_id == 101);
    f.now = 15;
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.down_identity.next_message_id == 102);
    CHECK(xlink_gateway_close(&f.gateway) == XLINK_BUSY);
    CHECK(xlink_gateway_step(&f.gateway, 1, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(xlink_gateway_step(&f.gateway, 1, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.returned.calls == 3 &&
          f.returned.record.code == XLINK_GATEWAY_DOWNSTREAM_CANCELLED);
    CHECK(xlink_gateway_close(&f.gateway) == XLINK_OK);
    CHECK(xlink_delivery_close(&f.upstream, f.now) == XLINK_OK);
    CHECK(xlink_delivery_close(&f.downstream, f.now) == XLINK_OK);
    return 0;
}

static int check_deadline_and_denial(void) {
    fixture_t f = {0};
    CHECK(init(&f) == 0);
    CHECK(xlink_gateway_init(&f.gateway, &f.proxy) == XLINK_OK);
    uint8_t data = 0xff;
    xlink_canonical_record_t denied = request(90, &data);
    CHECK(xlink_delivery_ingress(&f.upstream, &denied, f.now) == XLINK_OK);
    size_t worked;
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.denied == 1 && f.down_identity.next_message_id == 100);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.returned.record.code == XLINK_DENIED);

    data = 1;
    f.deadline = 20;
    xlink_canonical_record_t no_time = request(91, &data);
    CHECK(xlink_delivery_ingress(&f.upstream, &no_time, f.now) == XLINK_OK);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.down_identity.next_message_id == 100);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.returned.record.code == XLINK_TIMEOUT);

    f.deadline = 34;
    xlink_canonical_record_t limited = request(92, &data);
    CHECK(xlink_delivery_ingress(&f.upstream, &limited, f.now) == XLINK_OK);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.pending.deadline_us == 24);
    CHECK(xlink_delivery_step(&f.downstream, f.now, 1, &worked) == XLINK_OK &&
          f.forwarded.calls == 1);
    f.now = 23;
    xlink_canonical_record_t result = response(0, &data);
    CHECK(xlink_delivery_ingress(&f.downstream, &result, f.now) == XLINK_OK);
    f.now = 24;
    CHECK(xlink_gateway_step(&f.gateway, 1, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.returned.record.code == XLINK_GATEWAY_UPSTREAM_DEADLINE &&
          f.returned.record.payload_size == 0);
    CHECK(xlink_gateway_close(&f.gateway) == XLINK_OK);
    return 0;
}

static int check_downstream_failures(void) {
    fixture_t f = {0};
    CHECK(init(&f) == 0);
    CHECK(xlink_gateway_init(&f.gateway, &f.proxy) == XLINK_OK);
    const uint8_t data = 19;
    xlink_canonical_record_t lost = request(70, &data);
    CHECK(xlink_delivery_ingress(&f.upstream, &lost, f.now) == XLINK_OK);
    size_t worked;
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK);
    f.forwarded.status = XLINK_BUSY;
    CHECK(xlink_delivery_step(&f.downstream, f.now, 1, &worked) == XLINK_OK &&
          f.forwarded.calls == 1 && f.pending.attempts == 0);
    f.now = 14;
    f.forwarded.status = XLINK_OK;
    CHECK(xlink_delivery_step(&f.downstream, f.now, 1, &worked) == XLINK_OK &&
          f.forwarded.calls == 2 && f.pending.attempts == 1 &&
          f.forwarded.record.identity.rpc.message_id == 100);

    f.now = 30;
    CHECK(xlink_gateway_step(&f.gateway, 1, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(xlink_gateway_step(&f.gateway, 1, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.returned.calls == 1 &&
          f.returned.record.code == XLINK_GATEWAY_DOWNSTREAM_TIMEOUT);

    xlink_canonical_record_t unavailable = request(71, &data);
    CHECK(xlink_delivery_ingress(&f.upstream, &unavailable, f.now) == XLINK_OK);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK);
    f.forwarded.status = XLINK_NOT_FOUND;
    CHECK(xlink_delivery_step(&f.downstream, f.now, 1, &worked) == XLINK_OK &&
          f.forwarded.record.identity.rpc.message_id == 101);
    CHECK(xlink_gateway_step(&f.gateway, 1, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(xlink_delivery_step(&f.upstream, f.now, 3, &worked) == XLINK_OK &&
          f.returned.calls == 2 &&
          f.returned.record.code == XLINK_GATEWAY_DOWNSTREAM_UNREACHABLE);
    CHECK(xlink_gateway_close(&f.gateway) == XLINK_OK);
    return 0;
}

int main(void) {
    return check_graph() || check_relay() || check_deadline_and_denial() ||
           check_downstream_failures();
}
