/**
 * \file            main.c
 * \brief           Terminate RPC in one domain and invoke another
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <xlink/network/gateway.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

enum { CLIENT, PROXY_IN, PROXY_OUT, SERVER, NODE_COUNT };

typedef struct {
    xlink_delivery_t delivery;
    xlink_delivery_token_t token;
    const uint64_t* upstream_deadline;
    unsigned requests;
    unsigned executions;
    unsigned completions;
    uint8_t result;
    bool pending;
    bool dropped;
} node_t;

static uint64_t clock_us(void* context) {
    return *(const uint64_t*)context;
}

static xlink_status_t admit(void* context, xlink_delivery_token_t token,
                            const uint8_t* payload, uint16_t size, uint64_t now,
                            uint64_t* deadline) {
    const node_t* principal = context;
    (void)token;
    if (size != 1 || payload[0] != 41 || now >= *principal->upstream_deadline) {
        return XLINK_DENIED;
    }
    /* The two sides use the example's single certified clock and budget.
     * A deployed gateway obtains its deadline from a trusted local policy. */
    *deadline = *principal->upstream_deadline;
    return XLINK_OK;
}

static xlink_status_t run_service(void* context, xlink_delivery_token_t token,
                                  const uint8_t* bytes, uint16_t size) {
    node_t* server = context;
    if (size != 1 || bytes[0] != 41) {
        return XLINK_DENIED;
    }
    ++server->executions;
    server->token = token;
    server->pending = true;
    return XLINK_OK;
}

static void settled(void* context, xlink_delivery_token_t token,
                    xlink_status_t status, uint8_t code, const uint8_t* bytes,
                    uint16_t size) {
    node_t* client = context;
    ++client->completions;
    if (!token.id && !code && status == XLINK_OK && size == 1) {
        client->result = bytes[0];
    }
}

static xlink_status_t ingress(void* context,
                              const xlink_canonical_record_t* record,
                              uint64_t now_us) {
    node_t* node = context;
    if (node->upstream_deadline && !node->dropped &&
        record->kind == XLINK_CANONICAL_RESPONSE) {
        node->dropped = true;
        return XLINK_OK;
    }
    if (record->kind == XLINK_CANONICAL_REQUEST) {
        ++node->requests;
    }
    return xlink_delivery_ingress(&node->delivery, record, now_us);
}

int main(void) {
    uint64_t now = 1;
    const uint64_t deadline = 150;
    node_t node[NODE_COUNT] = {0};
    node[CLIENT].upstream_deadline = &deadline;
    xlink_gateway_t gateway = {0};
    const xlink_gateway_edge_t edge = {
        .upstream = {.domain = 1, .node = 10, .endpoint = 40},
        .downstream = {.domain = 2, .node = 2, .endpoint = 60},
        .rank = 1};
    xlink_gateway_rule_t rule = {.gateway = &gateway,
                                 .upstream = &node[PROXY_IN].delivery,
                                 .downstream = &node[PROXY_OUT].delivery,
                                 .admit = admit,
                                 .context = &node[CLIENT],
                                 .max_downstream_us = 60,
                                 .upstream_reply_us = 30};
    uint8_t result_copy;
    xlink_gateway_slot_t slot = {.response = &result_copy,
                                 .response_capacity = 1};
    const xlink_gateway_config_t proxy = {.edges = &edge,
                                          .rules = &rule,
                                          .slots = &slot,
                                          .now = clock_us,
                                          .clock_context = &now,
                                          .edge_count = 1,
                                          .rule_count = 1,
                                          .slot_count = 1};

    const uint16_t address[] = {1, 10, 20, 2};
    const uint16_t port[] = {30, 40, 50, 60};
    xlink_messaging_identity_t identity[NODE_COUNT] = {0};
    xlink_delivery_peer_t peer[NODE_COUNT];
    xlink_delivery_binding_t binding[NODE_COUNT];
    xlink_delivery_config_t config[NODE_COUNT];
    xlink_messaging_local_t mail[NODE_COUNT];
    xlink_delivery_pending_t pending[NODE_COUNT];
    xlink_delivery_history_t history[NODE_COUNT];
    uint8_t bus[NODE_COUNT], tx[NODE_COUNT], request[NODE_COUNT],
        result[NODE_COUNT];

    for (unsigned i = 0; i < NODE_COUNT; ++i) {
        unsigned neighbor = i ^ 1U;
        bool incoming = i == PROXY_IN || i == SERVER;
        peer[i] = (xlink_delivery_peer_t){.generation = neighbor + 1U,
                                          .node = address[neighbor]};
        mail[i] = (xlink_messaging_local_t){.accept = ingress,
                                            .context = &node[neighbor],
                                            .payload = &bus[i],
                                            .capacity = 1};
        pending[i] = (xlink_delivery_pending_t){.bytes = &tx[i], .capacity = 1};
        history[i] = (xlink_delivery_history_t){.request = &request[i],
                                                .response = &result[i],
                                                .request_capacity = 1,
                                                .response_capacity = 1};
        binding[i] = (xlink_delivery_binding_t){
            .context =
                i == PROXY_IN || i == PROXY_OUT ? (void*)&rule : &node[i],
            .local_endpoint = port[i],
            .peer_endpoint = port[neighbor],
            .max_request = 1,
            .max_response = 1,
            .kind = XLINK_CANONICAL_REQUEST,
            .traffic_class = 2,
            .feedback_class = 2,
            .incoming = incoming};
        config[i] =
            (xlink_delivery_config_t){.generation = i + 1U,
                                      .identity = &identity[i],
                                      .peers = &peer[i],
                                      .bindings = &binding[i],
                                      .pending = incoming ? NULL : &pending[i],
                                      .history = incoming ? &history[i] : NULL,
                                      .send = xlink_messaging_local_send,
                                      .send_context = &mail[i],
                                      .retry_us = 15,
                                      .retry_span_us = 60,
                                      .residence_us = 20,
                                      .result_hold_us = 30,
                                      .domain = (uint16_t)(1U + i / 2U),
                                      .node = address[i],
                                      .peer_count = 1,
                                      .binding_count = 1,
                                      .pending_count = !incoming,
                                      .history_count = incoming,
                                      .max_attempts = 4};
    }
    binding[CLIENT].complete = settled;
    binding[PROXY_IN].receive = xlink_gateway_receive;
    binding[PROXY_OUT].complete = xlink_gateway_complete;
    binding[SERVER].receive = run_service;
    for (unsigned i = 0; i < NODE_COUNT; ++i) {
        CHECK(xlink_delivery_init(&node[i].delivery, &config[i], now) ==
              XLINK_OK);
    }
    CHECK(xlink_gateway_init(&gateway, &proxy) == XLINK_OK);

    uint8_t value = 41;
    xlink_delivery_token_t request_id;
    CHECK(xlink_delivery_submit(&node[CLIENT].delivery, 0, &value, 1, deadline,
                                now, &request_id) == XLINK_OK);
    for (; now < deadline && !node[CLIENT].completions; ++now) {
        size_t work;
        for (unsigned i = 0; i < NODE_COUNT; ++i) {
            CHECK(xlink_delivery_step(&node[i].delivery, now, 4, &work) ==
                  XLINK_OK);
            xlink_status_t status = xlink_messaging_local_step(&mail[i], now);
            CHECK(status == XLINK_OK || status == XLINK_NOT_FOUND ||
                  status == XLINK_DUPLICATE);
        }
        if (node[SERVER].pending) {
            const uint8_t response = 42;
            CHECK(xlink_delivery_resolve(&node[SERVER].delivery,
                                         node[SERVER].token, 0, &response, 1,
                                         now) == XLINK_OK);
            node[SERVER].pending = false;
        }
        CHECK(xlink_gateway_step(&gateway, 1, &work) == XLINK_OK);
    }
    CHECK(node[SERVER].executions == 1 && node[CLIENT].completions == 1 &&
          node[CLIENT].dropped && node[CLIENT].result == 42);
    CHECK(node[SERVER].requests == 1 && node[PROXY_IN].requests == 2);
    CHECK(xlink_gateway_close(&gateway) == XLINK_OK);
    for (unsigned i = 0; i < NODE_COUNT; ++i) {
        CHECK(xlink_delivery_close(&node[i].delivery, now) == XLINK_OK);
    }
    puts("domains=1->2 downstream_transactions=1 calls=1 completions=1 "
         "result=42");
    return 0;
}
